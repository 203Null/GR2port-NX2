// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <mutex>
#include <new>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include <fmt/format.h>

#include "common/io_file.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/textures.h"

namespace Gr2Port {

namespace {

// The pipeline cache's file, in the shader folder. Each device setup, its extensions and features,
// keeps a file of its own: the pipelines in a cache are compiled for the device that made them.
// The lock is of the file's writes.
std::filesystem::path PipelineCachePath(u64 setup) {
    return Common::FS::GetUserPath(Common::FS::PathType::ShaderDir) /
           fmt::format("gr2port_pipelines_{:016x}.bin", setup);
}
// A cache file without a setup in its name holds pipelines of an unknown setup.
constexpr const char* SharedCacheFile = "gr2port_pipelines.bin";
std::filesystem::path g_cache_path;
std::mutex g_cache_file;
// Bytes in the cache file as last read or written. The driver's cache data grows with each
// pipeline it adds, so the same size means the file holds them all.
size_t g_file_size = 0;
// Held shared while a pipeline is made in the cache and alone while the cache's data is read:
// Intel's driver faults in vkGetPipelineCacheData while another thread adds a pipeline.
std::shared_mutex g_cache_use;

// The pipeline builds that have not returned, with the lock and the signal of the wait for them.
u32 g_builds = 0;
std::mutex g_builds_mutex;
std::condition_variable g_builds_done;
// The device whose pipeline cache the last of those builds saves. A save asked for while they
// run is left to that one, since a save holds every build back until the builds in flight return.
const Device* g_cache_device = nullptr;
// While the game waits for the builds, the log tells how far they are this often, and names the
// pipelines that have been in the making for longer than LongBuild.
constexpr std::chrono::seconds ReportPeriod{30};
constexpr std::chrono::seconds LongBuild{10};
// The pipelines a start makes before the game runs, for the splash's percentage. The line "the
// game starts after ... pipelines" of a log gives the number to keep here.
constexpr u32 ExpectedPipelines = 338;

// The specialization constant id of shaders/texture_slots.glsl's slot mask.
constexpr u32 TextureSlotsId = 100;

// The code with the texture array's slot mask set to the device's slot count less one, as a
// specialization sets it. Empty when the code has no such constant.
std::vector<u32> WithTextureSlots(std::span<const u32> code) {
    constexpr u32 OpDecorate = 71;
    constexpr u32 OpSpecConstant = 50;
    constexpr u32 SpecId = 1;
    constexpr std::size_t HeaderWords = 5;
    u32 target = 0;
    for (std::size_t i = HeaderWords; i < code.size();) {
        const u32 words = code[i] >> 16;
        const u32 opcode = code[i] & 0xffff;
        if (words == 0 || i + words > code.size()) {
            break;
        }
        if (opcode == OpDecorate && words == 4 && code[i + 2] == SpecId &&
            code[i + 3] == TextureSlotsId) {
            target = code[i + 1];
        } else if (opcode == OpSpecConstant && words == 4 && target != 0 && code[i + 2] == target) {
            std::vector<u32> result(code.begin(), code.end());
            result[i + 3] = Textures::Slots() - 1;
            return result;
        }
        i += words;
    }
    return {};
}

vk::ShaderModule CreateModule(const Device& d, std::span<const u32> code) {
    const std::vector<u32> masked = WithTextureSlots(code);
    const std::span<const u32> used = masked.empty() ? code : std::span<const u32>(masked);
    const vk::ShaderModuleCreateInfo info{
        .codeSize = used.size_bytes(),
        .pCode = used.data(),
    };
    return d.device.createShaderModule(info, nullptr, d.dispatch).value;
}

// The code of each stage of the pipeline a thread is building, for the report of a fault: the
// driver compiles the stages inside the calls that make the pipeline.
struct Stage {
    const char* name;
    std::span<const u32> code;
};
constexpr size_t MaxStages = 5;
using Stages = std::array<Stage, MaxStages>;
thread_local Stages t_building{};
#ifdef GR2_HORIZON_NATIVE
thread_local bool t_trace_particle_pipeline;
#endif

// The pipelines in the making on every thread, each with the time its build began, and the
// number made so far, for the report of a build that does not return.
struct Flight {
    const Stages* stages;
    std::chrono::steady_clock::time_point began;
};
std::mutex g_flights_mutex;
std::vector<Flight> g_flights;
u32 g_made = 0;

void BeginBuild(std::initializer_list<Stage> stages) {
    std::scoped_lock lock{g_flights_mutex};
    std::copy_n(stages.begin(), std::min(stages.size(), MaxStages), t_building.begin());
    g_flights.push_back({&t_building, std::chrono::steady_clock::now()});
}

void EndBuild() {
    std::scoped_lock lock{g_flights_mutex};
    std::erase_if(g_flights, [](const Flight& flight) { return flight.stages == &t_building; });
    t_building = {};
    g_made++;
}

// Names the stages a thread builds until the end of the scope.
struct Building {
    explicit Building(std::initializer_list<Stage> stages) {
        BeginBuild(stages);
    }
    ~Building() {
        EndBuild();
    }
};

// FNV-1a: hash carried on over bytes.
constexpr u64 FnvBasis = 0xcbf29ce484222325;
u64 Fnv1a(u64 hash, std::span<const std::byte> bytes) {
    for (const std::byte byte : bytes) {
        hash = (hash ^ std::to_integer<u64>(byte)) * 0x100000001b3;
    }
    return hash;
}

// FNV-1a over the code's bytes, which tells the shaders apart in a report.
u64 CodeSum(std::span<const u32> code) {
    return Fnv1a(FnvBasis, std::as_bytes(code));
}

std::string Describe(const Stages& building) {
    std::string stages;
    for (const Stage& stage : building) {
        if (stage.code.empty()) {
            continue;
        }
        stages += fmt::format("{}{} {:016x} of {} words", stages.empty() ? "" : ", ", stage.name,
                              CodeSum(stage.code), stage.code.size());
    }
    return stages;
}

void ReportBuilds(std::chrono::steady_clock::time_point began) {
    const auto now = std::chrono::steady_clock::now();
    const auto seconds = [now](std::chrono::steady_clock::time_point since) {
        return std::chrono::duration_cast<std::chrono::seconds>(now - since).count();
    };
    std::scoped_lock lock{g_flights_mutex};
    LOG_WARNING(Render_Vulkan,
                "GR2port: the game has waited {} s for its pipelines: {} made, {} in the making",
                seconds(began), g_made, g_flights.size());
    for (const Flight& flight : g_flights) {
        if (now - flight.began >= LongBuild) {
            LOG_WARNING(Render_Vulkan, "GR2port: a pipeline has been in the making for {} s: {}",
                        seconds(flight.began), Describe(*flight.stages));
        }
    }
}

} // namespace

std::string PipelineBeingBuilt() {
    return Describe(t_building);
}

PipelineBuildNote::PipelineBuildNote(const char* stage, std::span<const u32> code) {
    BeginBuild({{stage, code}});
}

PipelineBuildNote::~PipelineBuildNote() {
    EndBuild();
}

vk::DescriptorSetLayout CreateSetLayout(const Device& d,
                                        std::span<const vk::DescriptorSetLayoutBinding> bindings) {
    return d.device
        .createDescriptorSetLayout(
            {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
            nullptr, d.dispatch)
        .value;
}

Pipeline CreateGraphicsPipeline(const Device& d, const GraphicsPipelineInfo& info) {
    const Building building{{"vertex", info.vertex},
                            {"tessellation control", info.tessellation_control},
                            {"tessellation evaluation", info.tessellation_evaluation},
                            {"geometry", info.geometry},
                            {"fragment", info.fragment}};
#ifdef GR2_HORIZON_NATIVE
    if (t_trace_particle_pipeline)
        LOG_INFO(Render_Vulkan, "Horizon particle shader stages: {}", PipelineBeingBuilt());
#endif
    const auto& dl = d.dispatch;
    Pipeline result;
    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eAllGraphics,
        .size = info.push_constant_bytes,
    };
    const vk::PipelineLayoutCreateInfo layout_info{
        .setLayoutCount = static_cast<u32>(info.set_layouts.size()),
        .pSetLayouts = info.set_layouts.data(),
        .pushConstantRangeCount = info.push_constant_bytes != 0 ? 1u : 0u,
        .pPushConstantRanges = &push,
    };
    result.layout = d.device.createPipelineLayout(layout_info, nullptr, dl).value;

    const vk::ShaderModule vertex = CreateModule(d, info.vertex);
    const vk::ShaderModule fragment =
        info.fragment.empty() ? vk::ShaderModule{} : CreateModule(d, info.fragment);
    const vk::ShaderModule geometry =
        info.geometry.empty() ? vk::ShaderModule{} : CreateModule(d, info.geometry);
    const bool tessellated =
        !info.tessellation_control.empty() && !info.tessellation_evaluation.empty();
    const vk::ShaderModule control =
        tessellated ? CreateModule(d, info.tessellation_control) : vk::ShaderModule{};
    const vk::ShaderModule evaluation =
        tessellated ? CreateModule(d, info.tessellation_evaluation) : vk::ShaderModule{};
    std::vector<vk::PipelineShaderStageCreateInfo> stages{{
        .stage = vk::ShaderStageFlagBits::eVertex,
        .module = vertex,
        .pName = "main",
    }};
    if (tessellated) {
        stages.push_back({
            .stage = vk::ShaderStageFlagBits::eTessellationControl,
            .module = control,
            .pName = "main",
        });
        stages.push_back({
            .stage = vk::ShaderStageFlagBits::eTessellationEvaluation,
            .module = evaluation,
            .pName = "main",
        });
    }
    if (geometry) {
        stages.push_back({
            .stage = vk::ShaderStageFlagBits::eGeometry,
            .module = geometry,
            .pName = "main",
        });
    }
    if (fragment) {
        stages.push_back({
            .stage = vk::ShaderStageFlagBits::eFragment,
            .module = fragment,
            .pName = "main",
        });
    }
    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo input_assembly{
        .topology = tessellated ? vk::PrimitiveTopology::ePatchList : info.topology};
    const vk::PipelineTessellationStateCreateInfo tessellation{.patchControlPoints =
                                                                   info.patch_control_points};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo rasterization{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = info.cull,
        .frontFace = vk::FrontFace::eCounterClockwise,
        .depthBiasEnable = info.depth_bias,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{
        .rasterizationSamples = vk::SampleCountFlagBits::e1,
    };
    const bool stencil = info.stencil_replace || info.stencil_equal;
    const vk::StencilOpState stencil_state{
        .failOp = vk::StencilOp::eKeep,
        .passOp = info.stencil_replace ? vk::StencilOp::eReplace : vk::StencilOp::eKeep,
        .depthFailOp = vk::StencilOp::eKeep,
        .compareOp = info.stencil_replace ? vk::CompareOp::eAlways : vk::CompareOp::eEqual,
        .compareMask = 0xff,
        .writeMask = info.stencil_replace ? 0xffu : 0u,
    };
    const vk::PipelineDepthStencilStateCreateInfo depth_stencil{
        .depthTestEnable = info.depth_test,
        .depthWriteEnable = info.depth_test && info.depth_write,
        .depthCompareOp = info.depth_compare,
        .stencilTestEnable = stencil,
        .front = stencil_state,
        .back = stencil_state,
    };
    const bool premultiplied = info.premultiplied_blend;
    const bool blended = info.alpha_blend || premultiplied;
    const bool keep_alpha = !info.clear_target_alpha && (premultiplied || info.keep_target_alpha);
    const vk::ColorComponentFlags color_only = vk::ColorComponentFlagBits::eR |
                                               vk::ColorComponentFlagBits::eG |
                                               vk::ColorComponentFlagBits::eB;
    const vk::PipelineColorBlendAttachmentState blend_attachment{
        .blendEnable = blended,
        .srcColorBlendFactor = premultiplied ? vk::BlendFactor::eOne : vk::BlendFactor::eSrcAlpha,
        .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
        .colorBlendOp = vk::BlendOp::eAdd,
        .srcAlphaBlendFactor =
            keep_alpha || info.clear_target_alpha ? vk::BlendFactor::eZero : vk::BlendFactor::eOne,
        .dstAlphaBlendFactor = keep_alpha ? vk::BlendFactor::eOne : vk::BlendFactor::eZero,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask =
            keep_alpha && !blended ? color_only : color_only | vk::ColorComponentFlagBits::eA,
    };
    const std::span<const vk::Format> colors = !info.colors.empty() ? info.colors
                                               : info.color != vk::Format::eUndefined
                                                   ? std::span<const vk::Format>{&info.color, 1}
                                                   : std::span<const vk::Format>{};
    const std::vector<vk::PipelineColorBlendAttachmentState> blend_attachments(
        colors.size(), info.blend != nullptr ? *info.blend : blend_attachment);
    const u32 color_count = static_cast<u32>(colors.size());
    const vk::PipelineColorBlendStateCreateInfo blend{
        .attachmentCount = color_count,
        .pAttachments = blend_attachments.data(),
    };
    std::vector<vk::DynamicState> dynamic_states{vk::DynamicState::eViewport,
                                                 vk::DynamicState::eScissor};
    if (info.depth_bias) {
        dynamic_states.push_back(vk::DynamicState::eDepthBias);
    }
    if (stencil) {
        dynamic_states.push_back(vk::DynamicState::eStencilReference);
    }
    if (info.dynamic_depth_and_cull) {
        dynamic_states.push_back(vk::DynamicState::eCullMode);
        dynamic_states.push_back(vk::DynamicState::eDepthTestEnable);
        dynamic_states.push_back(vk::DynamicState::eDepthWriteEnable);
    }
    if (info.dynamic_blend_constants) {
        dynamic_states.push_back(vk::DynamicState::eBlendConstants);
    }
    if (info.dynamic_topology) {
        dynamic_states.push_back(vk::DynamicState::ePrimitiveTopology);
    }
    if (info.dynamic_blend) {
        dynamic_states.push_back(vk::DynamicState::eColorBlendEnableEXT);
        dynamic_states.push_back(vk::DynamicState::eColorBlendEquationEXT);
    }
    const vk::PipelineDynamicStateCreateInfo dynamic{
        .dynamicStateCount = static_cast<u32>(dynamic_states.size()),
        .pDynamicStates = dynamic_states.data(),
    };
    const vk::PipelineRenderingCreateInfo rendering{
        .colorAttachmentCount = color_count,
        .pColorAttachmentFormats = colors.data(),
        .depthAttachmentFormat = info.depth,
        .stencilAttachmentFormat =
            stencil || info.stencil_attachment ? info.depth : vk::Format::eUndefined,
    };
    const vk::GraphicsPipelineCreateInfo pipeline_info{
        .pNext = &rendering,
        .stageCount = static_cast<u32>(stages.size()),
        .pStages = stages.data(),
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pTessellationState = tessellated ? &tessellation : nullptr,
        .pViewportState = &viewport,
        .pRasterizationState = &rasterization,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = result.layout,
    };
    std::shared_lock use{g_cache_use};
    const auto [pipeline_result, pipeline] =
        d.device.createGraphicsPipeline(d.pipeline_cache, pipeline_info, nullptr, dl);
    use.unlock();
    d.device.destroyShaderModule(vertex, nullptr, dl);
    if (fragment) {
        d.device.destroyShaderModule(fragment, nullptr, dl);
    }
    if (geometry) {
        d.device.destroyShaderModule(geometry, nullptr, dl);
    }
    if (tessellated) {
        d.device.destroyShaderModule(control, nullptr, dl);
        d.device.destroyShaderModule(evaluation, nullptr, dl);
    }
    if (pipeline_result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GR2port: no pipeline: {}", vk::to_string(pipeline_result));
        return result;
    }
    result.pipeline = pipeline;
    return result;
}

Pipeline CreateComputePipeline(const Device& d, std::span<const u32> code, u32 push_constant_bytes,
                               std::span<const vk::DescriptorSetLayout> set_layouts,
                               const vk::SpecializationInfo* specialization) {
    const Building building{{"compute", code}};
#ifdef GR2_HORIZON_NATIVE
    if (t_trace_particle_pipeline)
        LOG_INFO(Render_Vulkan, "Horizon particle shader stages: {}", PipelineBeingBuilt());
#endif
    const auto& dl = d.dispatch;
    Pipeline result;
    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .size = push_constant_bytes,
    };
    const vk::PipelineLayoutCreateInfo layout_info{
        .setLayoutCount = static_cast<u32>(set_layouts.size()),
        .pSetLayouts = set_layouts.data(),
        .pushConstantRangeCount = push_constant_bytes != 0 ? 1u : 0u,
        .pPushConstantRanges = &push,
    };
    const auto [layout_status, layout] = d.device.createPipelineLayout(layout_info, nullptr, dl);
    if (layout_status != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GR2port: no compute pipeline layout: {}", vk::to_string(layout_status));
        return result;
    }
    result.layout = layout;
#ifdef GR2_HORIZON_NATIVE
    if (t_trace_particle_pipeline)
        LOG_INFO(Render_Vulkan, "Horizon compute layout ready ({} push bytes, {} sets)",
                 push_constant_bytes, set_layouts.size());
#endif
    const vk::ShaderModule module = CreateModule(d, code);
    if (!module) {
        LOG_ERROR(Render_Vulkan, "GR2port: no compute shader module");
        DestroyPipeline(d, result);
        return result;
    }
    const vk::ComputePipelineCreateInfo info{
        .stage =
            {
                .stage = vk::ShaderStageFlagBits::eCompute,
                .module = module,
                .pName = "main",
                .pSpecializationInfo = specialization,
            },
        .layout = result.layout,
    };
    std::shared_lock use{g_cache_use};
#ifdef GR2_HORIZON_NATIVE
    if (t_trace_particle_pipeline)
        LOG_INFO(Render_Vulkan, "Horizon compute module ready; calling vkCreateComputePipelines");
#endif
    const auto [pipeline_result, pipeline] =
        d.device.createComputePipeline(d.pipeline_cache, info, nullptr, dl);
    use.unlock();
    d.device.destroyShaderModule(module, nullptr, dl);
    if (pipeline_result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GR2port: no compute pipeline: {}",
                  vk::to_string(pipeline_result));
        DestroyPipeline(d, result);
        return result;
    }
    result.pipeline = pipeline;
    return result;
}

void DestroyPipeline(const Device& d, Pipeline& pipeline) {
    d.device.destroyPipeline(pipeline.pipeline, nullptr, d.dispatch);
    d.device.destroyPipelineLayout(pipeline.layout, nullptr, d.dispatch);
    pipeline = {};
}

PipelineBatch::PipelineBatch(const Device& device) : device{device} {}

void PipelineBatch::Add(Pipeline& pipeline, const GraphicsPipelineInfo& info) {
    std::optional<vk::PipelineColorBlendAttachmentState> blend;
    if (info.blend != nullptr) {
        blend = *info.blend;
    }
    builds.emplace_back([this, &pipeline, info, blend,
                         colors = std::vector(info.colors.begin(), info.colors.end()),
                         sets = std::vector(info.set_layouts.begin(), info.set_layouts.end())] {
        GraphicsPipelineInfo kept = info;
        kept.blend = blend ? &*blend : nullptr;
        kept.colors = colors;
        kept.set_layouts = sets;
        pipeline = CreateGraphicsPipeline(device, kept);
    });
    pipelines.push_back(&pipeline);
}

void PipelineBatch::Add(Pipeline& pipeline, std::span<const u32> code, u32 push_constant_bytes,
                        std::span<const vk::DescriptorSetLayout> set_layouts) {
    builds.emplace_back([this, &pipeline, code, push_constant_bytes,
                         sets = std::vector(set_layouts.begin(), set_layouts.end())] {
        pipeline = CreateComputePipeline(device, code, push_constant_bytes, sets);
    });
    pipelines.push_back(&pipeline);
}

bool PipelineBatch::Build([[maybe_unused]] std::source_location where) {
#ifdef GR2_HORIZON_NATIVE
    const auto name = std::filesystem::path{where.file_name()}.filename().string();
    LOG_INFO(Render_Vulkan, "Horizon starting {}:{} shader batch ({} pipelines)",
             name, where.line(), builds.size());
    t_trace_particle_pipeline = name == "particles.cpp";
    for (size_t i = 0; i < builds.size(); ++i) {
        if (t_trace_particle_pipeline)
            LOG_INFO(Render_Vulkan, "Horizon compiling particle pipeline {}/{}", i + 1, builds.size());
        builds[i]();
    }
    t_trace_particle_pipeline = false;
#else
    // Each thread takes the next pipeline nobody has taken; the caller's thread is one of them.
    std::atomic<size_t> next{0};
    const auto take = [this, &next] {
        for (size_t i = next++; i < builds.size(); i = next++) {
            builds[i]();
        }
    };
    {
        const size_t threads =
            std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), builds.size());
        std::vector<std::jthread> helpers;
        for (size_t i = 1; i < threads; i++) {
            try {
                helpers.emplace_back(take);
            } catch (const std::system_error&) {
                // The threads that did start, the caller's among them, build the rest.
                break;
            }
        }
        take();
    }
#endif
    const bool made = std::ranges::all_of(
        pipelines, [](const Pipeline* pipeline) { return !!pipeline->pipeline; });
    builds.clear();
    pipelines.clear();
    return made;
}

u64 DeviceSetup(const vk::DeviceCreateInfo& info) {
    u64 hash = FnvBasis;
    const auto mix = [&hash](const void* bytes, size_t size) {
        hash = Fnv1a(hash, {static_cast<const std::byte*>(bytes), size});
    };
    // The features from the first to the last, which a struct holds next to each other.
    const auto mix_features = [&mix](const vk::Bool32& first, const vk::Bool32& last) {
        mix(&first, reinterpret_cast<const u8*>(&last + 1) - reinterpret_cast<const u8*>(&first));
    };
    std::vector<std::string_view> names(info.ppEnabledExtensionNames,
                                        info.ppEnabledExtensionNames + info.enabledExtensionCount);
    std::ranges::sort(names);
    for (const std::string_view name : names) {
        mix(name.data(), name.size() + 1);
    }
    for (auto* next = static_cast<const vk::BaseInStructure*>(info.pNext); next != nullptr;
         next = next->pNext) {
        mix(&next->sType, sizeof(next->sType));
        switch (next->sType) {
        case vk::StructureType::ePhysicalDeviceFeatures2: {
            const auto& f = reinterpret_cast<const vk::PhysicalDeviceFeatures2*>(next)->features;
            mix_features(f.robustBufferAccess, f.inheritedQueries);
            break;
        }
        case vk::StructureType::ePhysicalDeviceVulkan11Features: {
            const auto& f = *reinterpret_cast<const vk::PhysicalDeviceVulkan11Features*>(next);
            mix_features(f.storageBuffer16BitAccess, f.shaderDrawParameters);
            break;
        }
        case vk::StructureType::ePhysicalDeviceVulkan12Features: {
            const auto& f = *reinterpret_cast<const vk::PhysicalDeviceVulkan12Features*>(next);
            mix_features(f.samplerMirrorClampToEdge, f.subgroupBroadcastDynamicId);
            break;
        }
        case vk::StructureType::ePhysicalDeviceVulkan13Features: {
            const auto& f = *reinterpret_cast<const vk::PhysicalDeviceVulkan13Features*>(next);
            mix_features(f.robustImageAccess, f.maintenance4);
            break;
        }
        default:
            break;
        }
    }
    return hash;
}

void LoadPipelineCache(Device& d, u64 setup) {
    const std::filesystem::path path = PipelineCachePath(setup);
    std::error_code error;
    std::filesystem::remove(path.parent_path() / SharedCacheFile, error);
    std::vector<u8> data;
    const Common::FS::IOFile file{path, Common::FS::FileAccessMode::Read};
    if (file.IsOpen()) {
        data.resize(file.GetSize());
        if (file.ReadRaw<u8>(data.data(), data.size()) != data.size()) {
            data.clear();
        }
    }
    // The driver ignores a cache that another driver or GPU wrote.
    const auto [result, cache] = d.device.createPipelineCache(
        {.initialDataSize = data.size(), .pInitialData = data.empty() ? nullptr : data.data()},
        nullptr, d.dispatch);
    if (result == vk::Result::eSuccess) {
        d.pipeline_cache = cache;
        g_cache_device = &d;
        std::scoped_lock lock{g_cache_file};
        g_cache_path = path;
        g_file_size = data.size();
    }
    LOG_INFO(Render_Vulkan, "GR2port: pipeline cache of {} bytes from {}", data.size(),
             path.string());
}

void StartPipelineBuild(void (*build)()) {
    PipelineBuildStarted();
#ifdef GR2_HORIZON_NATIVE
    // Keep NVK initialization and pipeline creation on the configured render stack.
    build();
    PipelineBuildDone();
#else
    std::thread{[build] {
        build();
        PipelineBuildDone();
    }}.detach();
#endif
}

void PipelineBuildStarted() {
    std::scoped_lock lock{g_builds_mutex};
    g_builds++;
}

void PipelineBuildDone() {
    bool last = false;
    {
        std::scoped_lock lock{g_builds_mutex};
        g_builds--;
        last = g_builds == 0;
    }
    g_builds_done.notify_all();
    if (last && g_cache_device != nullptr) {
        SavePipelineCache(*g_cache_device);
    }
}

bool WaitForPipelineBuilds() {
    const auto began = std::chrono::steady_clock::now();
    std::unique_lock lock{g_builds_mutex};
    const bool waited = g_builds != 0;
    while (!g_builds_done.wait_for(lock, ReportPeriod, [] { return g_builds == 0; })) {
        ReportBuilds(began);
    }
    return waited;
}

BuildProgress PipelineBuildProgress() {
    BuildProgress progress{.expected = ExpectedPipelines};
    {
        std::scoped_lock lock{g_flights_mutex};
        progress.made = g_made;
    }
    std::scoped_lock lock{g_builds_mutex};
    progress.building = g_builds != 0;
    return progress;
}

void SavePipelineCache(const Device& d) {
    if (!d.pipeline_cache) {
        return;
    }
    {
        std::scoped_lock lock{g_builds_mutex};
        if (g_builds != 0) {
            return;
        }
    }
    std::scoped_lock lock{g_cache_file};
    // The other threads' pipelines wait for the driver's two answers, and go on during the write.
    std::unique_lock use{g_cache_use};
    size_t size = 0;
    if (d.device.getPipelineCacheData(d.pipeline_cache, &size, nullptr, d.dispatch) !=
            vk::Result::eSuccess ||
        size == 0 || size == g_file_size || size > 64u * 1024u * 1024u) {
        return;
    }
    try {
        const auto start = std::chrono::steady_clock::now();
        const auto [result, data] = d.device.getPipelineCacheData(d.pipeline_cache, d.dispatch);
        use.unlock();
        if (result != vk::Result::eSuccess || data.empty()) {
            return;
        }
        // Written beside the last file and renamed over it, so that a run ending mid-write keeps it.
        const std::filesystem::path& path = g_cache_path;
        std::filesystem::path written = path;
        written += ".new";
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        {
            const Common::FS::IOFile file{written, Common::FS::FileAccessMode::Create};
            if (!file.IsOpen() || file.WriteRaw<u8>(data.data(), data.size()) != data.size()) {
                return;
            }
        }
        std::filesystem::rename(written, path, error);
#ifdef GR2_HORIZON_NATIVE
        if (error) {
            std::error_code rm_err;
            std::filesystem::remove(path, rm_err);
            error.clear();
            std::filesystem::rename(written, path, error);
        }
#endif
        if (!error) {
            g_file_size = data.size();
        }
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start);
        LOG_INFO(Render_Vulkan, "GR2port: pipeline cache of {} bytes saved in {} ms{}", data.size(),
                 ms.count(), error ? ": " + error.message() : "");
    } catch (const std::bad_alloc&) {
        if (use.owns_lock()) {
            use.unlock();
        }
        LOG_WARNING(Render_Vulkan,
                    "GR2port: skipped saving pipeline cache of {} bytes (out of memory)", size);
    }
}

} // namespace Gr2Port

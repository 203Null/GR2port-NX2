// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <span>
#include <vector>

#include "graphics/gr2port/effects.h"
#include "graphics/gr2port/fog.h"
#include "graphics/gr2port/glass.h"
#include "graphics/gr2port/look.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/meshes.h"
#include "graphics/gr2port/particles.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/shaders/fog_panes_frag.h"
#include "graphics/gr2port/shaders/glass_frag.h"
#include "graphics/gr2port/shaders/glass_speedups_vert.h"
#include "graphics/gr2port/shaders/glass_vert.h"
#include "graphics/gr2port/shadows.h"
#include "graphics/gr2port/textures.h"
#include "graphics/gr2port/upscaler.h"

namespace Gr2Port::Glass {

namespace {

struct GlassPush {
    u64 draws;
    u64 materials;
    u64 light;
    u32 materials_count;
};

// What fog_apply.frag's PANES program reads after the panes' vertex program's constants.
struct PaneFogPush {
    GlassPush glass;
    u64 fog;
};

constexpr vk::ImageSubresourceRange ColorRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
constexpr vk::ImageSubresourceRange DepthRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};

constexpr vk::PipelineStageFlags2 Output = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
constexpr vk::PipelineStageFlags2 Copy = vk::PipelineStageFlagBits2::eCopy;
constexpr vk::PipelineStageFlags2 Fragment = vk::PipelineStageFlagBits2::eFragmentShader;
constexpr vk::PipelineStageFlags2 DepthTests = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                               vk::PipelineStageFlagBits2::eLateFragmentTests;
constexpr vk::AccessFlags2 ColorWrite = vk::AccessFlagBits2::eColorAttachmentWrite;
constexpr vk::AccessFlags2 ColorAccess =
    vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite;
constexpr vk::AccessFlags2 DepthAccess = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                         vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
constexpr auto ColorLayout = vk::ImageLayout::eColorAttachmentOptimal;
constexpr auto SourceLayout = vk::ImageLayout::eTransferSrcOptimal;
constexpr auto TargetLayout = vk::ImageLayout::eTransferDstOptimal;
constexpr auto DepthLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
constexpr auto DepthReadLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;

// Values of glass.frag's GlassOutput, constant id 0: the share of the scene that shows through,
// and the panes' light.
constexpr u32 ThroughOutput = 1;
constexpr u32 LightOutput = 2;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
// The scene's colour under the fog, which the panes refract. In a frame that FogsOnce, the scene
// before the fog, with the panes.
Image g_behind;
bool g_behind_ready = false;
vk::Sampler g_sampler;
vk::DescriptorSetLayout g_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_set;
// As g_set, with the scene's image: what the panes refract in a frame that FogsOnce.
vk::DescriptorSet g_scene_set;
// With refraction, one pass over the copy; without, the pass that multiplies the scene by what
// shows through, then the one that adds the panes' light.
bool g_refraction = true;
Pipeline g_refracting;
std::array<Pipeline, 2> g_blending;
// The fog's program on the panes' triangles, for RecordPaneFog. Only under Turnip, whose blend the
// program matches bit for bit.
Pipeline g_pane_fog;

// The program with its constant id 0 set to value, as a specialization sets it; the graphics
// pipeline helper takes none. Empty when the program has no such 32-bit constant.
std::vector<u32> Specialized(std::span<const u32> code, u32 value) {
    constexpr u32 OpDecorate = 71;
    constexpr u32 OpSpecConstant = 50;
    constexpr u32 SpecId = 1;
    constexpr std::size_t HeaderWords = 5;
    std::vector<u32> result(code.begin(), code.end());
    u32 target = 0;
    for (std::size_t i = HeaderWords; i < result.size();) {
        const u32 words = result[i] >> 16;
        const u32 opcode = result[i] & 0xffff;
        if (words == 0 || i + words > result.size()) {
            break;
        }
        if (opcode == OpDecorate && words == 4 && result[i + 2] == SpecId && result[i + 3] == 0) {
            target = result[i + 1];
        } else if (opcode == OpSpecConstant && words == 4 && target != 0 &&
                   result[i + 2] == target) {
            result[i + 3] = value;
            return result;
        }
        i += words;
    }
    return {};
}

} // namespace

bool Start(const Device& device, Memory& memory, vk::Format scene_format, vk::Format depth_format) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    constexpr auto Combined = vk::DescriptorType::eCombinedImageSampler;
    const vk::SamplerCreateInfo sampler_info{
        .magFilter = vk::Filter::eLinear,
        .minFilter = vk::Filter::eLinear,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    };
    g_sampler = device.device.createSampler(sampler_info, nullptr, dl).value;
    const vk::DescriptorSetLayoutBinding binding{0, Combined, 1, vk::ShaderStageFlagBits::eFragment,
                                                 &g_sampler};
    g_layout = CreateSetLayout(device, std::span{&binding, 1});
    const vk::DescriptorPoolSize size{Combined, 2};
    g_pool = device.device
                 .createDescriptorPool({.maxSets = 2, .poolSizeCount = 1, .pPoolSizes = &size},
                                       nullptr, dl)
                 .value;
    if (!g_sampler || !g_layout || !g_pool) {
        return false;
    }
    const std::array layouts{g_layout, g_layout};
    const auto [result, sets] = device.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = 2, .pSetLayouts = layouts.data()}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_set = sets[0];
    g_scene_set = sets[1];
    const std::array set_layouts{Textures::SetLayout(), Shadows::SetLayout(), g_layout};
    GraphicsPipelineInfo info{
        .vertex = Settings::Speedups() ? std::span<const u32>{GLASS_SPEEDUPS_VERT}
                                       : std::span<const u32>{GLASS_VERT},
        .fragment = GLASS_FRAG,
        .color = scene_format,
        .depth = depth_format,
        .cull = vk::CullModeFlagBits::eBack,
        .depth_test = true,
        .keep_target_alpha = true,
        .push_constant_bytes = sizeof(GlassPush),
        .set_layouts = set_layouts,
    };
    g_refraction = Settings::Get().graphics.glass_refraction;
    g_refracting = CreateGraphicsPipeline(device, info);
    if (device.driver_id == vk::DriverId::eMesaTurnip) {
        const std::array fog_layouts{Textures::SetLayout(), Shadows::SetLayout(),
                                     Fog::ApplyLayout()};
        g_pane_fog = CreateGraphicsPipeline(device, {
                                                        .vertex = info.vertex,
                                                        .fragment = FOG_PANES_FRAG,
                                                        .color = scene_format,
                                                        .cull = vk::CullModeFlagBits::eBack,
                                                        .push_constant_bytes = sizeof(PaneFogPush),
                                                        .set_layouts = fog_layouts,
                                                    });
    }
    // Without refraction the scene in the target is what shows through: the first pass multiplies
    // it by the panes' share and writes their depth, the second adds their light on that depth.
    const std::vector<u32> through = Specialized(GLASS_FRAG, ThroughOutput);
    const std::vector<u32> light = Specialized(GLASS_FRAG, LightOutput);
    if (through.empty() || light.empty()) {
        return false;
    }
    const vk::PipelineColorBlendAttachmentState multiply{
        .blendEnable = true,
        .srcColorBlendFactor = vk::BlendFactor::eZero,
        .dstColorBlendFactor = vk::BlendFactor::eSrcColor,
        .colorBlendOp = vk::BlendOp::eAdd,
        .srcAlphaBlendFactor = vk::BlendFactor::eZero,
        .dstAlphaBlendFactor = vk::BlendFactor::eOne,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB,
    };
    vk::PipelineColorBlendAttachmentState add = multiply;
    add.srcColorBlendFactor = vk::BlendFactor::eOne;
    add.dstColorBlendFactor = vk::BlendFactor::eOne;
    info.fragment = through;
    info.blend = &multiply;
    g_blending[0] = CreateGraphicsPipeline(device, info);
    info.fragment = light;
    info.blend = &add;
    info.depth_write = false;
    info.depth_compare = vk::CompareOp::eGreaterOrEqual;
    g_blending[1] = CreateGraphicsPipeline(device, info);
    return g_refracting.pipeline && g_blending[0].pipeline && g_blending[1].pipeline;
}

void DeviceGone() {
    g_behind = {};
}

void Choose(bool refraction) {
    g_refraction = refraction;
}

bool Resize(vk::Extent2D extent) {
    g_memory->Destroy(g_behind);
    g_behind = g_memory->CreateImage(Look::SceneFormat, extent,
                                     vk::ImageUsageFlagBits::eColorAttachment |
                                         vk::ImageUsageFlagBits::eSampled |
                                         vk::ImageUsageFlagBits::eTransferDst,
                                     vk::ImageAspectFlagBits::eColor);
    if (!g_behind.image) {
        return false;
    }
    const vk::DescriptorImageInfo info{
        .imageView = g_behind.view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const vk::DescriptorImageInfo scene_info{
        .imageView = Look::SceneView(),
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const std::array<vk::WriteDescriptorSet, 2> writes{{
        {.dstSet = g_set,
         .dstBinding = 0,
         .descriptorCount = 1,
         .descriptorType = vk::DescriptorType::eCombinedImageSampler,
         .pImageInfo = &info},
        {.dstSet = g_scene_set,
         .dstBinding = 0,
         .descriptorCount = 1,
         .descriptorType = vk::DescriptorType::eCombinedImageSampler,
         .pImageInfo = &scene_info},
    }};
    g_device->device.updateDescriptorSets(writes, {}, g_device->dispatch);
    g_behind_ready = false;
    return true;
}

vk::ImageView BehindView() {
    return g_behind.view;
}

vk::Image BehindImage() {
    return g_behind.image;
}

bool FogsOnce(const Scene::Header& header, const u8* data) {
    return g_refraction && g_pane_fog.pipeline && Fog::BehindReady() &&
           header.draw_commands[static_cast<u32>(Scene::DrawList::Glass)] != 0 &&
           header.effects.background == 0 && header.effects.water_draws == 0 &&
           !Effects::HasTransparentFg(header) &&
           !Particles::HasDraws(header, data, Particles::Group::LowOpaque) &&
           !Particles::HasDraws(header, data, Particles::Group::LowTransparent);
}

void Prepare(vk::CommandBuffer cmd) {
    if (g_behind_ready) {
        return;
    }
    g_behind_ready = true;
    const auto& dl = g_device->dispatch;
    const vk::ImageMemoryBarrier2 to_clear{
        .dstStageMask = vk::PipelineStageFlagBits2::eClear,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = g_behind.image,
        .subresourceRange = ColorRange,
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &to_clear}, dl);
    cmd.clearColorImage(g_behind.image, vk::ImageLayout::eTransferDstOptimal,
                        vk::ClearColorValue{.float32 = std::array<float, 4>{}}, ColorRange, dl);
    const vk::ImageMemoryBarrier2 to_read{
        .srcStageMask = vk::PipelineStageFlagBits2::eClear,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask =
            vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        .image = g_behind.image,
        .subresourceRange = ColorRange,
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &to_read}, dl);
}

namespace {

// Copies the scene's colour and draws the fog over the copy, as the game's BackupColorBuffer2
// does. Leaves the copy readable and the scene's colour and depth as attachments. If fogs_once is
// true, the scene's image and the copy's change places.
void RecordCopy(vk::CommandBuffer cmd, u64 address, const Image& depth, vk::Extent2D extent,
                bool fogs_once) {
    const auto& dl = g_device->dispatch;
    const vk::Image scene = fogs_once ? g_behind.image : Look::SceneImage();
    const Image copy = fogs_once ? Image{.image = Look::SceneImage(), .view = Look::SceneView()}
                                 : Image{.image = g_behind.image, .view = g_behind.view};
    constexpr auto ReadLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    constexpr vk::AccessFlags2 Sampled = vk::AccessFlagBits2::eShaderSampledRead;
    if (Fog::BehindReady()) {
        // The copy and the fog over it as one pass, which reads the scene. The last frame's panes
        // sampled the copy, or its meter and its picture the scene's image.
        const std::array<vk::ImageMemoryBarrier2, 3> to_fog{{
            {.srcStageMask = Output,
             .srcAccessMask = ColorWrite,
             .dstStageMask = Fragment,
             .dstAccessMask = Sampled,
             .oldLayout = ColorLayout,
             .newLayout = ReadLayout,
             .image = scene,
             .subresourceRange = ColorRange},
            {.srcStageMask =
                 fogs_once ? Fragment | vk::PipelineStageFlagBits2::eComputeShader : Fragment,
             .dstStageMask = Output,
             .dstAccessMask = ColorWrite,
             .oldLayout = vk::ImageLayout::eUndefined,
             .newLayout = ColorLayout,
             .image = copy.image,
             .subresourceRange = ColorRange},
            {.srcStageMask = DepthTests,
             .srcAccessMask = DepthAccess,
             .dstStageMask = Fragment,
             .dstAccessMask = Sampled,
             .oldLayout = DepthLayout,
             .newLayout = DepthReadLayout,
             .image = depth.image,
             .subresourceRange = DepthRange},
        }};
        cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(to_fog.size()),
                              .pImageMemoryBarriers = to_fog.data()},
                             dl);
        const vk::RenderingAttachmentInfo behind{
            .imageView = copy.view,
            .imageLayout = ColorLayout,
            .loadOp = vk::AttachmentLoadOp::eDontCare,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        cmd.beginRendering({.renderArea = {{0, 0}, extent},
                            .layerCount = 1,
                            .colorAttachmentCount = 1,
                            .pColorAttachments = &behind},
                           dl);
        Fog::RecordBehind(cmd, address, extent, fogs_once);
        cmd.endRendering(dl);
        // The panes, into the scene.
        const std::array<vk::ImageMemoryBarrier2, 3> to_panes{{
            {.srcStageMask = Fragment,
             .dstStageMask = Output,
             .dstAccessMask = ColorAccess,
             .oldLayout = ReadLayout,
             .newLayout = ColorLayout,
             .image = scene,
             .subresourceRange = ColorRange},
            {.srcStageMask = Output,
             .srcAccessMask = ColorWrite,
             .dstStageMask = Fragment,
             .dstAccessMask = Sampled,
             .oldLayout = ColorLayout,
             .newLayout = ReadLayout,
             .image = copy.image,
             .subresourceRange = ColorRange},
            {.srcStageMask = Fragment,
             .dstStageMask = DepthTests,
             .dstAccessMask = DepthAccess,
             .oldLayout = DepthReadLayout,
             .newLayout = DepthLayout,
             .image = depth.image,
             .subresourceRange = DepthRange},
        }};
        cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(to_panes.size()),
                              .pImageMemoryBarriers = to_panes.data()},
                             dl);
        return;
    }

    // Without the fog, the scene so far to the copy. The last frame's panes sampled the copy.
    const std::array<vk::ImageMemoryBarrier2, 3> to_copy{{
        {.srcStageMask = Output,
         .srcAccessMask = ColorWrite,
         .dstStageMask = Copy,
         .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
         .oldLayout = ColorLayout,
         .newLayout = SourceLayout,
         .image = scene,
         .subresourceRange = ColorRange},
        {.srcStageMask = Fragment,
         .dstStageMask = Copy,
         .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
         .oldLayout = vk::ImageLayout::eUndefined,
         .newLayout = TargetLayout,
         .image = g_behind.image,
         .subresourceRange = ColorRange},
        {.srcStageMask = DepthTests,
         .srcAccessMask = DepthAccess,
         .dstStageMask = Fragment,
         .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
         .oldLayout = DepthLayout,
         .newLayout = DepthReadLayout,
         .image = depth.image,
         .subresourceRange = DepthRange},
    }};
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(to_copy.size()),
                          .pImageMemoryBarriers = to_copy.data()},
                         dl);
    const vk::ImageCopy region{
        .srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .extent = vk::Extent3D{extent.width, extent.height, 1},
    };
    cmd.copyImage(scene, SourceLayout, g_behind.image, TargetLayout, region, dl);

    // The fog over the copy.
    const std::array<vk::ImageMemoryBarrier2, 2> copied{{
        {.srcStageMask = Copy,
         .dstStageMask = Output,
         .dstAccessMask = ColorAccess,
         .oldLayout = SourceLayout,
         .newLayout = ColorLayout,
         .image = scene,
         .subresourceRange = ColorRange},
        {.srcStageMask = Copy,
         .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
         .dstStageMask = Output,
         .dstAccessMask = ColorAccess,
         .oldLayout = TargetLayout,
         .newLayout = ColorLayout,
         .image = g_behind.image,
         .subresourceRange = ColorRange},
    }};
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(copied.size()),
                          .pImageMemoryBarriers = copied.data()},
                         dl);
    const vk::RenderingAttachmentInfo behind{
        .imageView = g_behind.view,
        .imageLayout = ColorLayout,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmd.beginRendering({.renderArea = {{0, 0}, extent},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &behind},
                       dl);
    Fog::RecordApply(cmd, address, extent);
    cmd.endRendering(dl);

    // The panes, into the scene.
    const std::array<vk::ImageMemoryBarrier2, 2> to_panes{{
        {.srcStageMask = Output,
         .srcAccessMask = ColorWrite,
         .dstStageMask = Fragment,
         .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
         .oldLayout = ColorLayout,
         .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
         .image = g_behind.image,
         .subresourceRange = ColorRange},
        {.srcStageMask = Fragment,
         .dstStageMask = DepthTests,
         .dstAccessMask = DepthAccess,
         .oldLayout = DepthReadLayout,
         .newLayout = DepthLayout,
         .image = depth.image,
         .subresourceRange = DepthRange},
    }};
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(to_panes.size()),
                          .pImageMemoryBarriers = to_panes.data()},
                         dl);
}

} // namespace

void Record(vk::CommandBuffer cmd, const Scene::Header& header, u64 address, vk::Buffer buffer,
            u64 offset, const Image& depth, vk::Extent2D extent, bool fogs_once) {
    constexpr Scene::DrawList List = Scene::DrawList::Glass;
    const u32 count = header.draw_commands[static_cast<u32>(List)];
    const bool readers = header.effects.background != 0 || header.effects.water_draws != 0;
    if (count == 0 && !readers) {
        return;
    }
    const auto& dl = g_device->dispatch;
    // Without refraction the panes read no copy; the water and the effects' programs still do.
    if (g_refraction || readers) {
        RecordCopy(cmd, address, depth, extent, fogs_once);
    } else {
        // The panes blend over the scene's colour and test its depth.
        const vk::MemoryBarrier2 written{
            .srcStageMask = Output | DepthTests,
            .srcAccessMask = ColorWrite | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
            .dstStageMask = Output | DepthTests,
            .dstAccessMask = ColorAccess | DepthAccess,
        };
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &written}, dl);
    }
    if (count == 0) {
        return;
    }
    const vk::RenderingAttachmentInfo scene_attachment{
        .imageView = fogs_once ? g_behind.view : Look::SceneView(),
        .imageLayout = ColorLayout,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    const vk::RenderingAttachmentInfo depth_attachment{
        .imageView = depth.view,
        .imageLayout = DepthLayout,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmd.beginRendering({.renderArea = {{0, 0}, extent},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &scene_attachment,
                        .pDepthAttachment = &depth_attachment},
                       dl);
    // A negative height keeps the game's y-up clip space.
    const vk::Viewport viewport = Upscaler::SceneViewport(extent);
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, extent}, dl);
    const std::array sets{Textures::Set(), Shadows::Set(), fogs_once ? g_scene_set : g_set};
    const GlassPush push{
        .draws = address + Scene::DrawsOffset,
        .materials = address + Scene::GlassMaterialsOffset(header.room),
        .light = address + Scene::LightOffset,
        .materials_count = header.glass_materials,
    };
    const u64 commands = offset + Scene::CommandsOffset(header.room) +
                         u64{Scene::FirstCommand(header, List)} * sizeof(Scene::Command);
    const std::span<const Pipeline> passes = g_refraction
                                                 ? std::span<const Pipeline>{&g_refracting, 1}
                                                 : std::span<const Pipeline>{g_blending};
    for (const Pipeline& pipeline : passes) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0, sets, {}, dl);
        cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                          &push, dl);
        cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
        cmd.drawIndexedIndirect(buffer, commands, count, sizeof(Scene::Command), dl);
    }
    cmd.endRendering(dl);
}

void RecordPaneFog(vk::CommandBuffer cmd, const Scene::Header& header, u64 address,
                   vk::Buffer buffer, u64 offset, vk::Extent2D extent) {
    constexpr Scene::DrawList List = Scene::DrawList::Glass;
    const auto& dl = g_device->dispatch;
    constexpr auto ReadLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    // The panes drew into g_behind and sampled the scene's image.
    const std::array<vk::ImageMemoryBarrier2, 2> to_fog{{
        {.srcStageMask = Output,
         .srcAccessMask = ColorWrite,
         .dstStageMask = Fragment,
         .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
         .oldLayout = ColorLayout,
         .newLayout = ReadLayout,
         .image = g_behind.image,
         .subresourceRange = ColorRange},
        {.srcStageMask = Fragment,
         .dstStageMask = Output,
         .dstAccessMask = ColorAccess,
         .oldLayout = ReadLayout,
         .newLayout = ColorLayout,
         .image = Look::SceneImage(),
         .subresourceRange = ColorRange},
    }};
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(to_fog.size()),
                          .pImageMemoryBarriers = to_fog.data()},
                         dl);
    const vk::RenderingAttachmentInfo scene_attachment{
        .imageView = Look::SceneView(),
        .imageLayout = ColorLayout,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmd.beginRendering({.renderArea = {{0, 0}, extent},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &scene_attachment},
                       dl);
    // Every pixel that a pane wrote is in its triangles; the others they cover take the value the
    // scene's image holds again, from the same program.
    cmd.setViewport(0, Upscaler::SceneViewport(extent), dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, extent}, dl);
    const std::array sets{Textures::Set(), Shadows::Set(), Fog::BehindSet()};
    const PaneFogPush push{
        .glass = {.draws = address + Scene::DrawsOffset,
                  .materials = address + Scene::GlassMaterialsOffset(header.room),
                  .light = address + Scene::LightOffset,
                  .materials_count = header.glass_materials},
        .fog = address + Scene::FogOffset,
    };
    const u64 commands = offset + Scene::CommandsOffset(header.room) +
                         u64{Scene::FirstCommand(header, List)} * sizeof(Scene::Command);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_pane_fog.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_pane_fog.layout, 0, sets, {}, dl);
    cmd.pushConstants(g_pane_fog.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                      &push, dl);
    cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
    cmd.drawIndexedIndirect(buffer, commands, header.draw_commands[static_cast<u32>(List)],
                            sizeof(Scene::Command), dl);
    cmd.endRendering(dl);
}

} // namespace Gr2Port::Glass

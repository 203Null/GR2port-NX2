// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <span>
#include <unordered_map>
#include <vector>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "graphics/gr2port/marker_fit.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/shaders/fullscreen_vert.h"
#include "graphics/gr2port/shaders/ui_blur_frag.h"
#include "graphics/gr2port/shaders/ui_blur_history_frag.h"
#include "graphics/gr2port/shaders/ui_blur_history_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_blur_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_color_control_frag.h"
#include "graphics/gr2port/shaders/ui_color_control_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_color_frag.h"
#include "graphics/gr2port/shaders/ui_color_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_copy_frag.h"
#include "graphics/gr2port/shaders/ui_copy_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_frame_frag.h"
#include "graphics/gr2port/shaders/ui_frame_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_gamma_frag.h"
#include "graphics/gr2port/shaders/ui_gamma_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_mask_frag.h"
#include "graphics/gr2port/shaders/ui_mask_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_mask_sprite_frag.h"
#include "graphics/gr2port/shaders/ui_mask_sprite_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_masked_frag.h"
#include "graphics/gr2port/shaders/ui_masked_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_master_text_vert.h"
#include "graphics/gr2port/shaders/ui_master_vert.h"
#include "graphics/gr2port/shaders/ui_movie_frag.h"
#include "graphics/gr2port/shaders/ui_movie_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_pass_flat_text_vert.h"
#include "graphics/gr2port/shaders/ui_pass_flat_vert.h"
#include "graphics/gr2port/shaders/ui_pass_text_vert.h"
#include "graphics/gr2port/shaders/ui_pass_vert.h"
#include "graphics/gr2port/shaders/ui_photo_frag.h"
#include "graphics/gr2port/shaders/ui_photo_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_photo_text_vert.h"
#include "graphics/gr2port/shaders/ui_photo_vert.h"
#include "graphics/gr2port/shaders/ui_present_frag.h"
#include "graphics/gr2port/shaders/ui_present_hdr_frag.h"
#include "graphics/gr2port/shaders/ui_present_world_frag.h"
#include "graphics/gr2port/shaders/ui_skinned_b_text_vert.h"
#include "graphics/gr2port/shaders/ui_skinned_b_vert.h"
#include "graphics/gr2port/shaders/ui_skinned_text_vert.h"
#include "graphics/gr2port/shaders/ui_skinned_vert.h"
#include "graphics/gr2port/shaders/ui_sprite_frag.h"
#include "graphics/gr2port/shaders/ui_sprite_matrix_frag.h"
#include "graphics/gr2port/shaders/ui_sprite_matrix_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_sprite_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_stroke_frag.h"
#include "graphics/gr2port/shaders/ui_stroke_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_stroke_vert.h"
#include "graphics/gr2port/shaders/ui_threshold_frag.h"
#include "graphics/gr2port/shaders/ui_threshold_speedups_frag.h"
#include "graphics/gr2port/shaders/ui_transform_b_text_vert.h"
#include "graphics/gr2port/shaders/ui_transform_b_vert.h"
#include "graphics/gr2port/shaders/ui_transform_text_vert.h"
#include "graphics/gr2port/shaders/ui_transform_vert.h"
#include "graphics/gr2port/textures.h"
#include "graphics/gr2port/ui.h"

namespace Gr2Port::Ui {

namespace {

constexpr vk::ImageSubresourceRange ColorRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
// The game's samplers by their bits: bit 0 clamps, bit 1 filters by point.
constexpr u32 Samplers = 4;
constexpr u32 ClampSampler = 1;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
std::array<vk::Sampler, Samplers> g_samplers;
vk::DescriptorSetLayout g_sampler_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_sampler_set;
std::array<Image, Scene::MaxUiTargets> g_images;
// The size the game gives each target; a target's image is larger where g_screen_scale says.
std::array<vk::Extent2D, Scene::MaxUiTargets> g_sizes;
// How many times wider and taller than the game's picture the images of the targets of its size
// are: the game's back buffers, where its screen drawing goes, and the targets the screen drawing
// reads pixel for pixel with them. The world's picture keeps the render size.
std::array<float, 2> g_screen_scale{1.0f, 1.0f};
std::unordered_map<u64, Pipeline> g_pipelines;
// With dynamic blend, a pipeline for each pair of programs whose interfaces match, made at start:
// the vertex programs write locations 0 and 1 but PassFlat only 0, and each pixel program reads
// the locations in its mask. The strokes' programs pair only with each other.
constexpr u32 VertexPrograms = static_cast<u32>(Scene::UiVertexProgram::Count);
constexpr u32 PixelPrograms = static_cast<u32>(Scene::UiPixelProgram::Count);
constexpr std::array<u32, VertexPrograms> VertexOutputs{3, 1, 3, 3, 3, 3, 3, 3, 3};
constexpr std::array<u32, PixelPrograms> PixelInputs{1, 2, 1, 2, 1, 3, 3, 3,
                                                     2, 2, 2, 2, 1, 3, 3, 3};
constexpr u32 StrokeVertex = static_cast<u32>(Scene::UiVertexProgram::Stroke);
constexpr u32 StrokePixel = static_cast<u32>(Scene::UiPixelProgram::Stroke);
std::array<Pipeline, VertexPrograms * PixelPrograms> g_pairs;
Pipeline g_present;
// With an HDR window, its paper white in units of 10000 nits, else 0.
float g_hdr_white = 0.0f;
// The push descriptor set of the gain image the HDR present reads.
vk::DescriptorSetLayout g_gain_layout;
// The gain images of the targets the world went into as the back buffer.
std::array<Image, Scene::MaxUiTargets> g_gains;
// The copy of the picture the photo filter's view reads, the size of the picture.
Image g_copy;
// This frame's world went into the back buffer with its gain image.
bool g_world_gain = false;
// The world's picture at the game's size for a larger target, which takes it stretched, and the
// stretched picture as the back buffer took it.
Image g_world;
Image g_stretched;
// The larger target the open rendering into g_world is for.
u32 g_world_target = Scene::MaxUiTargets;
// The larger target this frame's world went into through g_world, or MaxUiTargets.
u32 g_world_source = Scene::MaxUiTargets;
// This frame's world went into a larger back buffer through g_world: the back buffer's alpha holds
// the share of the world the screen drawing left, and the present draws that share from g_world.
bool g_world_direct = false;
// The present of a back buffer larger than the world's picture.
Pipeline g_present_world;
u32 g_open_target = Scene::MaxUiTargets;

struct HdrPresentPush {
    u32 picture;
    u32 has_world;
    float white;
};
struct WorldPresentPush {
    u32 picture;
    u32 stretched;
    u32 world;
};
// The shape of the screen the game lays its screen drawing out for.
constexpr float LayoutAspect = 16.0f / 9.0f;
// The vertex programs fit text as ui_text.glsl's TEXT_STAGE does: the chosen aspect is not 16:9,
// so the game stretches its screen drawing.
bool g_narrow_text = false;
// With g_narrow_text: the chosen aspect keeps the whole screen drawing at its 16:9 shape.
bool g_fit_ui = false;

// The draws' device address, then ui_text.glsl's scales, the target's size and the viewport as
// the game gives them, the game's pixels per pixel of the target's image, and 1 when the run's
// strips are drawn as lists.
struct Push {
    u64 draws;
    std::array<float, 2> text_scale;
    std::array<float, 2> fit_scale;
    std::array<float, 2> target_size;
    std::array<float, 4> viewport;
    std::array<float, 2> pixel_scale;
    u32 strip;
    u32 stretched_world;
    u32 world_picture;
};

bool Pairs(u32 vertex_program, u32 pixel_program) {
    return (PixelInputs[pixel_program] & ~VertexOutputs[vertex_program]) == 0 &&
           (vertex_program == StrokeVertex) == (pixel_program == StrokePixel);
}

// Whether a run's draws go through ui_text.glsl's TEXT_STAGE, which draws a strip as a list.
bool FitsText(u32 vertex_program) {
    return g_narrow_text && vertex_program != StrokeVertex;
}

// The scale that gives text its 16:9 shape in a target with the back buffer's shape; 1 for
// targets of other shapes and for a 16:9 back buffer.
std::array<float, 2> TextScale(vk::Extent2D screen, vk::Extent2D target) {
    if (!g_narrow_text || screen.height == 0 || target.height == 0) {
        return {1.0f, 1.0f};
    }
    const float aspect = static_cast<float>(screen.width) / static_cast<float>(screen.height);
    const float shape = static_cast<float>(target.width) / static_cast<float>(target.height);
    if (std::abs(shape - aspect) > 0.01f) {
        return {1.0f, 1.0f};
    }
    return {std::min(1.0f, LayoutAspect / aspect), std::min(1.0f, aspect / LayoutAspect)};
}

// The scale of a run's text and the scale it fits the screen drawing by: with g_fit_ui the screen
// drawing fits by TextScale and text narrows no further.
std::array<std::array<float, 2>, 2> RunScales(vk::Extent2D screen, vk::Extent2D target) {
    const std::array<float, 2> scale = TextScale(screen, target);
    if (g_fit_ui) {
        return {std::array{1.0f, 1.0f}, scale};
    }
    return {scale, std::array{1.0f, 1.0f}};
}

void TargetBarrier(vk::CommandBuffer cmd, u32 target, vk::ImageLayout from, vk::ImageLayout to,
                   vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                   vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
    const vk::ImageMemoryBarrier2 barrier{
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = from,
        .newLayout = to,
        .image = g_images[target].image,
        .subresourceRange = ColorRange,
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier},
                         g_device->dispatch);
}

// Targets rest in ShaderReadOnlyOptimal, where any draw may sample them.
// If gain is not null, it is the rendering's second attachment.
void BeginTarget(vk::CommandBuffer cmd, u32 target, vk::ImageView gain = {}) {
    TargetBarrier(
        cmd, target, vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::ImageLayout::eColorAttachmentOptimal, vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
    const vk::RenderingAttachmentInfo color{
        .imageView = g_images[target].view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    const vk::RenderingAttachmentInfo gain_color{
        .imageView = gain,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eDontCare,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    const std::array colors{color, gain_color};
    cmd.beginRendering({.renderArea = {{0, 0}, g_images[target].extent},
                        .layerCount = 1,
                        .colorAttachmentCount = gain ? 2u : 1u,
                        .pColorAttachments = colors.data()},
                       g_device->dispatch);
    g_open_target = target;
}

void EndTarget(vk::CommandBuffer cmd) {
    cmd.endRendering(g_device->dispatch);
    TargetBarrier(
        cmd, g_open_target, vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eFragmentShader,
        vk::AccessFlagBits2::eShaderSampledRead);
    g_open_target = Scene::MaxUiTargets;
}

// Outside rendering: begins a rendering into image, which rests in ShaderReadOnlyOptimal where
// fragment and compute shaders read it.
void BeginImage(vk::CommandBuffer cmd, const Image& image) {
    ImageBarrier(
        *g_device, cmd, image.image, vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::ImageLayout::eColorAttachmentOptimal,
        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
        vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
    const vk::RenderingAttachmentInfo color{
        .imageView = image.view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmd.beginRendering({.renderArea = {{0, 0}, image.extent},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &color},
                       g_device->dispatch);
}

void EndImage(vk::CommandBuffer cmd, const Image& image) {
    cmd.endRendering(g_device->dispatch);
    ImageBarrier(
        *g_device, cmd, image.image, vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite,
        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
        vk::AccessFlagBits2::eShaderSampledRead);
}

// Whether the target has its gain image, which this makes on first use.
bool GainImage(u32 target) {
    if (!g_gains[target].image) {
        g_gains[target] = g_memory->CreateImage(GainFormat, g_images[target].extent,
                                                vk::ImageUsageFlagBits::eColorAttachment |
                                                    vk::ImageUsageFlagBits::eSampled,
                                                vk::ImageAspectFlagBits::eColor);
        if (!g_gains[target].image) {
            LOG_ERROR(Render_Vulkan, "GR2port UI: no gain image for target {}", target);
        }
    }
    return static_cast<bool>(g_gains[target].image);
}

bool HasImage(const Scene::Header& header, u32 target) {
    return target < header.ui.targets && g_images[target].image;
}

// Whether the world's picture has its image of the game's size and the back buffer's copy of it,
// which this makes on first use.
bool WorldImages(u32 target) {
    if (!g_world.image) {
        g_world = g_memory->CreateImage(TargetFormat, g_sizes[target],
                                        vk::ImageUsageFlagBits::eColorAttachment |
                                            vk::ImageUsageFlagBits::eSampled |
                                            vk::ImageUsageFlagBits::eTransferSrc,
                                        vk::ImageAspectFlagBits::eColor);
        g_stretched = g_memory->CreateImage(TargetFormat, g_images[target].extent,
                                            vk::ImageUsageFlagBits::eSampled |
                                                vk::ImageUsageFlagBits::eTransferSrc |
                                                vk::ImageUsageFlagBits::eTransferDst,
                                            vk::ImageAspectFlagBits::eColor);
        if (!g_world.image || !g_stretched.image) {
            LOG_ERROR(Render_Vulkan, "GR2port UI: no image for the world's picture");
            return false;
        }
        Textures::SetExternal(Scene::UiWorldHandle, g_world.view);
        Textures::SetExternal(Scene::UiStretchedHandle, g_stretched.view);
    }
    return g_world.extent == g_sizes[target] && g_stretched.extent == g_images[target].extent;
}

// Outside rendering: copies the target into g_copy, which this makes on first use.
bool CopyPicture(vk::CommandBuffer cmd, u32 target) {
    const vk::Extent2D extent = g_images[target].extent;
    if (!g_copy.image) {
        g_copy = g_memory->CreateImage(TargetFormat, extent,
                                       vk::ImageUsageFlagBits::eSampled |
                                           vk::ImageUsageFlagBits::eTransferDst,
                                       vk::ImageAspectFlagBits::eColor);
        if (!g_copy.image) {
            LOG_ERROR(Render_Vulkan, "GR2port UI: no image for the picture's copy");
            return false;
        }
        Textures::SetExternal(Scene::UiCopyHandle, g_copy.view);
    }
    if (g_copy.extent != extent) {
        return false;
    }
    TargetBarrier(cmd, target, vk::ImageLayout::eShaderReadOnlyOptimal,
                  vk::ImageLayout::eTransferSrcOptimal,
                  vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                  vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eCopy,
                  vk::AccessFlagBits2::eTransferRead);
    ImageBarrier(*g_device, cmd, g_copy.image, vk::ImageLayout::eUndefined,
                 vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eFragmentShader,
                 vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eCopy,
                 vk::AccessFlagBits2::eTransferWrite);
    const vk::ImageCopy region{
        .srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .extent = {extent.width, extent.height, 1},
    };
    cmd.copyImage(g_images[target].image, vk::ImageLayout::eTransferSrcOptimal, g_copy.image,
                  vk::ImageLayout::eTransferDstOptimal, region, g_device->dispatch);
    TargetBarrier(cmd, target, vk::ImageLayout::eTransferSrcOptimal,
                  vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eCopy,
                  vk::AccessFlagBits2::eTransferRead, vk::PipelineStageFlagBits2::eFragmentShader,
                  vk::AccessFlagBits2::eShaderSampledRead);
    ImageBarrier(*g_device, cmd, g_copy.image, vk::ImageLayout::eTransferDstOptimal,
                 vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eCopy,
                 vk::AccessFlagBits2::eTransferWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                 vk::AccessFlagBits2::eShaderSampledRead);
    return true;
}

vk::BlendFactor Factor(u32 value) {
    switch (value) {
    case 1:
        return vk::BlendFactor::eOne;
    case 2:
        return vk::BlendFactor::eSrcColor;
    case 3:
        return vk::BlendFactor::eOneMinusSrcColor;
    case 4:
        return vk::BlendFactor::eSrcAlpha;
    case 5:
        return vk::BlendFactor::eOneMinusSrcAlpha;
    case 6:
        return vk::BlendFactor::eDstAlpha;
    case 7:
        return vk::BlendFactor::eOneMinusDstAlpha;
    case 8:
        return vk::BlendFactor::eDstColor;
    case 9:
        return vk::BlendFactor::eOneMinusDstColor;
    case 10:
        return vk::BlendFactor::eSrcAlphaSaturate;
    case 13:
        return vk::BlendFactor::eConstantColor;
    case 14:
        return vk::BlendFactor::eOneMinusConstantColor;
    case 19:
        return vk::BlendFactor::eConstantAlpha;
    case 20:
        return vk::BlendFactor::eOneMinusConstantAlpha;
    default:
        return vk::BlendFactor::eZero;
    }
}

vk::BlendOp Operation(u32 value) {
    switch (value) {
    case 1:
        return vk::BlendOp::eSubtract;
    case 2:
        return vk::BlendOp::eMin;
    case 3:
        return vk::BlendOp::eMax;
    case 4:
        return vk::BlendOp::eReverseSubtract;
    default:
        return vk::BlendOp::eAdd;
    }
}

// CB_BLEND0_CONTROL: the colour's source factor, operation and destination factor from bit 0, the
// alpha's from bit 16, separate alpha at bit 29 and the enable at bit 30.
vk::PipelineColorBlendAttachmentState BlendState(u32 control) {
    const bool separate = (control >> 29 & 1) != 0;
    const u32 alpha = separate ? control >> 16 : control;
    return {
        .blendEnable = (control >> 30 & 1) != 0,
        .srcColorBlendFactor = Factor(control & 0x1f),
        .dstColorBlendFactor = Factor(control >> 8 & 0x1f),
        .colorBlendOp = Operation(control >> 5 & 7),
        .srcAlphaBlendFactor = Factor(alpha & 0x1f),
        .dstAlphaBlendFactor = Factor(alpha >> 8 & 0x1f),
        .alphaBlendOp = Operation(alpha >> 5 & 7),
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
}

// A screen draw's blend over the world in an HDR picture. The alpha holds the share of the world
// the draws leave, which the present gives the world's gain: none under an opaque draw, and under a
// draw that multiplies the world the share stays, as the colour it leaves caps it.
vk::PipelineColorBlendAttachmentState WorldBlendState(u32 control) {
    vk::PipelineColorBlendAttachmentState blend = BlendState(control);
    if (!blend.blendEnable) {
        blend.blendEnable = true;
        blend.srcColorBlendFactor = vk::BlendFactor::eOne;
        blend.dstColorBlendFactor = vk::BlendFactor::eZero;
        blend.colorBlendOp = vk::BlendOp::eAdd;
    }
    blend.srcAlphaBlendFactor = vk::BlendFactor::eZero;
    blend.dstAlphaBlendFactor = blend.srcColorBlendFactor == vk::BlendFactor::eDstColor
                                    ? vk::BlendFactor::eOne
                                    : blend.dstColorBlendFactor;
    blend.alphaBlendOp = vk::BlendOp::eAdd;
    return blend;
}

std::span<const u32> VertexCode(u32 program) {
    const bool text = FitsText(program);
    switch (static_cast<Scene::UiVertexProgram>(program)) {
    case Scene::UiVertexProgram::Pass:
        return text ? std::span<const u32>{UI_PASS_TEXT_VERT} : UI_PASS_VERT;
    case Scene::UiVertexProgram::PassFlat:
        return text ? std::span<const u32>{UI_PASS_FLAT_TEXT_VERT} : UI_PASS_FLAT_VERT;
    case Scene::UiVertexProgram::Master:
        return text ? std::span<const u32>{UI_MASTER_TEXT_VERT} : UI_MASTER_VERT;
    case Scene::UiVertexProgram::TransformB:
        return text ? std::span<const u32>{UI_TRANSFORM_B_TEXT_VERT} : UI_TRANSFORM_B_VERT;
    case Scene::UiVertexProgram::Transform:
        return text ? std::span<const u32>{UI_TRANSFORM_TEXT_VERT} : UI_TRANSFORM_VERT;
    case Scene::UiVertexProgram::Skinned:
        return text ? std::span<const u32>{UI_SKINNED_TEXT_VERT} : UI_SKINNED_VERT;
    case Scene::UiVertexProgram::Photo:
        return text ? std::span<const u32>{UI_PHOTO_TEXT_VERT} : UI_PHOTO_VERT;
    case Scene::UiVertexProgram::Stroke:
        return UI_STROKE_VERT;
    default:
        return text ? std::span<const u32>{UI_SKINNED_B_TEXT_VERT} : UI_SKINNED_B_VERT;
    }
}

// A program's code, or with the experimental speedups (Settings::Speedups) its variant of them.
std::span<const u32> Pick(std::span<const u32> code, std::span<const u32> speedups) {
    return Settings::Speedups() ? speedups : code;
}

std::span<const u32> PixelCode(u32 program) {
    switch (static_cast<Scene::UiPixelProgram>(program)) {
    case Scene::UiPixelProgram::Color:
        return Pick(UI_COLOR_FRAG, UI_COLOR_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Copy:
        return Pick(UI_COPY_FRAG, UI_COPY_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Gamma:
        return Pick(UI_GAMMA_FRAG, UI_GAMMA_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Threshold:
        return Pick(UI_THRESHOLD_FRAG, UI_THRESHOLD_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Movie:
        return Pick(UI_MOVIE_FRAG, UI_MOVIE_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Sprite:
        return Pick(UI_SPRITE_FRAG, UI_SPRITE_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Frame:
        return Pick(UI_FRAME_FRAG, UI_FRAME_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Masked:
        return Pick(UI_MASKED_FRAG, UI_MASKED_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Blur:
        return Pick(UI_BLUR_FRAG, UI_BLUR_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::BlurHistory:
        return Pick(UI_BLUR_HISTORY_FRAG, UI_BLUR_HISTORY_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Photo:
        return Pick(UI_PHOTO_FRAG, UI_PHOTO_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Mask:
        return Pick(UI_MASK_FRAG, UI_MASK_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::MaskSprite:
        return Pick(UI_MASK_SPRITE_FRAG, UI_MASK_SPRITE_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::Stroke:
        return Pick(UI_STROKE_FRAG, UI_STROKE_SPEEDUPS_FRAG);
    case Scene::UiPixelProgram::SpriteMatrix:
        return Pick(UI_SPRITE_MATRIX_FRAG, UI_SPRITE_MATRIX_SPEEDUPS_FRAG);
    default:
        return Pick(UI_COLOR_CONTROL_FRAG, UI_COLOR_CONTROL_SPEEDUPS_FRAG);
    }
}

// A pipeline per pair of programs and blend, made when a frame first draws with them.
const Pipeline& PipelineFor(const Scene::UiRun& run, bool over_world) {
    const u64 key =
        u64{over_world} << 48 | u64{run.vertex} << 40 | u64{run.pixel} << 32 | run.blend;
    const auto [entry, added] = g_pipelines.try_emplace(key);
    if (added) {
        const vk::PipelineColorBlendAttachmentState blend =
            over_world ? WorldBlendState(run.blend) : BlendState(run.blend);
        const std::array sets{Textures::SetLayout(), g_sampler_layout};
        entry->second = CreateGraphicsPipeline(*g_device, {
                                                              .vertex = VertexCode(run.vertex),
                                                              .fragment = PixelCode(run.pixel),
                                                              .color = TargetFormat,
                                                              .blend = &blend,
                                                              .dynamic_topology = true,
                                                              .push_constant_bytes = sizeof(Push),
                                                              .set_layouts = sets,
                                                          });
        LOG_INFO(Render_Vulkan, "GR2port UI: pipeline of programs {} {}, blend {:#x}: {}",
                 run.vertex, run.pixel, run.blend, entry->second.pipeline ? "made" : "failed");
    }
    return entry->second;
}

// Whether one of run's draws in packet, with room, copies a movie's frame over the picture.
bool HasMovie(const u8* packet, const Scene::Room& room, const Scene::UiRun& run) {
    const u32 end = std::min(run.first + run.count, room.ui_draws);
    const u64 draws = Scene::UiDrawsOffset(room);
    for (u32 i = run.first; i < end; i++) {
        u32 flags;
        std::memcpy(&flags,
                    packet + draws + u64{i} * sizeof(Scene::UiDraw) +
                        offsetof(Scene::UiDraw, flags),
                    sizeof(flags));
        if ((flags & Scene::UiDrawMovie) != 0) {
            return true;
        }
    }
    return false;
}

// Ends the rendering into g_world and stretches it into g_stretched, which target takes as it is.
// Both rest where the present samples them.
void StretchWorld(vk::CommandBuffer cmd, u32 target) {
    const auto& dl = g_device->dispatch;
    constexpr auto Blit = vk::PipelineStageFlagBits2::eBlit;
    constexpr auto Copy = vk::PipelineStageFlagBits2::eCopy;
    constexpr auto Fragment = vk::PipelineStageFlagBits2::eFragmentShader;
    constexpr auto Read = vk::AccessFlagBits2::eTransferRead;
    constexpr auto Write = vk::AccessFlagBits2::eTransferWrite;
    constexpr auto Sampled = vk::AccessFlagBits2::eShaderSampledRead;
    cmd.endRendering(dl);
    ImageBarrier(*g_device, cmd, g_world.image, vk::ImageLayout::eColorAttachmentOptimal,
                 vk::ImageLayout::eTransferSrcOptimal,
                 vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                 vk::AccessFlagBits2::eColorAttachmentWrite, Blit, Read);
    ImageBarrier(*g_device, cmd, g_stretched.image, vk::ImageLayout::eUndefined,
                 vk::ImageLayout::eTransferDstOptimal, Fragment, vk::AccessFlagBits2::eNone, Blit,
                 Write);
    const auto corner = [](vk::Extent2D extent) {
        return vk::Offset3D{static_cast<s32>(extent.width), static_cast<s32>(extent.height), 1};
    };
    const vk::ImageBlit region{
        .srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .srcOffsets = std::array{vk::Offset3D{}, corner(g_world.extent)},
        .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .dstOffsets = std::array{vk::Offset3D{}, corner(g_stretched.extent)},
    };
    cmd.blitImage(g_world.image, vk::ImageLayout::eTransferSrcOptimal, g_stretched.image,
                  vk::ImageLayout::eTransferDstOptimal, region, vk::Filter::eLinear, dl);
    ImageBarrier(*g_device, cmd, g_world.image, vk::ImageLayout::eTransferSrcOptimal,
                 vk::ImageLayout::eShaderReadOnlyOptimal, Blit, Read, Fragment, Sampled);
    ImageBarrier(*g_device, cmd, g_stretched.image, vk::ImageLayout::eTransferDstOptimal,
                 vk::ImageLayout::eTransferSrcOptimal, Blit, Write, Copy, Read);
    TargetBarrier(cmd, target, vk::ImageLayout::eShaderReadOnlyOptimal,
                  vk::ImageLayout::eTransferDstOptimal, Fragment, Sampled, Copy, Write);
    const vk::ImageCopy copy{
        .srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .extent = {g_stretched.extent.width, g_stretched.extent.height, 1},
    };
    cmd.copyImage(g_stretched.image, vk::ImageLayout::eTransferSrcOptimal, g_images[target].image,
                  vk::ImageLayout::eTransferDstOptimal, copy, dl);
    ImageBarrier(*g_device, cmd, g_stretched.image, vk::ImageLayout::eTransferSrcOptimal,
                 vk::ImageLayout::eShaderReadOnlyOptimal, Copy, Read, Fragment, Sampled);
    TargetBarrier(cmd, target, vk::ImageLayout::eTransferDstOptimal,
                  vk::ImageLayout::eShaderReadOnlyOptimal, Copy, Write, Fragment, Sampled);
}

// Clears to black the open target's area outside its middle at fit_scale of its size: beside a
// movie's frame, which ui_text.glsl fits there.
void ClearSides(vk::CommandBuffer cmd, vk::Extent2D target, std::array<float, 2> fit_scale) {
    // The sides' inner edges, rounded outward: the frame draws over any overlap.
    const auto side = [](u32 size, float scale) {
        return static_cast<u32>(std::ceil(0.5f * static_cast<float>(size) * (1.0f - scale)));
    };
    const u32 x = std::min(side(target.width, fit_scale[0]), target.width / 2);
    const u32 y = std::min(side(target.height, fit_scale[1]), target.height / 2);
    std::array<vk::ClearRect, 4> rects;
    u32 count = 0;
    const auto add = [&](u32 left, u32 top, u32 width, u32 height) {
        if (width != 0 && height != 0) {
            rects[count++] = vk::ClearRect{
                .rect = {{static_cast<s32>(left), static_cast<s32>(top)}, {width, height}},
                .layerCount = 1,
            };
        }
    };
    add(0, 0, x, target.height);
    add(target.width - x, 0, x, target.height);
    add(x, 0, target.width - 2 * x, y);
    add(x, target.height - y, target.width - 2 * x, y);
    if (count == 0) {
        return;
    }
    const vk::ClearAttachment black{
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .colorAttachment = 0,
        .clearValue = {.color = vk::ClearColorValue{.float32 = std::array{0.0f, 0.0f, 0.0f, 1.0f}}},
    };
    cmd.clearAttachments(black, std::span{rects.data(), count}, g_device->dispatch);
}

} // namespace

bool Start(const Device& device, Memory& memory) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    for (u32 i = 0; i < Samplers; i++) {
        const auto filter = (i & 2) != 0 ? vk::Filter::eNearest : vk::Filter::eLinear;
        const auto address = (i & ClampSampler) != 0 ? vk::SamplerAddressMode::eClampToEdge
                                                     : vk::SamplerAddressMode::eRepeat;
        g_samplers[i] = device.device
                            .createSampler(
                                {
                                    .magFilter = filter,
                                    .minFilter = filter,
                                    .mipmapMode = vk::SamplerMipmapMode::eLinear,
                                    .addressModeU = address,
                                    .addressModeV = address,
                                    .addressModeW = address,
                                    .maxLod = VK_LOD_CLAMP_NONE,
                                },
                                nullptr, dl)
                            .value;
        if (!g_samplers[i]) {
            return false;
        }
    }
    const vk::DescriptorSetLayoutBinding binding{0, vk::DescriptorType::eSampler, Samplers,
                                                 vk::ShaderStageFlagBits::eFragment,
                                                 g_samplers.data()};
    g_sampler_layout = CreateSetLayout(device, std::span{&binding, 1});
    const vk::DescriptorPoolSize size{vk::DescriptorType::eSampler, Samplers};
    g_pool = device.device
                 .createDescriptorPool({.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size},
                                       nullptr, dl)
                 .value;
    if (!g_sampler_layout || !g_pool) {
        return false;
    }
    const auto [result, sets] = device.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = 1, .pSetLayouts = &g_sampler_layout}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_sampler_set = sets.front();
    const vk::DescriptorSetLayoutBinding gain_binding{0, vk::DescriptorType::eSampledImage, 1,
                                                      vk::ShaderStageFlagBits::eFragment};
    g_gain_layout = device.device
                        .createDescriptorSetLayout(
                            {.flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
                             .bindingCount = 1,
                             .pBindings = &gain_binding},
                            nullptr, dl)
                        .value;
    if (!g_gain_layout) {
        return false;
    }
    // Frame generation and the HDR present take the back buffer at the size the game gives it.
    if (!Settings::Get().graphics.frame_generation && !Settings::Get().display.hdr) {
        g_screen_scale = GamePatches::ScreenDrawingScale();
    }
    if (g_screen_scale[0] != 1.0f || g_screen_scale[1] != 1.0f) {
        LOG_INFO(Render_Vulkan,
                 "GR2port UI: the screen drawing is {:.3f} by {:.3f} times the render size",
                 g_screen_scale[0], g_screen_scale[1]);
    }
    const float aspect = GamePatches::AspectRatio();
    if (std::abs(aspect - LayoutAspect) > 0.01f) {
        g_narrow_text = true;
        g_fit_ui = GamePatches::FitsUi();
        if (g_fit_ui) {
            LOG_INFO(Render_Vulkan,
                     "GR2port UI: the screen drawing keeps its 16:9 shape in the middle of a "
                     "{:.3f} screen",
                     aspect);
        } else {
            LOG_INFO(Render_Vulkan, "GR2port UI: text keeps its 16:9 shape on a {:.3f} screen",
                     aspect);
        }
    }
    if (!device.dynamic_blend) {
        LOG_WARNING(Render_Vulkan,
                    "GR2port UI: the device has no dynamic blend; pipelines are made on first use");
        return true;
    }
    const std::array pipeline_sets{Textures::SetLayout(), g_sampler_layout};
    PipelineBatch batch{device};
    u32 made = 0;
    for (u32 vertex = 0; vertex < VertexPrograms; vertex++) {
        for (u32 pixel = 0; pixel < PixelPrograms; pixel++) {
            if (!Pairs(vertex, pixel)) {
                continue;
            }
            batch.Add(g_pairs[vertex * PixelPrograms + pixel],
                      {
                          .vertex = VertexCode(vertex),
                          .fragment = PixelCode(pixel),
                          .color = TargetFormat,
                          .dynamic_topology = true,
                          .dynamic_blend = true,
                          .push_constant_bytes = sizeof(Push),
                          .set_layouts = pipeline_sets,
                      });
            made++;
        }
    }
    if (!batch.Build()) {
        return false;
    }
    LOG_INFO(Render_Vulkan, "GR2port UI: {} pipelines made at start", made);
    return true;
}

void DeviceGone() {
    g_images = {};
    g_gains = {};
    g_copy = {};
    g_world = {};
    g_stretched = {};
    g_pipelines.clear();
    g_present = {};
    g_present_world = {};
}

bool FitsScreen() {
    return g_fit_ui;
}

bool Resize(vk::Format window_format, float hdr_white) {
    DestroyPipeline(*g_device, g_present);
    DestroyPipeline(*g_device, g_present_world);
    g_hdr_white = hdr_white;
    const bool hdr = hdr_white > 0.0f;
    const std::array sets{Textures::SetLayout(), g_sampler_layout, g_gain_layout};
    g_present = CreateGraphicsPipeline(
        *g_device, {
                       .vertex = FULLSCREEN_VERT,
                       .fragment = hdr ? std::span<const u32>{UI_PRESENT_HDR_FRAG}
                                       : std::span<const u32>{UI_PRESENT_FRAG},
                       .color = window_format,
                       .push_constant_bytes = hdr ? u32{sizeof(HdrPresentPush)} : u32{sizeof(u32)},
                       .set_layouts = std::span{sets}.first(hdr ? 3 : 2),
                   });
    if (!hdr && (g_screen_scale[0] != 1.0f || g_screen_scale[1] != 1.0f)) {
        g_present_world =
            CreateGraphicsPipeline(*g_device, {
                                                  .vertex = FULLSCREEN_VERT,
                                                  .fragment = UI_PRESENT_WORLD_FRAG,
                                                  .color = window_format,
                                                  .push_constant_bytes = sizeof(WorldPresentPush),
                                                  .set_layouts = std::span{sets}.first(2),
                                              });
        if (!g_present_world.pipeline) {
            return false;
        }
    }
    return static_cast<bool>(g_present.pipeline);
}

void Prepare(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet, u64 frame) {
    const auto& dl = g_device->dispatch;
    g_world_gain = false;
    g_world_direct = false;
    g_world_source = Scene::MaxUiTargets;
    static std::vector<u32> dynamic;
    const u32 dynamic_count = std::min(header.ui.dynamic, header.room.ui_dynamic_textures);
    dynamic.resize(dynamic_count);
    std::memcpy(dynamic.data(), packet + Scene::UiDynamicOffset(header.room),
                dynamic_count * sizeof(u32));
    Textures::Refresh(cmd, frame, std::span{dynamic}.first(dynamic_count));

    std::array<Scene::UiTarget, Scene::MaxUiTargets> targets;
    const u32 count = std::min(header.ui.targets, Scene::MaxUiTargets);
    std::memcpy(targets.data(), packet + Scene::UiTargetsOffset, count * sizeof(Scene::UiTarget));
    const u32 picture = header.ui.picture < count ? header.ui.picture : 0;
    for (u32 i = 0; i < count; i++) {
        if (g_images[i].image) {
            continue;
        }
        g_sizes[i] = vk::Extent2D{targets[i].width, targets[i].height};
        const bool screen = targets[i].width == targets[picture].width &&
                            targets[i].height == targets[picture].height;
        const auto scaled = [screen](u32 size, float scale) {
            return screen ? static_cast<u32>(std::lround(static_cast<float>(size) * scale)) : size;
        };
        g_images[i] = g_memory->CreateImage(
            TargetFormat,
            {scaled(targets[i].width, g_screen_scale[0]),
             scaled(targets[i].height, g_screen_scale[1])},
            vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
                vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc,
            vk::ImageAspectFlagBits::eColor);
        if (!g_images[i].image) {
            LOG_ERROR(Render_Vulkan, "GR2port UI: no image for target {}, {}x{}", i,
                      targets[i].width, targets[i].height);
            continue;
        }
        TargetBarrier(cmd, i, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                      vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone,
                      vk::PipelineStageFlagBits2::eClear, vk::AccessFlagBits2::eTransferWrite);
        cmd.clearColorImage(g_images[i].image, vk::ImageLayout::eTransferDstOptimal,
                            vk::ClearColorValue{.float32 = std::array<float, 4>{0, 0, 0, 1}},
                            ColorRange, dl);
        TargetBarrier(
            cmd, i, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
            vk::PipelineStageFlagBits2::eClear, vk::AccessFlagBits2::eTransferWrite,
            vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead);
        Textures::SetExternal(Scene::UiTargetHandles + i, g_images[i].view);
    }
}

vk::Extent2D BeginWorld(vk::CommandBuffer cmd, const Scene::Header& header, bool hdr) {
    const u32 world = header.ui.world;
    if (!HasImage(header, world)) {
        return {};
    }
    // A larger target takes the world's picture stretched, from an image of the game's size.
    if (g_images[world].extent != g_sizes[world] && WorldImages(world)) {
        ImageBarrier(*g_device, cmd, g_world.image, vk::ImageLayout::eUndefined,
                     vk::ImageLayout::eColorAttachmentOptimal,
                     vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eNone,
                     vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                     vk::AccessFlagBits2::eColorAttachmentWrite);
        const vk::RenderingAttachmentInfo color{
            .imageView = g_world.view,
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eDontCare,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        cmd.beginRendering({.renderArea = {{0, 0}, g_world.extent},
                            .layerCount = 1,
                            .colorAttachmentCount = 1,
                            .pColorAttachments = &color},
                           g_device->dispatch);
        g_world_target = world;
        g_world_source = world;
        g_world_direct = world == header.ui.picture;
        return g_world.extent;
    }
    g_world_gain = hdr && world == header.ui.picture && GainImage(world);
    if (g_world_gain) {
        // The last frame's present read it.
        ImageBarrier(*g_device, cmd, g_gains[world].image, vk::ImageLayout::eUndefined,
                     vk::ImageLayout::eColorAttachmentOptimal,
                     vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eNone,
                     vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                     vk::AccessFlagBits2::eColorAttachmentWrite);
    }
    BeginTarget(cmd, world, g_world_gain ? g_gains[world].view : vk::ImageView{});
    return g_images[world].extent;
}

void EndWorld(vk::CommandBuffer cmd) {
    if (g_world_target != Scene::MaxUiTargets) {
        StretchWorld(cmd, g_world_target);
        g_world_target = Scene::MaxUiTargets;
        return;
    }
    const u32 world = g_open_target;
    EndTarget(cmd);
    if (g_world_gain) {
        ImageBarrier(*g_device, cmd, g_gains[world].image, vk::ImageLayout::eColorAttachmentOptimal,
                     vk::ImageLayout::eShaderReadOnlyOptimal,
                     vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                     vk::AccessFlagBits2::eColorAttachmentWrite,
                     vk::PipelineStageFlagBits2::eFragmentShader,
                     vk::AccessFlagBits2::eShaderSampledRead);
    }
}

bool WorldGain() {
    return g_world_gain;
}

vk::Extent2D TargetExtent(u32 target) {
    return target < g_images.size() && g_images[target].image ? g_images[target].extent
                                                              : vk::Extent2D{};
}

vk::Extent2D WorldExtent(const Scene::Header& header) {
    const u32 world = header.ui.world;
    if (!HasImage(header, world)) {
        return {};
    }
    return g_images[world].extent != g_sizes[world] && WorldImages(world) ? g_sizes[world]
                                                                          : g_images[world].extent;
}

vk::Image TargetImage(u32 target) {
    return target < g_images.size() ? g_images[target].image : vk::Image{};
}

void CopyTarget(vk::CommandBuffer cmd, u32 target, vk::Buffer buffer) {
    TargetBarrier(cmd, target, vk::ImageLayout::eShaderReadOnlyOptimal,
                  vk::ImageLayout::eTransferSrcOptimal,
                  vk::PipelineStageFlagBits2::eColorAttachmentOutput |
                      vk::PipelineStageFlagBits2::eFragmentShader,
                  vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eCopy,
                  vk::AccessFlagBits2::eTransferRead);
    const vk::BufferImageCopy region{
        .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .imageExtent = {g_images[target].extent.width, g_images[target].extent.height, 1},
    };
    cmd.copyImageToBuffer(g_images[target].image, vk::ImageLayout::eTransferSrcOptimal, buffer,
                          region, g_device->dispatch);
    const vk::BufferMemoryBarrier2 host_barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eHost,
        .dstAccessMask = vk::AccessFlagBits2::eHostRead,
        .buffer = buffer,
        .size = vk::WholeSize,
    };
    cmd.pipelineBarrier2(
        vk::DependencyInfo{
            .bufferMemoryBarrierCount = 1,
            .pBufferMemoryBarriers = &host_barrier,
        },
        g_device->dispatch);
    TargetBarrier(cmd, target, vk::ImageLayout::eTransferSrcOptimal,
                  vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eCopy,
                  vk::AccessFlagBits2::eTransferRead, vk::PipelineStageFlagBits2::eFragmentShader,
                  vk::AccessFlagBits2::eShaderSampledRead);
}

u32 HudRun(const Scene::Header& header, const u8* packet) {
    const u32 count = std::min(header.ui.runs, header.room.ui_runs);
    const u64 runs = Scene::UiRunsOffset(header.room);
    for (u32 i = 0; i < count; i++) {
        Scene::UiRun run;
        std::memcpy(&run, packet + runs + u64{i} * sizeof(run), sizeof(run));
        if (run.hud != 0 && run.target == header.ui.picture) {
            return i;
        }
    }
    return count;
}

void Record(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet, u64 address,
            vk::Buffer buffer, u64 offset, u32 first, u32 end, const Image* hudless) {
    const auto& dl = g_device->dispatch;
    const u32 count = std::min({header.ui.runs, header.room.ui_runs, end});
    if (first >= count) {
        return;
    }
    static std::vector<Scene::UiRun> runs;
    runs.resize(count);
    std::memcpy(runs.data(), packet + Scene::UiRunsOffset(header.room),
                count * sizeof(Scene::UiRun));
    const u64 draws = address + Scene::UiDrawsOffset(header.room);
    const vk::Extent2D screen =
        HasImage(header, header.ui.picture) ? g_images[header.ui.picture].extent : vk::Extent2D{};
    if (g_fit_ui && screen.height != 0) {
        MarkerFit::SetFitScale(TextScale(screen, screen));
    }
    const std::array sets{Textures::Set(), g_sampler_set};
    // Draws run into the rendering that is open.
    const auto draw = [&](const Scene::UiRun& run, const Pipeline& pipeline, bool over_world) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
        if (g_device->dynamic_blend) {
            const vk::PipelineColorBlendAttachmentState blend =
                over_world ? WorldBlendState(run.blend) : BlendState(run.blend);
            cmd.setColorBlendEnableEXT(0, blend.blendEnable, dl);
            cmd.setColorBlendEquationEXT(0,
                                         vk::ColorBlendEquationEXT{
                                             .srcColorBlendFactor = blend.srcColorBlendFactor,
                                             .dstColorBlendFactor = blend.dstColorBlendFactor,
                                             .colorBlendOp = blend.colorBlendOp,
                                             .srcAlphaBlendFactor = blend.srcAlphaBlendFactor,
                                             .dstAlphaBlendFactor = blend.dstAlphaBlendFactor,
                                             .alphaBlendOp = blend.alphaBlendOp,
                                         },
                                         dl);
        }
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0, sets, {}, dl);
        const bool strip = run.topology == Scene::UiPrimitiveStrip;
        // The strokes' program draws 12 vertices for each triangle, and it and the text's draw a
        // strip as a list: Scene::UiListCommandsOffset's commands.
        const bool listed = run.vertex == StrokeVertex || (strip && FitsText(run.vertex));
        cmd.setPrimitiveTopology(strip && !listed ? vk::PrimitiveTopology::eTriangleStrip
                                                  : vk::PrimitiveTopology::eTriangleList,
                                 dl);
        const vk::Extent2D target = g_images[run.target].extent;
        const auto [text_scale, fit_scale] = RunScales(screen, target);
        // The game's size of the target, and how many times larger its image is.
        const std::array size{static_cast<float>(g_sizes[run.target].width),
                              static_cast<float>(g_sizes[run.target].height)};
        const std::array drawn{static_cast<float>(target.width) / size[0],
                               static_cast<float>(target.height) / size[1]};
        const Push push{
            .draws = draws,
            .text_scale = text_scale,
            .fit_scale = fit_scale,
            .target_size = size,
            .viewport = {run.viewport[0], run.viewport[1], run.viewport[2], run.viewport[3]},
            .pixel_scale = {1.0f / drawn[0], 1.0f / drawn[1]},
            .strip = listed && strip ? 1u : 0u,
            .stretched_world =
                g_world_source < Scene::MaxUiTargets ? Scene::UiTargetHandles + g_world_source : 0u,
            .world_picture = Scene::UiWorldHandle,
        };
        cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                          &push, dl);
        vk::Viewport viewport{
            .x = run.viewport[0] * drawn[0],
            .y = run.viewport[1] * drawn[1],
            .width = run.viewport[2] * drawn[0],
            .height = run.viewport[3] * drawn[1],
            .minDepth = 0.0f,
            .maxDepth = 1.0f,
        };
        // The strokes' program does not fit them, so their viewport narrows around the target's
        // middle instead.
        if (run.vertex == StrokeVertex) {
            const float middle_x = 0.5f * static_cast<float>(target.width);
            const float middle_y = 0.5f * static_cast<float>(target.height);
            viewport.x = middle_x + (viewport.x - middle_x) * fit_scale[0];
            viewport.width *= fit_scale[0];
            viewport.y = middle_y + (viewport.y - middle_y) * fit_scale[1];
            viewport.height *= fit_scale[1];
        }
        cmd.setViewport(0, viewport, dl);
        cmd.setScissor(0, vk::Rect2D{{0, 0}, g_images[run.target].extent}, dl);
        // At 16:9 a movie's frame covers the whole picture, so beside the fitted frame the picture
        // would keep what the game drew before it, such as the game's last frame.
        if ((fit_scale[0] < 1.0f || fit_scale[1] < 1.0f) && HasMovie(packet, header.room, run)) {
            ClearSides(cmd, target, fit_scale);
        }
        const u64 commands = listed ? Scene::UiListCommandsOffset(header.room)
                                    : Scene::UiCommandsOffset(header.room);
        cmd.drawIndirect(buffer, offset + commands + u64{run.first} * sizeof(Scene::VertexCommand),
                         run.count, sizeof(Scene::VertexCommand), dl);
    };
    const auto pipeline_for = [](const Scene::UiRun& run, bool over_world) -> const Pipeline& {
        return g_device->dynamic_blend ? g_pairs[run.vertex * PixelPrograms + run.pixel]
                                       : PipelineFor(run, over_world);
    };
    // The picture's runs that are not the HUD's, which draw into hudless too, before another target
    // or the picture's copy changes what they read.
    static std::vector<u32> replays;
    replays.resize(count);
    u32 pending = 0;
    const auto replay = [&] {
        if (pending == 0) {
            return;
        }
        if (g_open_target != Scene::MaxUiTargets) {
            EndTarget(cmd);
        }
        BeginImage(cmd, *hudless);
        for (u32 r = 0; r < pending; r++) {
            const Scene::UiRun& run = runs[replays[r]];
            draw(run, pipeline_for(run, g_world_gain), g_world_gain);
        }
        EndImage(cmd, *hudless);
        pending = 0;
    };
    for (u32 i = first; i < count; i++) {
        const Scene::UiRun& run = runs[i];
        if (!HasImage(header, run.target) ||
            (header.ui.hidden != 0 && run.kept == 0 && run.target == header.ui.picture)) {
            continue;
        }
        if (run.vertex >= VertexPrograms || run.pixel >= PixelPrograms ||
            !Pairs(run.vertex, run.pixel)) {
            continue;
        }
        const bool over_world = (g_world_gain || g_world_direct) && run.target == header.ui.picture;
        const Pipeline& pipeline = pipeline_for(run, over_world);
        if (!pipeline.pipeline) {
            continue;
        }
        if (i + 1 == header.ui.copy || run.target != header.ui.picture) {
            replay();
        }
        if (i + 1 == header.ui.copy) {
            if (g_open_target != Scene::MaxUiTargets) {
                EndTarget(cmd);
            }
            if (!CopyPicture(cmd, run.target)) {
                continue;
            }
        }
        if (g_open_target != run.target) {
            if (g_open_target != Scene::MaxUiTargets) {
                EndTarget(cmd);
            }
            BeginTarget(cmd, run.target);
        }
        draw(run, pipeline, over_world);
        if (hudless != nullptr && run.hud == 0 && run.target == header.ui.picture) {
            replays[pending++] = i;
        }
    }
    replay();
    if (g_open_target != Scene::MaxUiTargets) {
        EndTarget(cmd);
    }
}

void RecordPresent(vk::CommandBuffer cmd, const Scene::Header& header, vk::Extent2D extent,
                   bool generated) {
    const auto& dl = g_device->dispatch;
    if (!HasImage(header, header.ui.picture) || extent.width == 0 || extent.height == 0) {
        return;
    }
    const u32 picture =
        generated ? Scene::GeneratedHandle : Scene::UiTargetHandles + header.ui.picture;
    // The back buffer keeps its shape, centred in the window.
    const vk::Extent2D source = g_images[header.ui.picture].extent;
    const float scale =
        std::min(static_cast<float>(extent.width) / static_cast<float>(source.width),
                 static_cast<float>(extent.height) / static_cast<float>(source.height));
    const vk::Extent2D fitted{
        std::clamp(static_cast<u32>(std::lround(scale * static_cast<float>(source.width))), 1u,
                   extent.width),
        std::clamp(static_cast<u32>(std::lround(scale * static_cast<float>(source.height))), 1u,
                   extent.height),
    };
    const vk::Rect2D area{{static_cast<s32>((extent.width - fitted.width) / 2),
                           static_cast<s32>((extent.height - fitted.height) / 2)},
                          fitted};
    const vk::Viewport viewport{
        .x = static_cast<float>(area.offset.x),
        .y = static_cast<float>(area.offset.y),
        .width = static_cast<float>(fitted.width),
        .height = static_cast<float>(fitted.height),
        .maxDepth = 1.0f,
    };
    const std::array sets{Textures::Set(), g_sampler_set};
    if (g_world_direct && !generated && g_present_world.pipeline) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_present_world.pipeline, dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_present_world.layout, 0, sets,
                               {}, dl);
        const WorldPresentPush push{
            .picture = picture,
            .stretched = Scene::UiStretchedHandle,
            .world = Scene::UiWorldHandle,
        };
        cmd.pushConstants(g_present_world.layout, vk::ShaderStageFlagBits::eAllGraphics, 0,
                          sizeof(push), &push, dl);
        cmd.setViewport(0, viewport, dl);
        cmd.setScissor(0, area, dl);
        cmd.draw(3, 1, 0, 0, dl);
        return;
    }
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_present.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_present.layout, 0, sets, {}, dl);
    if (g_hdr_white > 0.0f) {
        // Without the world in the back buffer the set takes the back buffer, which goes unread.
        const vk::DescriptorImageInfo world{
            .imageView =
                g_world_gain ? g_gains[header.ui.picture].view : g_images[header.ui.picture].view,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        const vk::WriteDescriptorSet write{
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eSampledImage,
            .pImageInfo = &world,
        };
        cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eGraphics, g_present.layout, 2, write, dl);
        const HdrPresentPush push{
            .picture = picture,
            .has_world = g_world_gain ? 1u : 0u,
            .white = g_hdr_white,
        };
        cmd.pushConstants(g_present.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(push),
                          &push, dl);
    } else {
        cmd.pushConstants(g_present.layout, vk::ShaderStageFlagBits::eAllGraphics, 0,
                          sizeof(picture), &picture, dl);
    }
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, area, dl);
    cmd.draw(3, 1, 0, 0, dl);
}

} // namespace Gr2Port::Ui

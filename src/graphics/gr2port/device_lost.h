// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <filesystem>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "graphics/gr2port/device.h"

namespace Gr2Port {
class Memory;
}

namespace Gr2Port::Scene {
struct Header;
}

// The log of a lost device: the call that reported it, the frames in flight, the memory, the
// driver's checkpoints and fault, the buffer each fault address lies in, and every device address
// of the frames in flight checked against the buffers. With the trace on, the GPU also writes
// each pass it begins into memory the CPU reads, on every GPU.
namespace Gr2Port::DeviceLost {

enum class Pass : u32 {
    FrameStart,
    Deformers,
    Kernels,
    Simulation,
    PointLights,
    MeshSampling,
    SelfTranslucent,
    Shadows,
    FogVolumes,
    Surfaces,
    Lines,
    CharacterDepth,
    Occlusion,
    Velocity,
    Light,
    Characters,
    Sky,
    Contours,
    EffectsBehind,
    Glass,
    Water,
    EffectsInFront,
    FogApply,
    Particles,
    EffectsTopMost,
    Meter,
    Bloom,
    Antialias,
    Composite,
    Ui,
    FrameGeneration,
    Present,
    Count,
};

/// Before the renderer starts: turns the trace on for this run. The log names reason.
void Arm(std::string_view reason);

const char* Name(Pass pass);

/// The number of the frame recorded last.
u64 Frame();

/// Render thread: the pass marked last.
Pass Current();

/// Any thread, with the trace on: the last frame that began each pass, by its low half. False
/// without the trace.
bool Crumbs(std::array<u32, static_cast<u32>(Pass::Count)>& crumbs);

/// Whether the log at path, the last run's, reports a lost device.
bool LastRunLost(const std::filesystem::path& path);

/// Render thread, for each device: keeps memory for the report and, with the trace on, makes the
/// buffer the GPU writes its passes into. frames_in_flight frames keep their packets until they
/// are done.
void Start(const Device& device, Memory& memory, u32 frames_in_flight);

/// Any thread: a buffer the GPU reads by address exists from here on, or is freed. mapped is the
/// CPU's view of a host-visible one, and handle its VkBuffer.
void AddBuffer(u64 address, u64 size, const std::source_location& where, const u8* mapped = nullptr,
               u64 handle = 0);
void RemoveBuffer(u64 address);

/// Any thread, for a report: where address lies among the buffers, live and freed.
std::string DescribeAddress(u64 address);

/// Any thread, for a report: a copy of the bytes at address, up to the end of its buffer, when a
/// live buffer the CPU sees holds it; else none.
std::vector<u8> Read(u64 address, u64 bytes);

/// Any thread, for a report: the address and size of the live buffer of a VkBuffer handle, or
/// zeros.
std::pair<u64, u64> FindHandle(u64 handle);

/// Outside a rendering: records that the GPU reached the start of pass.
void Mark(const Device& device, vk::CommandBuffer cmd, Pass pass);

/// As Mark, inside a rendering whose attachments load: with the trace on, the rendering ends
/// before the mark and begins again after it.
void Mark(const Device& device, vk::CommandBuffer cmd, Pass pass,
          const vk::RenderingInfo& rendering);

/// Render thread, after the frame's first mark: the frame draws packet, which starts with header.
void Note(const Scene::Header& header, const u8* packet);

/// Render thread, before the memory of packet goes: the reports read it no more.
void Forget(const u8* packet);

/// Render thread: the frame went to the GPU.
void Submitted();

/// Any thread, while the render thread waits for the GPU: logs the frames in flight as a lost
/// device's report does, their records' addresses checked, and the records the game's own
/// programs draw from as words.
void ReportStall();

/// Given the result of call: when it says the device is lost, logs the report, once per device.
void Check(const Device& device, vk::Result result, std::string_view call);

/// Any thread: a check found the device lost since the last DeviceGone.
bool Lost();

/// Render thread, after the device is lost and before Start runs again on a new one: forgets the
/// lost device's buffers and the frames' packets, which vanish with it. A later loss is reported
/// again.
void DeviceGone();

} // namespace Gr2Port::DeviceLost

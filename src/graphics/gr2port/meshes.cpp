// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <fmt/format.h>

#include "common/logging/log.h"
#include "graphics/gr2port/capture_math.h"
#include "graphics/gr2port/hooks.h"
#ifdef GR2_HORIZON_NATIVE
#include "graphics/gr2port/switch2/aot-observer.h"
#endif
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/meshes.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/textures.h"

namespace Gr2Port::Meshes {

namespace {

// The .gfx builder FUN_01447990 returns the model; the model unload FUN_01451980 takes a pointer
// to the model in rsi.
constexpr Hooks::Entry Builder{0x1447990, 6, Hooks::FramePrologue};
constexpr Hooks::Entry Unload{0x1451980, 6, Hooks::FramePrologue};

// Model: shape entries of 0x50 bytes at *(model + 0xb0) + *(model + 0xbc), count at +0xb8, the
// shape pointer first in each.
constexpr u64 ModelBlock = 0xb0;
constexpr u64 ModelShapeCount = 0xb8;
constexpr u64 ModelShapeOffset = 0xbc;
constexpr u64 ShapeEntrySize = 0x50;
// Shape: SObj kind at +0xa, vertex buffer object at +0x60, index buffer object at +0x188, skin
// object at +0x1a8.
constexpr u64 ShapeKind = 0xa;
constexpr u16 KindShape = 6;
constexpr u64 ShapeVertexBuffer = 0x60;
constexpr u64 ShapeHandle = 0x184;
constexpr u64 ShapeIndexBuffer = 0x188;
constexpr u64 ShapeSkin = 0x1a8;
constexpr u64 ShapeSoftBody = 0x1b0;
// SoftBody object: particle count +0x30, the buffer objects of the particle records +0x88, the
// constraints +0xa0 and the vertex to particle map +0xb8, each a MemBlock* then a V#.
constexpr u64 SoftBodyParticleCount = 0x30;
constexpr u64 SoftBodyParticles = 0x88;
constexpr u64 SoftBodyConstraints = 0xa0;
constexpr u64 SoftBodyMap = 0xb8;
constexpr u32 ParticleBytes = 8;
// Skin object: the vertex buffer object of the skin stream at +0x68.
constexpr u64 SkinVertexBuffer = 0x68;
constexpr u32 SkinStride = 16;
// Vertex buffer object: MemBlock* at +0, stride +0x18, element count +0x1c, vertex count +0x20,
// element of each semantic at +0x24, elements {format, stride, offset, semantic} at +0x34.
constexpr u64 VertexStride = 0x18;
constexpr u64 VertexElements = 0x1c;
constexpr u64 VertexSemanticElement = 0x24;
constexpr u64 VertexElementInfo = 0x34;
constexpr u32 SemanticPosition = 0;
constexpr u32 SemanticNormal = 2;
constexpr u32 SemanticVertexColor = 3;
constexpr u32 SemanticTangent = 14;
// Index buffer object: MemBlock* at +0, index size flag at +0x18 (0 = 16-bit).
constexpr u64 IndexSizeFlag = 0x18;
// MemBlock: data address at +0, size at +8.
constexpr u64 BlockSize = 8;

// Vertex formats the shaders decode: RGB32 FLOAT, RGBA32 FLOAT, RGBA16 FLOAT.
constexpr bool PositionFormat(u32 format) {
    return format == 3 || format == 4 || format == 7;
}

// Texture coordinate formats the shaders decode: RG32 FLOAT, RG16 FLOAT, RG16 SINT.
constexpr bool TexcoordFormat(u32 format) {
    return format == 2 || format == 6 || format == 12;
}

// The normal is 10_11_11 FLOAT, the tangent RGBA16 FLOAT.
constexpr bool NormalFormat(u32 format) {
    return format == 20;
}

constexpr bool TangentFormat(u32 format) {
    return format == 7;
}

// Vertex colour formats the shaders decode: RGBA8 UNORM, RGBA16 UNORM, RGBA16 FLOAT.
constexpr bool VertexColorFormat(u32 format) {
    return format == 16 || format == 10 || format == 7;
}

constexpr u64 UploadBudget = 64_MB;
constexpr u32 LoggedUploads = 8;
constexpr u32 LoggedSkins = 4;
constexpr u32 LoggedVertexStreams = 12;
constexpr u32 LoggedCloth = 4;
// The shared index buffer starts with room for 64M indices, or 48M when the GPU's budget is small,
// and doubles when full.
constexpr u64 IndexCapacity = 64ull << 20;
constexpr u64 SmallIndexCapacity = 48ull << 20;
constexpr u64 SmallBudget = 3_GB;
// While the textures are squeezed, a static mesh no draw has asked for in EvictSeconds gives its
// memory back; the collector looks every ScanFrames frames and evicts at most EvictsPerScan.
#ifdef GR2_HORIZON_NATIVE
constexpr u32 EvictSeconds = 45;
constexpr u64 ScanFrames = 32;
constexpr u32 EvictsPerScan = 512;
#else
constexpr u32 EvictSeconds = 60;
constexpr u64 ScanFrames = 64;
constexpr u32 EvictsPerScan = 256;
#endif
// Mesh::eviction.
constexpr u8 Kept = 0;
constexpr u8 Evicting = 1;
constexpr u8 Evicted = 2;
constexpr u8 Rescued = 3;

using Capture::Load;

std::array<Mesh, Capacity> g_meshes;

// Guards the handle lists and the reads of game memory that unloads free.
std::mutex g_mutex;
std::vector<u32> g_free;
u32 g_unused = 0;
std::deque<u32> g_pending;
std::vector<u32> g_unloaded;

// Render thread only.
struct Resident {
    Buffer vertices;
    u32 first_index = 0;
    u32 indices = 0;
    bool skinned = false;
    bool cloth = false;
    // Mesh::chunk_tree and Mesh::shadow_chunks, which live as long as the mesh's buffers.
    std::unique_ptr<ChunkBox[]> chunk_tree;
    std::unique_ptr<ShadowChunk[]> shadow_chunks;
};
struct Retiring {
    u32 handle;
    // The last frame that can draw the mesh.
    u64 frame;
};
struct Staging {
    Buffer buffer;
    u64 frame;
};
struct Eviction {
    u32 handle;
    // The last frame that can draw the mesh, and the memory it held then.
    u64 frame;
    VmaAllocation allocation;
};
const Device* g_device = nullptr;
Memory* g_memory = nullptr;
Buffer g_index_buffer;
std::map<u32, u32> g_free_indices;
std::array<Resident, Capacity> g_resident;
std::vector<Retiring> g_retiring;
std::vector<Staging> g_staging;
Stats g_stats{};
std::vector<Eviction> g_evictions;
// Seconds since the start, which draws stamp into the meshes they ask for.
std::atomic<u32> g_seconds{0};
const auto g_start = std::chrono::steady_clock::now();

bool AllocateIndices(u32 count, u32& first) {
    if (count == 0) {
        first = 0;
        return true;
    }
    for (auto it = g_free_indices.begin(); it != g_free_indices.end(); ++it) {
        if (it->second < count) {
            continue;
        }
        first = it->first;
        const u32 left = it->second - count;
        g_free_indices.erase(it);
        if (left != 0) {
            g_free_indices.emplace(first + count, left);
        }
        g_stats.indices_held += count;
        return true;
    }
    return false;
}

void FreeIndices(u32 first, u32 count) {
    if (count == 0) {
        return;
    }
    g_stats.indices_held -= count;
    auto [it, inserted] = g_free_indices.emplace(first, count);
    const auto next = std::next(it);
    if (next != g_free_indices.end() && it->first + it->second == next->first) {
        it->second += next->second;
        g_free_indices.erase(next);
    }
    if (it != g_free_indices.begin()) {
        const auto previous = std::prev(it);
        if (previous->first + previous->second == it->first) {
            previous->second += it->second;
            g_free_indices.erase(it);
        }
    }
}

Buffer CreateIndexBuffer(u64 capacity) {
    return g_memory->CreateBuffer(2 * capacity,
                                  vk::BufferUsageFlagBits::eIndexBuffer |
                                      vk::BufferUsageFlagBits::eTransferSrc |
                                      vk::BufferUsageFlagBits::eTransferDst,
                                  Placement::Device);
}

// Doubles the shared index buffer, or more for a mesh larger than it, copying its indices over in
// cmd; the old buffer goes once this frame has run. False while device memory has no room for it.
bool GrowIndices(vk::CommandBuffer cmd, u64 frame, u32 count) {
    const u64 old_capacity = g_stats.index_capacity;
#ifdef GR2_HORIZON_NATIVE
    const u64 capacity = std::max<u64>(old_capacity + (u64{16} << 20), old_capacity + count);
#else
    const u64 capacity = std::max(2 * old_capacity, old_capacity + count);
#endif
    if (capacity > std::numeric_limits<u32>::max() || !g_memory->Reserve(2 * capacity)) {
        return false;
    }
    Buffer grown = CreateIndexBuffer(capacity);
    if (!grown.buffer) {
        return false;
    }
    const auto& dl = g_device->dispatch;
    // Copies into the old buffer, of this frame and the frames before, land first.
    const vk::MemoryBarrier2 written{
        .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
        .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &written}, dl);
    const vk::BufferCopy copy{.size = 2 * old_capacity};
    cmd.copyBuffer(g_index_buffer.buffer, grown.buffer, copy, dl);
    // The copy lands before later uploads write into the new buffer and before draws read it.
    const vk::MemoryBarrier2 copied{
        .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask =
            vk::PipelineStageFlagBits2::eCopy | vk::PipelineStageFlagBits2::eIndexInput |
            vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eIndexRead |
                         vk::AccessFlagBits2::eShaderStorageRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &copied}, dl);
    g_staging.push_back({.buffer = g_index_buffer, .frame = frame});
    g_index_buffer = grown;
    // The new end joins the free ranges as a freed range does.
    g_stats.indices_held += capacity - old_capacity;
    FreeIndices(static_cast<u32>(old_capacity), static_cast<u32>(capacity - old_capacity));
    g_stats.index_capacity = capacity;
    LOG_INFO(Render_Vulkan, "GR2port: the shared index buffer grew to {} million indices",
             capacity >> 20);
    return true;
}

template <typename F>
void ForEachShape(VAddr model, F&& f) {
    const VAddr block = Load<VAddr>(model + ModelBlock);
    const u32 count = Load<u32>(model + ModelShapeCount);
    const s32 offset = Load<s32>(model + ModelShapeOffset);
    if (block == 0) {
        return;
    }
    for (u32 i = 0; i < count; i++) {
        const VAddr shape = Load<VAddr>(block + offset + i * ShapeEntrySize);
        if (shape != 0 && Load<u16>(shape + ShapeKind) == KindShape) {
            f(shape);
        }
    }
}

u32 g_missed_unloads = 0;
u32 g_lost_handles = 0;

void PS4_SYSV_ABI OnBuilt(u32, const Hooks::Arguments*, u64 model) {
    if (model == 0) {
        return;
    }
    std::scoped_lock lock{g_mutex};
    ForEachShape(model, [](VAddr shape) {
        // The handle field starts as heap contents, which can be the handle of an earlier
        // shape at this address.
        const u32 earlier = Load<u32>(shape + ShapeHandle);
        if (earlier < Capacity &&
            g_meshes[earlier].shape.load(std::memory_order_relaxed) == shape) {
            g_meshes[earlier].ready.store(false, std::memory_order_relaxed);
            g_meshes[earlier].shape.store(0, std::memory_order_release);
            g_unloaded.push_back(earlier);
            g_missed_unloads++;
        }
        u32 handle = Capacity;
        if (!g_free.empty()) {
            handle = g_free.back();
            g_free.pop_back();
        } else if (g_unused < Capacity) {
            handle = g_unused++;
        }
        std::memcpy(reinterpret_cast<void*>(shape + ShapeHandle), &handle, sizeof(handle));
        if (handle == Capacity) {
            return;
        }
        g_meshes[handle].ready.store(false, std::memory_order_relaxed);
        g_meshes[handle].eviction.store(Kept, std::memory_order_relaxed);
        g_meshes[handle].used.store(g_seconds.load(std::memory_order_relaxed),
                                    std::memory_order_relaxed);
        g_meshes[handle].shape.store(shape, std::memory_order_release);
        g_pending.push_back(handle);
    });
}

void PS4_SYSV_ABI OnUnload(u32, const Hooks::Registers* registers, u64) {
    const VAddr model = Load<VAddr>(registers->rsi);
    if (model == 0) {
        return;
    }
    std::scoped_lock lock{g_mutex};
    ForEachShape(model, [](VAddr shape) {
        const u32 handle = Load<u32>(shape + ShapeHandle);
        if (handle >= Capacity || g_meshes[handle].shape.load(std::memory_order_relaxed) != shape) {
            g_lost_handles += handle != Capacity;
            return;
        }
        g_meshes[handle].ready.store(false, std::memory_order_relaxed);
        g_meshes[handle].shape.store(0, std::memory_order_release);
        g_unloaded.push_back(handle);
    });
}

struct Source {
    VAddr vertices;
    u32 vertex_bytes;
    VAddr indices;
    u32 index_bytes;
    u32 stride;
    u32 position;
    u32 texcoord;
    u32 texcoord1;
    u32 normal;
    u32 tangent;
    u32 vertex_color;
    VAddr skin = 0;
    u32 skin_bytes = 0;
    VAddr particles = 0;
    u32 particle_bytes = 0;
    VAddr constraints = 0;
    u32 constraint_bytes = 0;
    VAddr particle_map = 0;
    u32 map_bytes = 0;
    u32 particle_count = 0;
};

// The shape's cloth data, when it has some.
void ReadSoftBody(VAddr shape, Source& source) {
    const VAddr soft_body = Load<VAddr>(shape + ShapeSoftBody);
    if (soft_body == 0) {
        return;
    }
    const auto block = [soft_body](u64 object, VAddr& data, u32& bytes) {
        const VAddr memory = Load<VAddr>(soft_body + object);
        data = memory != 0 ? Load<VAddr>(memory) : 0;
        bytes = memory != 0 ? Load<u32>(memory + BlockSize) : 0;
    };
    block(SoftBodyParticles, source.particles, source.particle_bytes);
    block(SoftBodyConstraints, source.constraints, source.constraint_bytes);
    block(SoftBodyMap, source.particle_map, source.map_bytes);
    source.particle_count = Load<u32>(soft_body + SoftBodyParticleCount);
}

// Whether the shaders can run the cloth data without reading past it: every anchor names a
// vertex, every constraint range lies in the constraints, and every constraint and map entry names
// a particle. The game's copy is read once, at upload.
bool ValidSoftBody(const Source& source, u32 vertex_count) {
    const u32 count = source.particle_count;
    const u32 constraint_count = source.constraint_bytes / 4;
    if (source.particles == 0 || source.constraints == 0 || source.particle_map == 0 ||
        count == 0 || u64{count} * ParticleBytes > source.particle_bytes ||
        u64{vertex_count} * 2 > source.map_bytes) {
        return false;
    }
    const auto* particles = reinterpret_cast<const u32*>(source.particles);
    for (u32 i = 0; i < count; i++) {
        const u32 anchor = particles[2 * i] & 0xffff;
        const u32 first = particles[2 * i] >> 16;
        const u32 links = particles[2 * i + 1] & 0xffff;
        if (anchor >= vertex_count || first + links > constraint_count) {
            return false;
        }
    }
    const auto* constraints = reinterpret_cast<const u32*>(source.constraints);
    for (u32 i = 0; i < constraint_count; i++) {
        if ((constraints[i] & 0xffff) >= count) {
            return false;
        }
    }
    const auto* map = reinterpret_cast<const u16*>(source.particle_map);
    return std::all_of(map, map + vertex_count, [count](u16 p) { return p < count; });
}

std::string DescribeElements(VAddr vb) {
    std::string elements;
    const u32 count = std::min<u32>(Load<u16>(vb + VertexElements), 16);
    for (u32 i = 0; i < count; i++) {
        const VAddr info = vb + VertexElementInfo + 4 * i;
        elements += fmt::format(" (format {} offset {} semantic {})", Load<u8>(info),
                                Load<u8>(info + 2), Load<u8>(info + 3));
    }
    return elements;
}

// Logs the elements of the first skin streams.
void LogSkin(VAddr shape, VAddr vb) {
    static u32 logged = 0;
    if (logged == LoggedSkins) {
        return;
    }
    logged++;
    LOG_INFO(Render_Vulkan, "GR2port: skin of mesh {:#x}: stride {},{}", shape,
             Load<u16>(vb + VertexStride), DescribeElements(vb));
}

// Logs the elements of the first vertex streams.
void LogVertices(VAddr shape, VAddr vb) {
    static u32 logged = 0;
    if (logged == LoggedVertexStreams) {
        return;
    }
    logged++;
    LOG_INFO(Render_Vulkan, "GR2port: vertices of mesh {:#x}: stride {},{}", shape,
             Load<u16>(vb + VertexStride), DescribeElements(vb));
}

// The element of a semantic, encoded as a position, when its format is one the shaders decode;
// else 0.
template <typename Accepted>
u32 ReadElement(VAddr vb, u32 semantic, Accepted accepted) {
    const u32 element = Load<u8>(vb + VertexSemanticElement + semantic);
    if (element >= Load<u16>(vb + VertexElements)) {
        return 0;
    }
    const u32 format = Load<u8>(vb + VertexElementInfo + 4 * element);
    const u32 offset = Load<u8>(vb + VertexElementInfo + 4 * element + 2);
    return accepted(format) && offset % 4 == 0 ? offset | format << 8 : 0;
}

// The texture coordinates: the two-component element of the lowest semantic after the position.
// Semantics follow each shader's inputs, so texture coordinates have no fixed one. skip passes
// over that many such elements.
u32 ReadTexcoord(VAddr vb, u32 skip = 0) {
    const u32 elements = std::min<u32>(Load<u16>(vb + VertexElements), 16);
    u32 texcoord = 0;
    u32 above = SemanticPosition;
    for (u32 pass = 0; pass <= skip; pass++) {
        texcoord = 0;
        u32 semantic = 16;
        for (u32 i = 0; i < elements; i++) {
            const VAddr info = vb + VertexElementInfo + 4 * i;
            const u32 format = Load<u8>(info);
            const u32 offset = Load<u8>(info + 2);
            const u32 element_semantic = Load<u8>(info + 3);
            if (element_semantic > above && element_semantic < semantic && TexcoordFormat(format) &&
                offset % 4 == 0) {
                texcoord = offset | format << 8;
                semantic = element_semantic;
            }
        }
        above = semantic;
    }
    return texcoord;
}

// The game's vertex format table: RGBA16 FLOAT.
constexpr u32 FormatRgba16Float = 7;

// A half float's value.
float FromHalf(u32 half) {
    const u32 sign = (half & 0x8000) << 16;
    const u32 exponent = half >> 10 & 0x1f;
    const u32 fraction = half & 0x3ff;
    if (exponent == 0) {
        // Zero or a subnormal.
        const float value = static_cast<float>(fraction) * 0x1p-24f;
        return sign != 0 ? -value : value;
    }
    const u32 wide = exponent == 0x1f ? 0xff : exponent + 112;
    return std::bit_cast<float>(sign | wide << 23 | fraction << 13);
}

// Sets mesh's box around the positions LoadPosition of vertex.glsl reads from the shape's vertex
// data, which every index names. A NaN is no bound of a float position and, with a half
// position, leaves the box without that bound.
void SetBox(const Source& source, u32 vertex_count, Mesh& mesh) {
    constexpr float Unbounded = std::numeric_limits<float>::infinity();
    const u32 offset = source.position & 0xff;
    const bool halves = (source.position >> 8) == FormatRgba16Float;
    std::fill_n(mesh.box_low, 3, -Unbounded);
    std::fill_n(mesh.box_high, 3, Unbounded);
    if (vertex_count == 0 || offset + (halves ? 6 : 12) > source.stride) {
        return;
    }
    const u8* vertex = reinterpret_cast<const u8*>(source.vertices) + offset;
    if (halves) {
        // Halves order as their sign and magnitude do.
        std::array<s32, 3> low;
        std::array<s32, 3> high;
        low.fill(std::numeric_limits<s32>::max());
        high.fill(std::numeric_limits<s32>::min());
        for (u32 i = 0; i < vertex_count; i++, vertex += source.stride) {
            std::array<u16, 3> position;
            std::memcpy(position.data(), vertex, sizeof(position));
            for (u32 k = 0; k < 3; k++) {
                const s32 magnitude = position[k] & 0x7fff;
                const s32 key = (position[k] & 0x8000) != 0 ? -magnitude : magnitude;
                low[k] = std::min(low[k], key);
                high[k] = std::max(high[k], key);
            }
        }
        const auto value = [](s32 key) {
            return FromHalf(key < 0 ? 0x8000u | static_cast<u32>(-key) : static_cast<u32>(key));
        };
        for (u32 k = 0; k < 3; k++) {
            mesh.box_low[k] = value(low[k]);
            mesh.box_high[k] = value(high[k]);
        }
        return;
    }
    std::array<float, 3> low;
    std::array<float, 3> high;
    low.fill(Unbounded);
    high.fill(-Unbounded);
    for (u32 i = 0; i < vertex_count; i++, vertex += source.stride) {
        std::array<float, 3> position;
        std::memcpy(position.data(), vertex, sizeof(position));
        for (u32 k = 0; k < 3; k++) {
            low[k] = position[k] < low[k] ? position[k] : low[k];
            high[k] = position[k] > high[k] ? position[k] : high[k];
        }
    }
    std::copy(low.begin(), low.end(), mesh.box_low);
    std::copy(high.begin(), high.end(), mesh.box_high);
}

// Sets the greatest sum of a vertex's four weights over a skinned shape, when no weight is below
// 0, for the box of a caster the shader skins.
void SetWeightSum(const Source& source, Mesh& mesh) {
    mesh.weight_sum = std::numeric_limits<double>::infinity();
    const u32 vertices = source.skin != 0 ? source.skin_bytes / SkinStride : 0;
    if (vertices == 0) {
        return;
    }
    const u8* record = reinterpret_cast<const u8*>(source.skin);
    double greatest = 0.0;
    for (u32 i = 0; i < vertices; i++, record += SkinStride) {
        std::array<u16, 4> weights;
        std::memcpy(weights.data(), record, sizeof(weights));
        // Four halves add up exactly in a double.
        double sum = 0.0;
        for (const u16 weight : weights) {
            const float value = FromHalf(weight);
            // A NaN fails the test too.
            if (!(value >= 0.0f)) {
                return;
            }
            sum += value;
        }
        greatest = std::max(greatest, sum);
    }
    mesh.weight_sum = greatest;
}

// The tree of boxes around the positions that each chunk of a shape's indices names, for
// Mesh::chunk_tree, and the chunks. None for a shape whose mesh has no box, or with one chunk.
std::unique_ptr<ChunkBox[]> BuildChunks(const Source& source, const Mesh& mesh, u32& chunks) {
    chunks = 0;
    const u32 indices = source.index_bytes / 2;
    const auto finite = [](float value) { return std::isfinite(value); };
    if (indices <= ChunkIndices || !std::all_of(mesh.box_low, mesh.box_low + 3, finite) ||
        !std::all_of(mesh.box_high, mesh.box_high + 3, finite)) {
        return nullptr;
    }
    const u32 count = (indices + ChunkIndices - 1) / ChunkIndices;
    const bool halves = (source.position >> 8) == FormatRgba16Float;
    const auto* index = reinterpret_cast<const u16*>(source.indices);
    const u8* positions = reinterpret_cast<const u8*>(source.vertices) + (source.position & 0xff);
    std::vector<ChunkBox> leaves(count);
    for (u32 chunk = 0; chunk < count; chunk++) {
        const u32 end = std::min(indices, (chunk + 1) * ChunkIndices);
        ChunkBox& box = leaves[chunk];
        if (halves) {
            // Halves order as their sign and magnitude do.
            std::array<s32, 3> low;
            std::array<s32, 3> high;
            low.fill(std::numeric_limits<s32>::max());
            high.fill(std::numeric_limits<s32>::min());
            for (u32 i = chunk * ChunkIndices; i < end; i++) {
                std::array<u16, 3> position;
                std::memcpy(position.data(), positions + u64{index[i]} * source.stride,
                            sizeof(position));
                for (u32 k = 0; k < 3; k++) {
                    const s32 magnitude = position[k] & 0x7fff;
                    const s32 key = (position[k] & 0x8000) != 0 ? -magnitude : magnitude;
                    low[k] = std::min(low[k], key);
                    high[k] = std::max(high[k], key);
                }
            }
            const auto value = [](s32 key) {
                return FromHalf(key < 0 ? 0x8000u | static_cast<u32>(-key) : static_cast<u32>(key));
            };
            for (u32 k = 0; k < 3; k++) {
                box.low[k] = value(low[k]);
                box.high[k] = value(high[k]);
            }
            continue;
        }
        std::fill_n(box.low, 3, std::numeric_limits<float>::infinity());
        std::fill_n(box.high, 3, -std::numeric_limits<float>::infinity());
        for (u32 i = chunk * ChunkIndices; i < end; i++) {
            std::array<float, 3> position;
            std::memcpy(position.data(), positions + u64{index[i]} * source.stride,
                        sizeof(position));
            for (u32 k = 0; k < 3; k++) {
                box.low[k] = position[k] < box.low[k] ? position[k] : box.low[k];
                box.high[k] = position[k] > box.high[k] ? position[k] : box.high[k];
            }
        }
    }
    auto tree = std::make_unique<ChunkBox[]>(2 * count - 1);
    const auto build = [&](const auto& self, u32 node, u32 low, u32 high) -> void {
        if (high - low == 1) {
            tree[node] = leaves[low];
            return;
        }
        const u32 middle = (low + high) / 2;
        const u32 second = node + 2 * (middle - low);
        self(self, node + 1, low, middle);
        self(self, second, middle, high);
        for (u32 k = 0; k < 3; k++) {
            tree[node].low[k] = std::min(tree[node + 1].low[k], tree[second].low[k]);
            tree[node].high[k] = std::max(tree[node + 1].high[k], tree[second].high[k]);
        }
    };
    build(build, 0, 0, count);
    chunks = count;
    return tree;
}

// Reads a shape's streams; false when the shaders cannot draw it. A shape without indices, as the
// game's Branch shapes, which it draws as patches of their vertices, gets no indices.
bool ReadShape(VAddr shape, Source& source) {
    const VAddr vb = shape + ShapeVertexBuffer;
    const VAddr vb_block = Load<VAddr>(vb);
    const VAddr ib = shape + ShapeIndexBuffer;
    const VAddr ib_block = Load<VAddr>(ib);
    const bool indexed = ib_block != 0 && Load<VAddr>(ib_block) != 0;
    if (vb_block == 0 || (indexed && Load<u32>(ib + IndexSizeFlag) != 0)) {
        return false;
    }
    const u32 element = Load<u8>(vb + VertexSemanticElement + SemanticPosition);
    if (element >= Load<u16>(vb + VertexElements)) {
        return false;
    }
    const u32 format = Load<u8>(vb + VertexElementInfo + 4 * element);
    const u32 offset = Load<u8>(vb + VertexElementInfo + 4 * element + 2);
    source = {
        .vertices = Load<VAddr>(vb_block),
        .vertex_bytes = Load<u32>(vb_block + BlockSize),
        .indices = indexed ? Load<VAddr>(ib_block) : 0,
        .index_bytes = indexed ? Load<u32>(ib_block + BlockSize) : 0,
        .stride = Load<u16>(vb + VertexStride),
        .position = offset | format << 8,
        .texcoord = ReadTexcoord(vb),
        .texcoord1 = ReadTexcoord(vb, 1),
        .normal = ReadElement(vb, SemanticNormal, NormalFormat),
        .tangent = ReadElement(vb, SemanticTangent, TangentFormat),
        .vertex_color = ReadElement(vb, SemanticVertexColor, VertexColorFormat),
    };
    LogVertices(shape, vb);
    const VAddr skin = Load<VAddr>(shape + ShapeSkin);
    if (skin != 0) {
        const VAddr skin_vb = skin + SkinVertexBuffer;
        const VAddr skin_block = Load<VAddr>(skin_vb);
        LogSkin(shape, skin_vb);
        if (skin_block == 0 || Load<u16>(skin_vb + VertexStride) != SkinStride) {
            return false;
        }
        source.skin = Load<VAddr>(skin_block);
        source.skin_bytes = Load<u32>(skin_block + BlockSize);
        if (source.skin == 0) {
            return false;
        }
    }
    ReadSoftBody(shape, source);
    return source.vertices != 0 && source.vertex_bytes != 0 &&
           (!indexed || source.index_bytes >= 2) && PositionFormat(format) &&
           source.stride % 4 == 0 && offset % 4 == 0;
}

void Retire(u64 frame, u64 completed) {
    std::vector<u32> unloaded;
    {
        std::scoped_lock lock{g_mutex};
        unloaded.swap(g_unloaded);
    }
    // The packet of this frame, or the one the capture was writing at the unload, which the next
    // frame takes at the latest, can still draw the mesh.
    for (const u32 handle : unloaded) {
        g_retiring.push_back({handle, frame + 1});
    }
    std::erase_if(g_retiring, [completed](const Retiring& r) {
        if (completed < r.frame) {
            return false;
        }
        Resident& resident = g_resident[r.handle];
        if (resident.vertices.allocation != nullptr) {
            g_stats.resident_bytes -= resident.vertices.size + 2ull * resident.indices;
            g_memory->Destroy(resident.vertices);
            FreeIndices(resident.first_index, resident.indices);
            g_stats.meshes--;
            g_stats.skinned -= resident.skinned;
            g_stats.cloth -= resident.cloth;
        }
        resident = {};
        std::scoped_lock lock{g_mutex};
        g_free.push_back(r.handle);
        return true;
    });
    // An evicted mesh gives its memory back once no frame can draw it, unless a draw wanted it
    // again meanwhile.
    std::erase_if(g_evictions, [completed](const Eviction& e) {
        if (completed < e.frame) {
            return false;
        }
        Mesh& mesh = g_meshes[e.handle];
        Resident& resident = g_resident[e.handle];
        u8 state = Evicting;
        if (resident.vertices.allocation != e.allocation) {
            return true;
        }
        if (!mesh.eviction.compare_exchange_strong(state, Evicted, std::memory_order_acq_rel)) {
            if (state == Rescued) {
                mesh.eviction.store(Kept, std::memory_order_relaxed);
                mesh.ready.store(true, std::memory_order_release);
            }
            return true;
        }
        g_stats.resident_bytes -= resident.vertices.size + 2ull * resident.indices;
        g_memory->Destroy(resident.vertices);
        FreeIndices(resident.first_index, resident.indices);
        g_stats.meshes--;
        resident = {};
        return true;
    });
    std::erase_if(g_staging, [completed](Staging& s) {
        if (s.frame > completed) {
            return false;
        }
        g_memory->Destroy(s.buffer);
        return true;
    });
}

} // namespace

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const Hooks::Result built =
        Hooks::ObserveReturn(module_base, Builder, c, capacity, &OnBuilt, 0);
    const Hooks::Result unload =
        Hooks::ObserveEntry(module_base, Unload, c, capacity, &OnUnload, 0);
    if (!Hooks::Hooked(built) || !Hooks::Hooked(unload)) {
        LOG_ERROR(Render_Vulkan, "GR2port: the mesh builder or unload is not the expected code");
        return false;
    }
    return true;
}

#ifdef GR2_HORIZON_NATIVE
bool InstallSwitch2(VAddr base, Gr2GuestReadable readable, void* context) {
    const auto builder = Switch2::CheckedEntry(base, Builder, readable, context);
    const auto unload = Switch2::CheckedEntry(base, Unload, readable, context);
    return builder && unload && Switch2::ObserveReturn<&OnBuilt>(builder) &&
           Switch2::ObserveEntry<&OnUnload>(unload);
}
#endif

void CopyVertices(vk::CommandBuffer cmd, const Mesh& mesh, vk::Buffer destination, u64 offset) {
    const Resident& resident = g_resident[&mesh - g_meshes.data()];
    const vk::BufferCopy copy{.dstOffset = offset, .size = mesh.vertex_bytes};
    cmd.copyBuffer(resident.vertices.buffer, destination, copy, g_device->dispatch);
}

const Mesh* Get(VAddr shape) {
    const u32 handle = Load<u32>(shape + ShapeHandle);
    if (handle >= Capacity) {
        return nullptr;
    }
    Mesh& mesh = g_meshes[handle];
    if (mesh.shape.load(std::memory_order_relaxed) != shape) {
        return nullptr;
    }
    const u32 seconds = g_seconds.load(std::memory_order_relaxed);
    if (mesh.used.load(std::memory_order_relaxed) != seconds) {
        mesh.used.store(seconds, std::memory_order_relaxed);
    }
    if (mesh.ready.load(std::memory_order_acquire)) {
        return &mesh;
    }
    // A draw wants an evicted mesh: keep one being evicted, and upload one evicted again.
    u8 state = Evicting;
    if (!mesh.eviction.compare_exchange_strong(state, Rescued, std::memory_order_acq_rel) &&
        state == Evicted &&
        mesh.eviction.compare_exchange_strong(state, Kept, std::memory_order_acq_rel)) {
        std::scoped_lock lock{g_mutex};
        g_pending.push_back(handle);
    }
    return nullptr;
}

void Prefetch(VAddr shape) {
    const u32 handle = Load<u32>(shape + ShapeHandle);
    if (handle < Capacity) {
        const auto* const mesh = reinterpret_cast<const u8*>(&g_meshes[handle]);
        __builtin_prefetch(mesh);
        __builtin_prefetch(mesh + 64);
    }
}

bool Start(const Device& device, Memory& memory) {
    g_device = &device;
    g_memory = &memory;
    memory.Refresh(0);
    // Areas that show their detailed models from further away hold more meshes at once: at four
    // times the margin a flight through either city held 79M indices, at twice 49M.
    const u64 margin = std::max(Settings::Get().graphics.far_environment_detail, 100u);
    const u64 base =
        memory.DeviceBudget().budget <= SmallBudget ? SmallIndexCapacity : IndexCapacity;
    const u64 capacity = base + base * (margin - 100) / 300;
    g_index_buffer = CreateIndexBuffer(capacity);
    if (!g_index_buffer.buffer) {
        return false;
    }
    g_free_indices.emplace(0u, static_cast<u32>(capacity));
    g_stats.index_capacity = capacity;
    return true;
}

void DeviceGone() {
    for (Resident& resident : g_resident) {
        resident = {};
    }
    g_staging.clear();
    g_evictions.clear();
    g_free_indices.clear();
    g_stats = {};
    std::scoped_lock lock{g_mutex};
    for (const Retiring& r : g_retiring) {
        g_free.push_back(r.handle);
    }
    g_retiring.clear();
    // Every shape of the game is copied again from its data.
    g_pending.clear();
    for (u32 handle = 0; handle < g_unused; handle++) {
        Mesh& mesh = g_meshes[handle];
        mesh.ready.store(false, std::memory_order_relaxed);
        mesh.eviction.store(Kept, std::memory_order_relaxed);
        if (mesh.shape.load(std::memory_order_relaxed) != 0) {
            g_pending.push_back(handle);
        }
    }
}

// A static mesh's simpler copy for the far shadow cascade (Mesh::shadow_chunks): each vertex
// takes the place of the first vertex in its cell of a grid of ShadowCell, and the triangles with
// two corners in one cell drop out. None for a mesh it would not shorten by an eighth, or with an
// index past its vertices.
struct ShadowCopy {
    std::vector<u16> indices;
    std::unique_ptr<ShadowChunk[]> chunks;
};

ShadowCopy BuildShadowCopy(const Source& source, u32 vertex_count) {
    constexpr u32 FewestTriangles = 64;
    constexpr u32 TrianglesPerChunk = ChunkIndices / 3;
    ShadowCopy copy;
    const u32 index_count = source.index_bytes / 2;
    const u32 offset = source.position & 0xff;
    const bool halves = (source.position >> 8) == FormatRgba16Float;
    if (source.skin != 0 || source.particles != 0 || index_count < 3 * FewestTriangles ||
        index_count % 3 != 0 || vertex_count == 0 || vertex_count > 0x10000 ||
        offset + (halves ? 6 : 12) > source.stride) {
        return copy;
    }
    // The first vertex of each cell, by an open-addressed table of the cells' coordinates.
    const u32 slots = std::bit_ceil(2 * vertex_count);
    constexpr u64 Empty = ~0ull;
    std::vector<u64> cells(slots, Empty);
    std::vector<u16> firsts(slots);
    std::vector<u16> taken(vertex_count);
    const u8* vertex = reinterpret_cast<const u8*>(source.vertices) + offset;
    for (u32 v = 0; v < vertex_count; v++, vertex += source.stride) {
        std::array<float, 3> position;
        if (halves) {
            std::array<u16, 3> bits;
            std::memcpy(bits.data(), vertex, sizeof(bits));
            for (u32 k = 0; k < 3; k++) {
                position[k] = FromHalf(bits[k]);
            }
        } else {
            std::memcpy(position.data(), vertex, sizeof(position));
        }
        u64 cell = 0;
        bool placed = true;
        for (u32 k = 0; k < 3; k++) {
            const float scaled = std::floor(position[k] / ShadowCell);
            // A vertex past a million cells, or not a number, keeps its place.
            if (!(std::abs(scaled) < float{1 << 20})) {
                placed = false;
                break;
            }
            cell = cell << 21 | (static_cast<u64>(static_cast<s64>(scaled) + (1 << 20)) & 0x1fffff);
        }
        if (!placed) {
            taken[v] = static_cast<u16>(v);
            continue;
        }
        u32 slot = static_cast<u32>((cell * 0x9e3779b97f4a7c15ull) >> 32) & (slots - 1);
        while (cells[slot] != Empty && cells[slot] != cell) {
            slot = (slot + 1) & (slots - 1);
        }
        if (cells[slot] == Empty) {
            cells[slot] = cell;
            firsts[slot] = static_cast<u16>(v);
        }
        taken[v] = firsts[slot];
    }
    const auto* indices = reinterpret_cast<const u16*>(source.indices);
    const u32 triangles = index_count / 3;
    const u32 chunks = (index_count + ChunkIndices - 1) / ChunkIndices;
    copy.chunks = std::make_unique<ShadowChunk[]>(chunks + 1);
    copy.indices.reserve(index_count);
    for (u32 t = 0; t < triangles; t++) {
        ShadowChunk& chunk = copy.chunks[t / TrianglesPerChunk];
        if (t % TrianglesPerChunk == 0) {
            chunk = {.before = static_cast<u32>(copy.indices.size()), .kept = {}};
        }
        std::array<u16, 3> corners;
        for (u32 k = 0; k < 3; k++) {
            const u16 index = indices[3 * t + k];
            if (index >= vertex_count) {
                return {};
            }
            corners[k] = taken[index];
        }
        if (corners[0] != corners[1] && corners[1] != corners[2] && corners[0] != corners[2]) {
            copy.indices.insert(copy.indices.end(), corners.begin(), corners.end());
            const u32 within = t % TrianglesPerChunk;
            chunk.kept[within / 32] |= 1u << (within % 32);
        }
    }
    copy.chunks[chunks] = {.before = static_cast<u32>(copy.indices.size()), .kept = {}};
    if (8 * copy.indices.size() > 7ull * index_count) {
        return {};
    }
    return copy;
}

void Update(vk::CommandBuffer cmd, u64 frame, u64 completed) {
    Retire(frame, completed);
    const u32 seconds = static_cast<u32>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - g_start)
            .count());
    g_seconds.store(seconds, std::memory_order_relaxed);
#ifdef GR2_HORIZON_NATIVE
    const auto dev_budget = g_memory->DeviceBudget();
    const bool pressure =
        Textures::Squeezed() || (dev_budget.budget != 0 && dev_budget.usage * 10 >= dev_budget.budget * 7);
    if (frame % ScanFrames == 0 && pressure) {
#else
    if (frame % ScanFrames == 0 && Textures::Squeezed()) {
#endif
        u32 evicts = 0;
        const u32 high = [] {
            std::scoped_lock lock{g_mutex};
            return g_unused;
        }();
        for (u32 handle = 0; handle < high && evicts < EvictsPerScan; handle++) {
            Mesh& mesh = g_meshes[handle];
            const Resident& resident = g_resident[handle];
            if (!mesh.ready.load(std::memory_order_relaxed) || resident.skinned || resident.cloth ||
                resident.vertices.allocation == nullptr ||
                seconds - mesh.used.load(std::memory_order_relaxed) < EvictSeconds) {
                continue;
            }
            mesh.ready.store(false, std::memory_order_relaxed);
            mesh.eviction.store(Evicting, std::memory_order_release);
            // The packet of this frame, or the one the capture is writing, can still draw it.
            g_evictions.push_back({handle, frame + 1, resident.vertices.allocation});
            evicts++;
        }
    }

    std::vector<u32> uploaded;
    u64 budget = UploadBudget;
    {
        std::scoped_lock lock{g_mutex};
        while (!g_pending.empty() && budget != 0) {
            const u32 handle = g_pending.front();
            g_pending.pop_front();
            Mesh& mesh = g_meshes[handle];
            const VAddr shape = mesh.shape.load(std::memory_order_relaxed);
            // A handle freed and reused before its first upload is queued twice.
            if (shape == 0 || g_resident[handle].vertices.buffer) {
                continue;
            }
            Source source;
            u32 first_index = 0;
            if (!ReadShape(shape, source)) {
                g_stats.skipped++;
                continue;
            }
            // The far shadow cascade's copy follows the mesh's indices.
            ShadowCopy shadow =
                BuildShadowCopy(source, source.vertex_bytes / std::max(source.stride, 1u));
            const u32 shadow_bytes = static_cast<u32>(2 * shadow.indices.size());
            const u32 held_indices = source.index_bytes / 2 + shadow_bytes / 2;
            if (!AllocateIndices(held_indices, first_index) &&
                (!GrowIndices(cmd, frame, held_indices) ||
                 !AllocateIndices(held_indices, first_index))) {
                // Until device memory has room for a larger index buffer, uploads wait.
                g_pending.push_front(handle);
                break;
            }
            // The skin stream, then the cloth data, follow the vertex data in the mesh's buffer.
            const u32 vertex_count = source.vertex_bytes / std::max(source.stride, 1u);
            const bool cloth = source.particles != 0 && source.stride != 0;
            const bool valid_cloth = cloth && ValidSoftBody(source, vertex_count);
            g_stats.bad_cloth += cloth && !valid_cloth;
            const auto align = [](u32 offset) { return (offset + 15) & ~15u; };
            const u32 skin_offset = align(source.vertex_bytes);
            const u32 skin_end =
                source.skin != 0 ? skin_offset + source.skin_bytes : source.vertex_bytes;
            const u32 particles_offset = align(skin_end);
            const u32 constraints_offset = align(particles_offset + source.particle_bytes);
            const u32 map_offset = align(constraints_offset + source.constraint_bytes);
            // The shaders read the map as u32s.
            const u32 data_end =
                valid_cloth ? map_offset + ((source.map_bytes + 3) & ~3u) : skin_end;
            // An element's read at the last vertex reaches up to its offset (at most 255 bytes)
            // plus 16 bytes past it, and world.vert's whole read of a vertex 32 bytes past its
            // start (Scene::WholeVertexStride); the zeroed tail keeps such reads inside the buffer.
            constexpr u32 ElementTail = 272;
            const u32 vertex_region = data_end + ElementTail;
            const u64 bytes = u64{vertex_region} + source.index_bytes + shadow_bytes;
            if (!g_memory->Reserve(vertex_region)) {
                FreeIndices(first_index, held_indices);
                g_pending.push_front(handle);
                break;
            }
            Staging staging{
                .buffer = g_memory->CreateBuffer(bytes, vk::BufferUsageFlagBits::eTransferSrc,
                                                 Placement::Staging),
                .frame = frame,
            };
            Buffer vertices = g_memory->CreateBuffer(vertex_region,
                                                     vk::BufferUsageFlagBits::eStorageBuffer |
                                                         vk::BufferUsageFlagBits::eTransferSrc |
                                                         vk::BufferUsageFlagBits::eTransferDst,
                                                     Placement::Device);
            if (staging.buffer.mapped == nullptr || !vertices.buffer) {
                FreeIndices(first_index, held_indices);
                g_memory->Destroy(staging.buffer);
                g_memory->Destroy(vertices);
                g_stats.skipped++;
                continue;
            }
            std::memcpy(staging.buffer.mapped, reinterpret_cast<const void*>(source.vertices),
                        source.vertex_bytes);
            std::memset(staging.buffer.mapped + data_end, 0, ElementTail);
            if (source.skin != 0) {
                std::memcpy(staging.buffer.mapped + skin_offset,
                            reinterpret_cast<const void*>(source.skin), source.skin_bytes);
            }
            if (valid_cloth) {
                std::memcpy(staging.buffer.mapped + particles_offset,
                            reinterpret_cast<const void*>(source.particles), source.particle_bytes);
                std::memcpy(staging.buffer.mapped + constraints_offset,
                            reinterpret_cast<const void*>(source.constraints),
                            source.constraint_bytes);
                std::memcpy(staging.buffer.mapped + map_offset,
                            reinterpret_cast<const void*>(source.particle_map), source.map_bytes);
            }
            // Every index must name a vertex inside the copied vertex data. The game's copy is
            // read, as the staging memory is write-combined.
            u32 max_index = 0;
            if (source.index_bytes != 0) {
                std::memcpy(staging.buffer.mapped + vertex_region,
                            reinterpret_cast<const void*>(source.indices), source.index_bytes);
                std::memcpy(staging.buffer.mapped + vertex_region + source.index_bytes,
                            shadow.indices.data(), shadow_bytes);
                const auto* index_data = reinterpret_cast<const u16*>(source.indices);
                max_index = *std::max_element(index_data, index_data + source.index_bytes / 2);
            }
            if (g_stats.uploads_logged < LoggedUploads) {
                g_stats.uploads_logged++;
                LOG_INFO(Render_Vulkan,
                         "GR2port: mesh {:#x}: {} vertices of {} bytes, position format {} at {}, "
                         "{} indices up to {}",
                         shape, vertex_count, source.stride, source.position >> 8,
                         source.position & 0xff, source.index_bytes / 2, max_index);
            }
            if (source.stride == 0 || max_index >= vertex_count ||
                (source.skin != 0 && max_index >= source.skin_bytes / SkinStride)) {
                FreeIndices(first_index, held_indices);
                g_memory->Destroy(staging.buffer);
                g_memory->Destroy(vertices);
                g_stats.skipped++;
                g_stats.bad_indices++;
                continue;
            }
            const vk::BufferCopy vertex_copy{.size = vertex_region};
            cmd.copyBuffer(staging.buffer.buffer, vertices.buffer, vertex_copy, g_device->dispatch);
            if (source.index_bytes != 0) {
                const vk::BufferCopy index_copy{
                    .srcOffset = vertex_region,
                    .dstOffset = 2ull * first_index,
                    .size = (source.index_bytes & ~1u) + shadow_bytes,
                };
                cmd.copyBuffer(staging.buffer.buffer, g_index_buffer.buffer, index_copy,
                               g_device->dispatch);
            }
            mesh.vertices = vertices.address;
            mesh.first_index = first_index;
            mesh.indices = source.index_bytes / 2;
            mesh.stride = source.stride;
            mesh.vertex_bytes = source.vertex_bytes;
            mesh.position = source.position;
            mesh.texcoord = source.texcoord;
            mesh.texcoord1 = source.texcoord1;
            mesh.normal = source.normal;
            mesh.tangent = source.tangent;
            mesh.vertex_color = source.vertex_color;
            SetBox(source, vertex_count, mesh);
            SetWeightSum(source, mesh);
            std::unique_ptr<ChunkBox[]> chunk_tree = BuildChunks(source, mesh, mesh.chunks);
            mesh.chunk_tree = chunk_tree.get();
            mesh.shadow_first_index = first_index + source.index_bytes / 2;
            mesh.shadow_chunks = shadow.chunks.get();
            g_stats.shadow_indices += shadow_bytes / 2;
            g_stats.shadow_source_indices += shadow.chunks ? source.index_bytes / 2 : 0;
            mesh.skin = source.skin != 0 ? vertices.address + skin_offset : 0;
            mesh.skin_bytes = source.skin != 0 ? source.skin_bytes : 0;
            mesh.particles = valid_cloth ? vertices.address + particles_offset : 0;
            mesh.constraints = valid_cloth ? vertices.address + constraints_offset : 0;
            mesh.particle_map = valid_cloth ? vertices.address + map_offset : 0;
            mesh.particle_count = valid_cloth ? source.particle_count : 0;
            if (valid_cloth && g_stats.cloth < LoggedCloth) {
                LOG_INFO(Render_Vulkan,
                         "GR2port: cloth of mesh {:#x}: {} particles, {} constraints, {} map "
                         "entries for {} vertices",
                         shape, source.particle_count, source.constraint_bytes / 4,
                         source.map_bytes / 2, vertex_count);
            }
            g_stats.no_texcoord += source.texcoord == 0;
            g_stats.no_normal += source.normal == 0;
            g_stats.skinned += source.skin != 0;
            g_stats.cloth += valid_cloth;
            g_resident[handle] = {
                .vertices = vertices,
                .first_index = first_index,
                .indices = held_indices,
                .skinned = source.skin != 0,
                .cloth = valid_cloth,
                .chunk_tree = std::move(chunk_tree),
                .shadow_chunks = std::move(shadow.chunks),
            };
            g_staging.push_back(staging);
            g_stats.meshes++;
            g_stats.uploaded_bytes += bytes;
            g_stats.resident_bytes += bytes;
            uploaded.push_back(handle);
            budget = bytes >= budget ? 0 : budget - bytes;
        }
        g_stats.pending = static_cast<u32>(g_pending.size());
        g_stats.missed_unloads = g_missed_unloads;
        g_stats.lost_handles = g_lost_handles;
    }
    if (uploaded.empty()) {
        return;
    }
    const vk::MemoryBarrier2 barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eVertexShader |
                        vk::PipelineStageFlagBits2::eIndexInput |
                        vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eIndexRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier},
                         g_device->dispatch);
    for (const u32 handle : uploaded) {
        g_meshes[handle].ready.store(true, std::memory_order_release);
    }
}

u32 ShadowIndex(const Mesh& mesh, u32 index) {
    constexpr u32 TrianglesPerChunk = ChunkIndices / 3;
    const u32 triangle = index / 3;
    const ShadowChunk& chunk = mesh.shadow_chunks[triangle / TrianglesPerChunk];
    const u32 within = triangle % TrianglesPerChunk;
    u32 kept = 0;
    for (u32 word = 0; word < within / 32; word++) {
        kept += std::popcount(chunk.kept[word]);
    }
    if (within % 32 != 0) {
        kept += std::popcount(chunk.kept[within / 32] & ((1u << (within % 32)) - 1));
    }
    return chunk.before + 3 * kept;
}

vk::Buffer IndexBuffer() {
    return g_index_buffer.buffer;
}

u64 IndexAddress() {
    return g_index_buffer.address;
}

Stats TakeStats() {
    Stats stats = g_stats;
    g_stats.uploaded_bytes = 0;
    g_stats.skipped = 0;
    g_stats.bad_indices = 0;
    g_stats.bad_cloth = 0;
    return stats;
}

u64 CurrentResidentBytes() {
    return g_stats.resident_bytes;
}

u64 CurrentIndexBytes() {
    return 2 * g_stats.index_capacity;
}

u32 CurrentCount() {
    return g_stats.meshes;
}

} // namespace Gr2Port::Meshes

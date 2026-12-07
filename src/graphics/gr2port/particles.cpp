// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <span>
#include <vector>

#include "common/logging/log.h"
#include "graphics/gr2port/catcher_counts.h"
#include "graphics/gr2port/catcher_note.h"
#include "graphics/gr2port/device_lost.h"
#include "graphics/gr2port/fog.h"
#include "graphics/gr2port/look.h"
#include "graphics/gr2port/memory.h"
#include "graphics/gr2port/meshes.h"
#include "graphics/gr2port/particles.h"
#include "graphics/gr2port/pass_times.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/point_lights.h"
#include "graphics/gr2port/self_translucent.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/shaders/collision_backup_comp.h"
#include "graphics/gr2port/shaders/color_backup_comp.h"
#include "graphics/gr2port/shaders/emitter_color_comp.h"
#include "graphics/gr2port/shaders/emitter_color_probe_comp.h"
#include "graphics/gr2port/shaders/fullscreen_vert.h"
#include "graphics/gr2port/shaders/gpu_emitter_spawn_catcher_comp.h"
#include "graphics/gr2port/shaders/gpu_emitter_spawn_comp.h"
#include "graphics/gr2port/shaders/gpu_object_update_comp.h"
#include "graphics/gr2port/shaders/gpu_particle_clear_comp.h"
#include "graphics/gr2port/shaders/gpu_particle_move_comp.h"
#include "graphics/gr2port/shaders/gpu_sample_mesh_comp.h"
#include "graphics/gr2port/shaders/gpu_sample_skinned_mesh_comp.h"
#include "graphics/gr2port/shaders/model_blur_frag.h"
#include "graphics/gr2port/shaders/model_blur_soft_frag.h"
#include "graphics/gr2port/shaders/model_distortion_frag.h"
#include "graphics/gr2port/shaders/model_distortion_soft_frag.h"
#include "graphics/gr2port/shaders/model_fog_frag.h"
#include "graphics/gr2port/shaders/model_fog_lit_frag.h"
#include "graphics/gr2port/shaders/model_fog_lit_soft_frag.h"
#include "graphics/gr2port/shaders/model_fog_soft_frag.h"
#include "graphics/gr2port/shaders/model_gbuffer_frag.h"
#include "graphics/gr2port/shaders/model_gbuffer_soft_frag.h"
#include "graphics/gr2port/shaders/model_lit_frag.h"
#include "graphics/gr2port/shaders/model_lit_soft_frag.h"
#include "graphics/gr2port/shaders/model_plain_frag.h"
#include "graphics/gr2port/shaders/model_plain_soft_frag.h"
#include "graphics/gr2port/shaders/model_shadow_budget_vert.h"
#include "graphics/gr2port/shaders/model_shadow_vert.h"
#include "graphics/gr2port/shaders/model_vert.h"
#include "graphics/gr2port/shaders/particle_active_comp.h"
#include "graphics/gr2port/shaders/particle_compact_comp.h"
#include "graphics/gr2port/shaders/particle_effect_frag.h"
#include "graphics/gr2port/shaders/particle_effect_shadow_budget_vert.h"
#include "graphics/gr2port/shaders/particle_effect_shadow_frag.h"
#include "graphics/gr2port/shaders/particle_effect_shadow_vert.h"
#include "graphics/gr2port/shaders/particle_effect_vert.h"
#include "graphics/gr2port/shaders/particle_gem_frag.h"
#include "graphics/gr2port/shaders/particle_gem_shadow_budget_vert.h"
#include "graphics/gr2port/shaders/particle_gem_shadow_vert.h"
#include "graphics/gr2port/shaders/particle_gem_vert.h"
#include "graphics/gr2port/shaders/particle_half_frag.h"
#include "graphics/gr2port/shaders/particle_half_merge_frag.h"
#include "graphics/gr2port/shaders/particle_merge_comp.h"
#include "graphics/gr2port/shaders/particle_mesh_shadow_frag.h"
#include "graphics/gr2port/shaders/particle_step_comp.h"
#include "graphics/gr2port/shaders/particle_surface_color_frag.h"
#include "graphics/gr2port/shaders/particle_surface_color_vert.h"
#include "graphics/gr2port/shaders/particle_surface_frag.h"
#include "graphics/gr2port/shaders/particle_surface_shadow_budget_vert.h"
#include "graphics/gr2port/shaders/particle_surface_shadow_vert.h"
#include "graphics/gr2port/shaders/particle_surface_tangent_color_frag.h"
#include "graphics/gr2port/shaders/particle_surface_tangent_color_vert.h"
#include "graphics/gr2port/shaders/particle_surface_tangent_frag.h"
#include "graphics/gr2port/shaders/particle_surface_tangent_vert.h"
#include "graphics/gr2port/shaders/particle_surface_vert.h"
#include "graphics/gr2port/shaders/sprite_blur_frag.h"
#include "graphics/gr2port/shaders/sprite_blur_soft_frag.h"
#include "graphics/gr2port/shaders/sprite_distortion_frag.h"
#include "graphics/gr2port/shaders/sprite_distortion_soft_frag.h"
#include "graphics/gr2port/shaders/sprite_fog_frag.h"
#include "graphics/gr2port/shaders/sprite_fog_lit_frag.h"
#include "graphics/gr2port/shaders/sprite_fog_lit_soft_frag.h"
#include "graphics/gr2port/shaders/sprite_fog_soft_frag.h"
#include "graphics/gr2port/shaders/sprite_gbuffer_frag.h"
#include "graphics/gr2port/shaders/sprite_gbuffer_soft_frag.h"
#include "graphics/gr2port/shaders/sprite_lit_frag.h"
#include "graphics/gr2port/shaders/sprite_lit_soft_frag.h"
#include "graphics/gr2port/shaders/sprite_plain_frag.h"
#include "graphics/gr2port/shaders/sprite_plain_soft_frag.h"
#include "graphics/gr2port/shaders/sprite_ribbon_shadow_budget_vert.h"
#include "graphics/gr2port/shaders/sprite_ribbon_shadow_vert.h"
#include "graphics/gr2port/shaders/sprite_ribbon_vert.h"
#include "graphics/gr2port/shaders/sprite_shadow_budget_vert.h"
#include "graphics/gr2port/shaders/sprite_shadow_frag.h"
#include "graphics/gr2port/shaders/sprite_shadow_soft_frag.h"
#include "graphics/gr2port/shaders/sprite_shadow_vert.h"
#include "graphics/gr2port/shaders/sprite_vert.h"
#include "graphics/gr2port/shadows.h"
#include "graphics/gr2port/textures.h"
#include "graphics/gr2port/upscaler.h"
#include "graphics/gr2port/world.h"

namespace Gr2Port::Particles {

namespace {

// The programs' groups: 64 threads wide.
constexpr u32 GroupThreads = 64;
// The active list's words: its length and the dispatch's group counts come first.
constexpr u32 ActiveListWord = 4;
// The library's buffers: gpuDescription and gpuMaterials.
constexpr u64 DescriptionBytes = u64{0x8000} * 0x100;
constexpr u64 MaterialBytes = u64{0x10000} * 0x230;
constexpr u64 ColorStride = 16;
constexpr u64 NoiseBytes = 0x2200;
// The curve atlas, whose last rows the game writes from the CPU.
constexpr vk::Format CurveFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr vk::Extent2D CurveExtent{0x800, 0x400};
constexpr u32 CurveCpuFirstRow = 0x3c0;
constexpr u32 CurveCpuRows = 0x40;
constexpr u64 CurveTexelBytes = 8;
constexpr u64 CurveCpuBytes = u64{CurveExtent.width} * CurveCpuRows * CurveTexelBytes;
// A curve's rows, which are also the height of a block of the atlas. A block holds the columns of
// 0x800 descriptions.
constexpr u32 CurveRows = 0x40;
constexpr u32 CurveBlockColumns = 0x800;
constexpr u32 CurveBlocks = 0x10;
constexpr u64 CurveStagingBytes = u64{CurveExtent.width} * CurveExtent.height * CurveTexelBytes;
constexpr u64 StagingBytes = DescriptionBytes + MaterialBytes + CurveCpuBytes + NoiseBytes;
// Frames the staging buffer stays in use after a copy, and that depth stays unready after a resize.
constexpr u32 FramesInFlight = 3;
constexpr u32 ProgramCount = static_cast<u32>(Scene::ParticleProgram::Count);
constexpr u32 ShapeCount = static_cast<u32>(Scene::ParticleShape::Count);
constexpr u32 FogFirstProgram = static_cast<u32>(Scene::ParticleProgram::Fog);
constexpr u32 FogEndProgram = static_cast<u32>(Scene::ParticleProgram::Distortion);
// The passes with programs, in the game's order: before it copies the scene, those that read the
// copy, and after them. The fog's low path (LW) draws its passes before the fog, the opaque one
// with the opaque draws and the others after TransparentBg; the high path (HW) after the fog.
struct Modes {
    std::span<const u32> before_copy;
    std::span<const u32> of_copy;
    std::span<const u32> after_copy;
};
constexpr std::array<u32, 1> ModesLowOpaque{11};
constexpr std::array<u32, 1> ModesLowBeforeCopy{10};
constexpr std::array<u32, 2> ModesLowOfCopy{12, 13};
constexpr std::array<u32, 2> ModesBeforeCopy{15, 14};
constexpr std::array<u32, 2> ModesOfCopy{16, 17};
constexpr std::array<u32, 2> ModesAfterCopy{1, 0};

Modes ModesOf(Group group) {
    switch (group) {
    case Group::LowOpaque:
        return {.before_copy = ModesLowOpaque};
    case Group::LowTransparent:
        return {.before_copy = ModesLowBeforeCopy, .of_copy = ModesLowOfCopy};
    default:
        return {
            .before_copy = ModesBeforeCopy, .of_copy = ModesOfCopy, .after_copy = ModesAfterCopy};
    }
}

bool Holds(const Modes& modes, u32 mode) {
    const auto holds = [mode](std::span<const u32> list) {
        return std::find(list.begin(), list.end(), mode) != list.end();
    };
    return holds(modes.before_copy) || holds(modes.of_copy) || holds(modes.after_copy);
}
// SelfTranslucent's passes draw sprites, with the programs before the fog's.
constexpr u32 SelfTranslucentFirstMode = 18;
constexpr u32 SelfTranslucentPrograms = FogFirstProgram;
constexpr u32 ShadowPrograms = static_cast<u32>(Scene::ParticleShadowProgram::Count);
constexpr vk::ImageSubresourceRange ColorRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
constexpr vk::ImageSubresourceRange DepthRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
// How often the pool is read back to count what is alive, and where a particle holds its life.
constexpr u64 AliveCheckFrames = 600;
constexpr u64 ParticleLifeOffset = 28;

struct DrawPush {
    u64 draws;
    u64 particle;
    u64 emitter;
    u64 effect;
    u64 description;
    u64 material;
    u64 color;
    u64 light;
    u64 fog;
    u64 instance;
    u64 point_lights;
    u64 light_grid;
    u64 shadow_budget;
    u64 live_instances;
};

// The G-buffer's debris programs' push constants: the draws', then the set-ups the compaction
// stored (particle_merged_vertex.glsl's LoadDebrisVertex).
struct SurfacePush {
    DrawPush draw;
    u64 setups;
};

// particle_compact.comp's push constants: the draws', then its jobs and the commands it writes.
struct CompactPush {
    DrawPush draw;
    u64 jobs;
    u64 commands;
};

struct UpdatePush {
    u64 emitter_in;
    u64 effect_in;
    u64 owner_in;
    u64 description;
    u64 emitter_out;
    u64 active;
};

struct StepPush {
    u64 records;
    u32 count;
    float frames;
};

struct ActivePush {
    u64 owners;
    u64 emitters;
    u64 descriptions;
    u64 steps;
    u64 active;
    u32 objects;
    u32 padding;
};

struct MovePush {
    u64 particle_in;
    u64 emitter_in;
    u64 effect_in;
    u64 description;
    u64 particle_out;
    u64 per_scene;
    u64 noise;
};

struct SpawnPush {
    u64 effect_in;
    u64 description;
    u64 particle_out;
    u64 emitter_out;
    u64 active;
};

struct EmitterColorPush {
    u64 emitter_in;
    u64 description;
    u64 color_out;
    u64 per_scene;
    u64 active;
};

// emitter_color.comp with PROBE.
struct ColorProbePush {
    EmitterColorPush colors;
    u64 dispatch;
    u32 groups[2];
};

// The programs without a skin read the members before weights.
struct SamplePush {
    u64 vertices;
    u64 description;
    u64 particle_out;
    u64 emitter_out;
    u64 constants;
    u64 weights;
    u64 palette;
};

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::Format g_scene_format;
vk::Format g_depth_format;
std::atomic<bool> g_ready{false};

std::array<Pipeline, ShapeCount * ProgramCount> g_draws;
// Pass 1's materials turn blending off: they replace the colour and clear the antialias history's
// mark, with the programs before the fog's.
constexpr u32 OpaqueMode = 1;
constexpr u32 OpaquePrograms = FogFirstProgram;
std::array<Pipeline, ShapeCount * OpaquePrograms> g_opaque;
// Kind 4's effect meshes, blended as the other particles, and replacing the colour in pass 1.
Pipeline g_effect;
Pipeline g_effect_opaque;
std::array<Pipeline, SelfTranslucentPrograms * 2> g_self_translucent;
std::array<Pipeline, ShadowPrograms> g_shadow_pipelines;
std::array<Pipeline, Scene::ParticleSurfacePipelines> g_surface_pipelines;
Pipeline g_update;
Pipeline g_active_pipeline;
Pipeline g_step_pipeline;
Pipeline g_clear;
Pipeline g_move;
Pipeline g_spawn;
Pipeline g_sample;
Pipeline g_sample_skinned;
vk::Sampler g_curve_sampler;
vk::Sampler g_depth_sampler;
vk::DescriptorSetLayout g_compute_layout;
vk::DescriptorSetLayout g_draw_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_compute_curve_set;
vk::DescriptorSet g_compute_depth_set;
// ExtractEmitterColor reads the quarter copy of the albedo that BackupColorBuffer made the frame
// before, then BackupColorBuffer makes this frame's.
Pipeline g_emitter_color;
Pipeline g_color_probe;
Pipeline g_color_backup;
// The layout of both copies' sets, which are written when their images are made. Pushed instead,
// each copy reads another image on an RTX 2080 Ti, with validation clean.
vk::DescriptorSetLayout g_backup_layout;
vk::DescriptorSet g_compute_color_set;
// The albedo and the copy.
vk::DescriptorSet g_color_backup_set;
Image g_color_copy;
Buffer g_color_copy_size;
bool g_color_copy_cleared = false;
// The copy's dispatch, which the probe sets and a run of the copy clears; and whether the albedo
// holds a frame that the copy does not have yet.
Buffer g_color_dispatch;
bool g_color_backup_due = false;
// BackupCollisionBuffer's copy of the world's depth, at the game's half of its 1920x1080 target,
// which the move program's constants name; and the program that makes it.
constexpr vk::Extent2D CollisionExtent{960, 540};
Pipeline g_collision_backup;
// The scene's depth and the copy.
vk::DescriptorSet g_collision_set;
Image g_collision;
Buffer g_collision_size;
bool g_collision_cleared = false;
vk::DescriptorSet g_draw_set;
// As g_draw_set, with the copy of the depth, for draws while the scene's depth is written.
vk::DescriptorSet g_copy_set;

// With half_resolution_particles, the passes after the fog draw at half the scene's size: the
// draws blend premultiplied colour into g_half_color, whose alpha keeps the share of the scene that
// shows through, tested against g_half_depth, which those that write the depth write, while they
// read its copy from before them; then one draw blends the target over the scene, and another
// moves the depth they wrote into the scene's.
bool g_half = false;
// Without the distortion setting, the distortion passes (12 and 16) are left out.
bool g_distortion = true;
std::array<Pipeline, ShapeCount * ProgramCount> g_half_draws;
Pipeline g_half_effect;
// The particle_half program's passes, chosen by its push constant.
constexpr u32 HalfDownsample = 0;
constexpr u32 HalfComposite = 1;
constexpr u32 HalfDepthMerge = 2;
Pipeline g_half_downsample;
Pipeline g_half_composite;
Pipeline g_half_depth_merge;
// As g_half_composite, as the first draw of a rendering of the draws at full size, whose depth it
// leaves alone.
Pipeline g_half_composite_in_draws;
vk::DescriptorSetLayout g_half_layout;
vk::DescriptorPool g_half_pool;
// As g_draw_set, with the half depth's copy; and the scene's depth, the half colour and the half
// depth for the passes, and the half depth's copy for the merge.
vk::DescriptorSet g_half_set;
vk::DescriptorSet g_downsample_set;
vk::DescriptorSet g_composite_set;
vk::DescriptorSet g_merge_set;
vk::DescriptorSet g_merge_before_set;
Image g_half_color;
Image g_half_depth;
Image g_half_depth_copy;

Image g_curves;
Image g_background;
Image g_depth_copy;
bool g_depth_copy_ready = false;
Buffer g_instances;
Buffer g_staging;
Buffer g_description;
Buffer g_material;
Buffer g_noise;
Buffer g_colors;
std::array<Buffer, 2> g_particles;
std::array<Buffer, 2> g_objects;
// Per emitter, the steps since its owner let it go and its description; and the list of emitters
// the update and spawn programs run on, after its length and its dispatch.
Buffer g_steps;
Buffer g_active;
u32 g_next = 0;
u32 g_generation = 0;
u64 g_frames = 0;
u64 g_copied_frame = 0;
u64 g_depth_ready_frame = 0;
bool g_noise_copied = false;
bool g_pool_ready = false;
// The compaction's jobs and refs (particle_compact.comp): a debris draw, whether its programs take
// their particles from the instance list, its instances, where its list starts in the live words,
// its first ref and refs, and where its set-ups go, 0 for a draw that stores none; and a command
// of it, by its index in the packet's.
struct CompactJob {
    u32 draw;
    u32 listed;
    u32 instances;
    u32 list;
    u32 first_ref;
    u32 refs;
    u64 setups;
};
static_assert(sizeof(CompactJob) == 32);
struct CompactRef {
    u32 command;
    u32 index_count;
    u32 first_index;
    u32 unused;
};
static_assert(sizeof(CompactRef) == 16);
// A frame's compaction: its jobs then refs, its live words (a word a draw, where its list of shown
// instances starts, then the lists) and the packet's indexed commands as it writes them for the
// debris draws. A frame takes the one at g_frames, which the frames in flight leave alone.
struct Compaction {
    Buffer jobs;
    Buffer live;
    Buffer commands;
    // The G-buffer's draws' set-ups, a record a live word of theirs (SetupBytes).
    Buffer setups;
    // particle_merge.comp's: its runs, the merged commands, the room taken and the merged indices.
    Buffer merge_runs;
    Buffer merged;
    Buffer merge_taken;
    Buffer indices;
};
std::array<Compaction, FramesInFlight> g_compactions;
Pipeline g_compact;
Pipeline g_merge;
// As particle_merge.comp's MergeRun and push constants.
struct MergeRun {
    u32 first;
    u32 count;
    u32 run;
    u32 unused;
};
struct MergePush {
    u64 runs;
    u64 commands;
    u64 merged;
    u64 taken;
    u64 live;
    u64 indices;
    u64 mesh_indices;
    u32 slot_start;
    u32 index_room;
    u32 slot_room;
};
// A frame's room for the merged debris runs' indices and slots; a run past it keeps its draws.
constexpr u32 MergedIndexRoom = 1u << 21;
constexpr u32 MergedSlotRoom = 1u << 17;
// As particle_gpu_model_vertex.glsl's.
constexpr u64 SetupBytes = 160;
// The frame whose debris runs particle_merge.comp merged.
u64 g_merged_frame = ~0ull;
// The frame whose debris draws the compaction listed.
u64 g_compacted_frame = ~0ull;
// The records of the pool CreatePool made, which bound each frame's counts.
u32 g_pool_particles = 0;
u32 g_pool_objects = 0;
bool g_curves_ready = false;
bool g_fog_ready = false;
struct QueuedCurve {
    u32 destination;
    u32 columns;
    u64 offset;
};
// Curves on their way to the atlas, with their texels one after another, row by row.
std::mutex g_curve_mutex;
std::vector<QueuedCurve> g_curve_queue;
std::vector<u8> g_curve_texels;
Buffer g_curve_staging;
u64 g_curve_copied_frame = 0;
u64 g_curves_copied = 0;
// The curves copied into the atlas, in its layout, for a new device's atlas to start from.
std::vector<u8> g_curve_atlas;
Buffer g_alive_copy;
u64 g_alive_frame = 0;
u32 g_alive_pool = 0;

// Builds the pipelines, some of whose shaders run to thousands of instructions.
void Build() {
    const auto start = std::chrono::steady_clock::now();
    const Device& d = *g_device;
    PipelineBatch batch{d};
    const std::array compute_sets{g_compute_layout};
    const std::array draw_sets{Textures::SetLayout(), g_draw_layout};
    batch.Add(g_update, GPU_OBJECT_UPDATE_COMP, sizeof(UpdatePush), compute_sets);
    batch.Add(g_active_pipeline, PARTICLE_ACTIVE_COMP, sizeof(ActivePush));
    // The compaction's set 1 holds the curves for the compute stage, as particle_gpu_vertex.glsl
    // names them.
    const std::array compact_sets{Textures::SetLayout(), g_compute_layout};
    batch.Add(g_compact, PARTICLE_COMPACT_COMP, sizeof(CompactPush), compact_sets);
    batch.Add(g_merge, PARTICLE_MERGE_COMP, sizeof(MergePush));
    batch.Add(g_step_pipeline, PARTICLE_STEP_COMP, sizeof(StepPush));
    batch.Add(g_clear, GPU_PARTICLE_CLEAR_COMP, sizeof(u64));
    batch.Add(g_move, GPU_PARTICLE_MOVE_COMP, sizeof(MovePush), compute_sets);
    // The catcher's build counts the spawns its limits cut.
    static_assert(sizeof(SpawnPush) <= Catcher::Counts::Offset);
    batch.Add(g_spawn,
              Catcher::On ? std::span<const u32>{GPU_EMITTER_SPAWN_CATCHER_COMP}
                          : std::span<const u32>{GPU_EMITTER_SPAWN_COMP},
              Catcher::Counts::PushBytes(sizeof(SpawnPush)), compute_sets);
    batch.Add(g_sample, GPU_SAMPLE_MESH_COMP, sizeof(SamplePush));
    batch.Add(g_sample_skinned, GPU_SAMPLE_SKINNED_MESH_COMP, sizeof(SamplePush));
    batch.Add(g_emitter_color, EMITTER_COLOR_COMP, sizeof(EmitterColorPush), compute_sets);
    batch.Add(g_color_probe, EMITTER_COLOR_PROBE_COMP, sizeof(ColorProbePush), compute_sets);
    const std::array backup_sets{g_backup_layout};
    batch.Add(g_color_backup, COLOR_BACKUP_COMP, 2 * sizeof(u64), backup_sets);
    batch.Add(g_collision_backup, COLLISION_BACKUP_COMP, sizeof(u64), backup_sets);
    using Programs = std::array<std::span<const u32>, ProgramCount>;
    const Programs sprite_pixels{
        SPRITE_PLAIN_FRAG,           SPRITE_PLAIN_SOFT_FRAG,   SPRITE_LIT_FRAG,
        SPRITE_LIT_SOFT_FRAG,        SPRITE_FOG_FRAG,          SPRITE_FOG_SOFT_FRAG,
        SPRITE_FOG_LIT_FRAG,         SPRITE_FOG_LIT_SOFT_FRAG, SPRITE_DISTORTION_FRAG,
        SPRITE_DISTORTION_SOFT_FRAG, SPRITE_BLUR_FRAG,         SPRITE_BLUR_SOFT_FRAG,
    };
    const Programs model_pixels{
        MODEL_PLAIN_FRAG,           MODEL_PLAIN_SOFT_FRAG,   MODEL_LIT_FRAG,
        MODEL_LIT_SOFT_FRAG,        MODEL_FOG_FRAG,          MODEL_FOG_SOFT_FRAG,
        MODEL_FOG_LIT_FRAG,         MODEL_FOG_LIT_SOFT_FRAG, MODEL_DISTORTION_FRAG,
        MODEL_DISTORTION_SOFT_FRAG, MODEL_BLUR_FRAG,         MODEL_BLUR_SOFT_FRAG,
    };
    struct Shape {
        std::span<const u32> vertex;
        vk::PrimitiveTopology topology;
        const Programs& pixels;
    };
    const std::array<Shape, ShapeCount> shapes{{
        {SPRITE_VERT, vk::PrimitiveTopology::eTriangleStrip, sprite_pixels},
        {SPRITE_RIBBON_VERT, vk::PrimitiveTopology::eTriangleStrip, sprite_pixels},
        {MODEL_VERT, vk::PrimitiveTopology::eTriangleList, model_pixels},
    }};
    constexpr vk::ColorComponentFlags AllComponents =
        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    // The half target's blend: colour as over the scene, and alpha, the share of the scene that
    // shows through, scaled by one minus the fragment's alpha.
    constexpr vk::PipelineColorBlendAttachmentState Over{
        .blendEnable = true,
        .srcColorBlendFactor = vk::BlendFactor::eOne,
        .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
        .colorBlendOp = vk::BlendOp::eAdd,
        .srcAlphaBlendFactor = vk::BlendFactor::eZero,
        .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask = AllComponents,
    };
    for (u32 shape = 0; shape < ShapeCount; shape++) {
        for (u32 program = 0; program < ProgramCount; program++) {
            GraphicsPipelineInfo info{
                .vertex = shapes[shape].vertex,
                .fragment = shapes[shape].pixels[program],
                .color = g_scene_format,
                .depth = g_depth_format,
                .topology = shapes[shape].topology,
                .depth_test = true,
                .depth_write = false,
                .depth_compare = vk::CompareOp::eGreaterOrEqual,
                .premultiplied_blend = true,
                .clear_target_alpha = true,
                .dynamic_depth_and_cull = true,
                .push_constant_bytes = sizeof(DrawPush),
                .set_layouts = draw_sets,
            };
            batch.Add(g_draws[shape * ProgramCount + program], info);
            if (g_half) {
                info.blend = &Over;
                batch.Add(g_half_draws[shape * ProgramCount + program], info);
            }
        }
    }
    constexpr vk::PipelineColorBlendAttachmentState Replace{
        .blendEnable = true,
        .srcColorBlendFactor = vk::BlendFactor::eOne,
        .dstColorBlendFactor = vk::BlendFactor::eZero,
        .colorBlendOp = vk::BlendOp::eAdd,
        .srcAlphaBlendFactor = vk::BlendFactor::eZero,
        .dstAlphaBlendFactor = vk::BlendFactor::eZero,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
    for (u32 shape = 0; shape < ShapeCount; shape++) {
        for (u32 program = 0; program < OpaquePrograms; program++) {
            batch.Add(g_opaque[shape * OpaquePrograms + program],
                      {
                          .vertex = shapes[shape].vertex,
                          .fragment = shapes[shape].pixels[program],
                          .color = g_scene_format,
                          .depth = g_depth_format,
                          .topology = shapes[shape].topology,
                          .depth_test = true,
                          .depth_write = false,
                          .depth_compare = vk::CompareOp::eGreaterOrEqual,
                          .blend = &Replace,
                          .dynamic_depth_and_cull = true,
                          .push_constant_bytes = sizeof(DrawPush),
                          .set_layouts = draw_sets,
                      });
        }
    }
    const GraphicsPipelineInfo effect{
        .vertex = PARTICLE_EFFECT_VERT,
        .fragment = PARTICLE_EFFECT_FRAG,
        .color = g_scene_format,
        .depth = g_depth_format,
        .topology = vk::PrimitiveTopology::eTriangleList,
        .depth_test = true,
        .depth_write = false,
        .depth_compare = vk::CompareOp::eGreaterOrEqual,
        .premultiplied_blend = true,
        .clear_target_alpha = true,
        .dynamic_depth_and_cull = true,
        .push_constant_bytes = sizeof(DrawPush),
        .set_layouts = draw_sets,
    };
    GraphicsPipelineInfo effect_opaque = effect;
    effect_opaque.premultiplied_blend = false;
    effect_opaque.clear_target_alpha = false;
    effect_opaque.blend = &Replace;
    batch.Add(g_effect, effect);
    batch.Add(g_effect_opaque, effect_opaque);
    if (g_half) {
        // Pass 1's pipelines draw into the half target as they are, since it has the scene's
        // format: they replace its colour and zero its alpha, so none of the scene shows through.
        GraphicsPipelineInfo half_effect = effect;
        half_effect.blend = &Over;
        batch.Add(g_half_effect, half_effect);
        // The scene takes the target's colour plus its own times the target's alpha, and its
        // alpha turns 0 as under any particle.
        constexpr vk::PipelineColorBlendAttachmentState Composite{
            .blendEnable = true,
            .srcColorBlendFactor = vk::BlendFactor::eOne,
            .dstColorBlendFactor = vk::BlendFactor::eSrcAlpha,
            .colorBlendOp = vk::BlendOp::eAdd,
            .srcAlphaBlendFactor = vk::BlendFactor::eZero,
            .dstAlphaBlendFactor = vk::BlendFactor::eZero,
            .alphaBlendOp = vk::BlendOp::eAdd,
            .colorWriteMask = AllComponents,
        };
        const std::array half_sets{g_half_layout};
        batch.Add(g_half_downsample, {
                                         .vertex = FULLSCREEN_VERT,
                                         .fragment = PARTICLE_HALF_FRAG,
                                         .depth = g_depth_format,
                                         .depth_test = true,
                                         .depth_compare = vk::CompareOp::eAlways,
                                         .push_constant_bytes = sizeof(u32),
                                         .set_layouts = half_sets,
                                     });
        batch.Add(g_half_composite, {
                                        .vertex = FULLSCREEN_VERT,
                                        .fragment = PARTICLE_HALF_FRAG,
                                        .color = g_scene_format,
                                        .blend = &Composite,
                                        .push_constant_bytes = sizeof(u32),
                                        .set_layouts = half_sets,
                                    });
        const std::array merge_sets{g_half_layout, g_half_layout};
        batch.Add(g_half_depth_merge, {
                                          .vertex = FULLSCREEN_VERT,
                                          .fragment = PARTICLE_HALF_MERGE_FRAG,
                                          .depth = g_depth_format,
                                          .depth_test = true,
                                          .depth_compare = vk::CompareOp::eGreaterOrEqual,
                                          .push_constant_bytes = sizeof(u32),
                                          .set_layouts = merge_sets,
                                      });
        batch.Add(g_half_composite_in_draws, {
                                                 .vertex = FULLSCREEN_VERT,
                                                 .fragment = PARTICLE_HALF_FRAG,
                                                 .color = g_scene_format,
                                                 .depth = g_depth_format,
                                                 .blend = &Composite,
                                                 .push_constant_bytes = sizeof(u32),
                                                 .set_layouts = half_sets,
                                             });
    }
    for (u32 program = 0; program < SelfTranslucentPrograms; program++) {
        for (u32 tested = 0; tested < 2; tested++) {
            batch.Add(g_self_translucent[program * 2 + tested],
                      {
                          .vertex = SPRITE_VERT,
                          .fragment = sprite_pixels[program],
                          .color = SelfTranslucent::ColorFormat,
                          .depth = SelfTranslucent::DepthFormat,
                          .topology = vk::PrimitiveTopology::eTriangleStrip,
                          .depth_test = tested != 0,
                          .depth_write = false,
                          .depth_compare = vk::CompareOp::eGreaterOrEqual,
                          .stencil_equal = true,
                          .premultiplied_blend = true,
                          .push_constant_bytes = sizeof(DrawPush),
                          .set_layouts = draw_sets,
                      });
        }
    }
    struct ProgramPair {
        std::span<const u32> vertex;
        std::span<const u32> fragment;
        vk::PrimitiveTopology topology;
    };
    // The shadow pass's programs, with its time budget where the GPU has one.
    const bool budgeted = Shadows::Budgeted(*g_device);
    const auto vertex = [budgeted](std::span<const u32> plain, std::span<const u32> budget) {
        return budgeted ? budget : plain;
    };
    const std::span<const u32> sprite = vertex(SPRITE_SHADOW_VERT, SPRITE_SHADOW_BUDGET_VERT);
    const std::span<const u32> ribbon =
        vertex(SPRITE_RIBBON_SHADOW_VERT, SPRITE_RIBBON_SHADOW_BUDGET_VERT);
    const std::array<ProgramPair, ShadowPrograms> shadow_programs{{
        {sprite, SPRITE_SHADOW_FRAG, vk::PrimitiveTopology::eTriangleStrip},
        {sprite, SPRITE_SHADOW_SOFT_FRAG, vk::PrimitiveTopology::eTriangleStrip},
        {vertex(MODEL_SHADOW_VERT, MODEL_SHADOW_BUDGET_VERT),
         {},
         vk::PrimitiveTopology::eTriangleList},
        {ribbon, SPRITE_SHADOW_FRAG, vk::PrimitiveTopology::eTriangleStrip},
        {ribbon, SPRITE_SHADOW_SOFT_FRAG, vk::PrimitiveTopology::eTriangleStrip},
        {vertex(PARTICLE_SURFACE_SHADOW_VERT, PARTICLE_SURFACE_SHADOW_BUDGET_VERT),
         PARTICLE_MESH_SHADOW_FRAG, vk::PrimitiveTopology::eTriangleList},
        {vertex(PARTICLE_GEM_SHADOW_VERT, PARTICLE_GEM_SHADOW_BUDGET_VERT),
         PARTICLE_MESH_SHADOW_FRAG, vk::PrimitiveTopology::eTriangleList},
        {vertex(PARTICLE_EFFECT_SHADOW_VERT, PARTICLE_EFFECT_SHADOW_BUDGET_VERT),
         PARTICLE_EFFECT_SHADOW_FRAG, vk::PrimitiveTopology::eTriangleList},
    }};
    for (u32 i = 0; i < ShadowPrograms; i++) {
        batch.Add(g_shadow_pipelines[i], {
                                             .vertex = shadow_programs[i].vertex,
                                             .fragment = shadow_programs[i].fragment,
                                             .depth = Shadows::DepthFormat,
                                             .topology = shadow_programs[i].topology,
                                             .depth_test = true,
                                             .depth_compare = vk::CompareOp::eLessOrEqual,
                                             .depth_bias = true,
                                             .dynamic_depth_and_cull = true,
                                             .push_constant_bytes = sizeof(DrawPush),
                                             .set_layouts = draw_sets,
                                         });
    }
    const std::array<ProgramPair, Scene::ParticleSurfaceVariants> surface_programs{{
        {PARTICLE_SURFACE_VERT, PARTICLE_SURFACE_FRAG, vk::PrimitiveTopology::eTriangleList},
        {PARTICLE_SURFACE_TANGENT_VERT, PARTICLE_SURFACE_TANGENT_FRAG,
         vk::PrimitiveTopology::eTriangleList},
        {PARTICLE_SURFACE_COLOR_VERT, PARTICLE_SURFACE_COLOR_FRAG,
         vk::PrimitiveTopology::eTriangleList},
        {PARTICLE_SURFACE_TANGENT_COLOR_VERT, PARTICLE_SURFACE_TANGENT_COLOR_FRAG,
         vk::PrimitiveTopology::eTriangleList},
    }};
    for (u32 i = 0; i < Scene::ParticleSurfaceVariants; i++) {
        batch.Add(g_surface_pipelines[i], {
                                              .vertex = surface_programs[i].vertex,
                                              .fragment = surface_programs[i].fragment,
                                              .colors = World::SurfaceFormats,
                                              .depth = g_depth_format,
                                              .topology = surface_programs[i].topology,
                                              .depth_test = true,
                                              .depth_compare = vk::CompareOp::eGreaterOrEqual,
                                              .dynamic_depth_and_cull = true,
                                              .push_constant_bytes = sizeof(SurfacePush),
                                              .set_layouts = draw_sets,
                                          });
    }
    const std::array<std::span<const u32>, 2> sprite_gbuffer{SPRITE_GBUFFER_FRAG,
                                                             SPRITE_GBUFFER_SOFT_FRAG};
    const std::array<std::span<const u32>, 2> model_gbuffer{MODEL_GBUFFER_FRAG,
                                                            MODEL_GBUFFER_SOFT_FRAG};
    for (u32 shape = 0; shape < ShapeCount; shape++) {
        const bool model = shape == static_cast<u32>(Scene::ParticleShape::Model);
        for (u32 soft = 0; soft < 2; soft++) {
            batch.Add(g_surface_pipelines[Scene::ParticleSurfaceVariants + shape * 2 + soft],
                      {
                          .vertex = shapes[shape].vertex,
                          .fragment = model ? model_gbuffer[soft] : sprite_gbuffer[soft],
                          .colors = World::SurfaceFormats,
                          .depth = g_depth_format,
                          .topology = shapes[shape].topology,
                          .depth_test = true,
                          .depth_compare = vk::CompareOp::eGreaterOrEqual,
                          .dynamic_depth_and_cull = true,
                          .push_constant_bytes = sizeof(DrawPush),
                          .set_layouts = draw_sets,
                      });
        }
    }
    batch.Add(g_surface_pipelines[Scene::ParticleSurfaceGem],
              {
                  .vertex = PARTICLE_GEM_VERT,
                  .fragment = PARTICLE_GEM_FRAG,
                  .colors = World::SurfaceFormats,
                  .depth = g_depth_format,
                  .topology = vk::PrimitiveTopology::eTriangleList,
                  .depth_test = true,
                  .depth_compare = vk::CompareOp::eGreaterOrEqual,
                  .dynamic_depth_and_cull = true,
                  .push_constant_bytes = sizeof(SurfacePush),
                  .set_layouts = draw_sets,
              });
    const bool built = batch.Build();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count();
    if (!built) {
        LOG_ERROR(Render_Vulkan, "GR2port particles: a pipeline failed, after {} ms", ms);
        return;
    }
    LOG_INFO(Render_Vulkan, "GR2port particles: pipelines built in {} ms", ms);
    Catcher::Counts::Counting(g_spawn, vk::ShaderStageFlagBits::eCompute);
    SavePipelineCache(d);
    g_ready.store(true, std::memory_order_release);
}

void WriteSampledImage(vk::DescriptorSet set, u32 binding, vk::ImageView view,
                       vk::ImageLayout layout) {
    const vk::DescriptorImageInfo info{.imageView = view, .imageLayout = layout};
    const vk::WriteDescriptorSet write{
        .dstSet = set,
        .dstBinding = binding,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eSampledImage,
        .pImageInfo = &info,
    };
    g_device->device.updateDescriptorSets(write, {}, g_device->dispatch);
}

void WriteStorageImage(vk::DescriptorSet set, u32 binding, vk::ImageView view) {
    const vk::DescriptorImageInfo info{.imageView = view, .imageLayout = vk::ImageLayout::eGeneral};
    const vk::WriteDescriptorSet write{
        .dstSet = set,
        .dstBinding = binding,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eStorageImage,
        .pImageInfo = &info,
    };
    g_device->device.updateDescriptorSets(write, {}, g_device->dispatch);
}

Buffer CreateStorage(u64 bytes) {
    return g_memory->CreateBuffer(bytes,
                                  vk::BufferUsageFlagBits::eStorageBuffer |
                                      vk::BufferUsageFlagBits::eTransferDst |
                                      vk::BufferUsageFlagBits::eTransferSrc,
                                  Placement::Device);
}

// Makes the pool at the sizes the game chose, at least Scene::ParticlePoolParticles and
// Scene::ParticlePoolObjects records, zeroed as the game's are.
bool CreatePool(vk::CommandBuffer cmd, const Scene::ParticleHeader& frame) {
    const auto& dl = g_device->dispatch;
    const u64 particle_bytes =
        std::max(frame.particle_bytes, u64{Scene::ParticlePoolParticles} * Scene::ParticleBytes);
    const u64 object_bytes =
        std::max(frame.object_bytes, u64{Scene::ParticlePoolObjects} * Scene::ParticleObjectBytes);
    for (u32 i = 0; i < 2; i++) {
        g_particles[i] = CreateStorage(particle_bytes);
        g_objects[i] = CreateStorage(object_bytes);
        if (!g_particles[i].buffer || !g_objects[i].buffer) {
            return false;
        }
        cmd.fillBuffer(g_particles[i].buffer, 0, VK_WHOLE_SIZE, 0, dl);
        cmd.fillBuffer(g_objects[i].buffer, 0, VK_WHOLE_SIZE, 0, dl);
    }
    const u64 objects = object_bytes / Scene::ParticleObjectBytes;
    g_pool_particles = static_cast<u32>(particle_bytes / Scene::ParticleBytes);
    g_pool_objects = static_cast<u32>(objects);
    g_steps = CreateStorage(objects * sizeof(u32));
    g_active = g_memory->CreateBuffer(ActiveListWord * sizeof(u32) + objects * sizeof(u32),
                                      vk::BufferUsageFlagBits::eStorageBuffer |
                                          vk::BufferUsageFlagBits::eIndirectBuffer |
                                          vk::BufferUsageFlagBits::eTransferDst,
                                      Placement::Device);
    if (!g_steps.buffer || !g_active.buffer) {
        return false;
    }
    cmd.fillBuffer(g_steps.buffer, 0, VK_WHOLE_SIZE, 0, dl);
    g_colors = CreateStorage(objects * ColorStride);
    if (!g_colors.buffer) {
        return false;
    }
    // Emitters stay white until the first frame takes their colour from the albedo.
    const float one = 1.0f;
    u32 bits;
    std::memcpy(&bits, &one, sizeof(bits));
    cmd.fillBuffer(g_colors.buffer, 0, VK_WHOLE_SIZE, bits, dl);
    g_alive_copy = g_memory->CreateBuffer(particle_bytes, vk::BufferUsageFlagBits::eTransferDst,
                                          Placement::Readback);
    if (!g_alive_copy.buffer) {
        return false;
    }
    // Ribbons can read their particles through a list, here in the pool's order.
    const u32 capacity = static_cast<u32>(particle_bytes / Scene::ParticleBytes);
    g_instances = g_memory->CreateBuffer(
        capacity * sizeof(u32), vk::BufferUsageFlagBits::eStorageBuffer, Placement::Upload);
    if (!g_instances.buffer) {
        return false;
    }
    for (u32 i = 0; i < capacity; i++) {
        std::memcpy(g_instances.mapped + u64{i} * sizeof(u32), &i, sizeof(u32));
    }
    LOG_INFO(Render_Vulkan, "GR2port particles: pool {} bytes for {}, objects {} bytes for {}",
             frame.particle_bytes, frame.particles, frame.object_bytes, frame.objects);
    return true;
}

// Now and then copies the pool the simulation has just written, and later counts what is alive.
void CheckAlive(vk::CommandBuffer cmd, const Scene::ParticleHeader& frame, const Buffer& pool) {
    if (g_alive_frame != 0) {
        if (g_frames < g_alive_frame + FramesInFlight) {
            return;
        }
        u32 alive = 0;
        for (u32 i = 0; i < g_alive_pool; i++) {
            float life;
            std::memcpy(&life, g_alive_copy.mapped + i * Scene::ParticleBytes + ParticleLifeOffset,
                        sizeof(life));
            alive += life > 0.0f ? 1 : 0;
        }
        LOG_INFO(Render_Vulkan, "GR2port particles: {} alive of a pool of {}", alive, g_alive_pool);
        g_alive_frame = 0;
    }
    if (g_frames % AliveCheckFrames != 0) {
        return;
    }
    g_alive_frame = g_frames;
    g_alive_pool = std::min(frame.particles, g_pool_particles);
    const auto& dl = g_device->dispatch;
    cmd.copyBuffer(pool.buffer, g_alive_copy.buffer,
                   vk::BufferCopy{.size = u64{g_alive_pool} * Scene::ParticleBytes}, dl);
    const vk::MemoryBarrier2 to_host{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eHost,
        .dstAccessMask = vk::AccessFlagBits2::eHostRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_host}, dl);
}

// Copies what the game changed in its library, when the staging buffer is free.
void CopyLibrary(vk::CommandBuffer cmd, const Scene::ParticleHeader& frame) {
    const auto& dl = g_device->dispatch;
    if (frame.generation == g_generation || g_frames < g_copied_frame + FramesInFlight ||
        frame.description_source == 0 || frame.material_source == 0) {
        return;
    }
    g_generation = frame.generation;
    g_copied_frame = g_frames;
    std::memcpy(g_staging.mapped, reinterpret_cast<const void*>(frame.description_source),
                DescriptionBytes);
    std::memcpy(g_staging.mapped + DescriptionBytes,
                reinterpret_cast<const void*>(frame.material_source), MaterialBytes);
    cmd.copyBuffer(g_staging.buffer, g_description.buffer, vk::BufferCopy{.size = DescriptionBytes},
                   dl);
    cmd.copyBuffer(g_staging.buffer, g_material.buffer,
                   vk::BufferCopy{.srcOffset = DescriptionBytes, .size = MaterialBytes}, dl);
    // CopyLiveDescriptions overwrites some of these descriptions next.
    const vk::MemoryBarrier2 before_live{
        .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &before_live}, dl);
    if (frame.curve_source != 0) {
        const u64 at = DescriptionBytes + MaterialBytes;
        std::memcpy(g_staging.mapped + at, reinterpret_cast<const void*>(frame.curve_source),
                    CurveCpuBytes);
        const vk::BufferImageCopy region{
            .bufferOffset = at,
            .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
            .imageOffset = {0, static_cast<s32>(CurveCpuFirstRow), 0},
            .imageExtent = {CurveExtent.width, CurveCpuRows, 1},
        };
        cmd.copyBufferToImage(g_staging.buffer, g_curves.image, vk::ImageLayout::eGeneral, region,
                              dl);
    }
    LOG_INFO(Render_Vulkan, "GR2port particles: library copied, generation {}", g_generation);
}

// Copies the descriptions the game rewrites each frame, which this packet holds.
void CopyLiveDescriptions(vk::CommandBuffer cmd, const Scene::ParticleHeader& frame,
                          const u8* packet, vk::Buffer buffer, u64 offset) {
    if (frame.live_descriptions == 0) {
        return;
    }
    const u32 live = std::min(frame.live_descriptions, Scene::MaxParticleLiveDescriptions);
    std::array<u32, Scene::MaxParticleLiveDescriptions> indices;
    std::memcpy(indices.data(), packet + Scene::ParticleLiveIndicesOffset, live * sizeof(u32));
    std::array<vk::BufferCopy, Scene::MaxParticleLiveDescriptions> regions;
    u32 copies = 0;
    for (u32 i = 0; i < live; i++) {
        // A description past the table is left out, as the game's write past its buffer is.
        if (indices[i] >= DescriptionBytes / Scene::ParticleDescriptionBytes) {
            continue;
        }
        regions[copies++] = vk::BufferCopy{
            .srcOffset = offset + Scene::ParticleLiveOffset + i * Scene::ParticleDescriptionBytes,
            .dstOffset = indices[i] * Scene::ParticleDescriptionBytes,
            .size = Scene::ParticleDescriptionBytes,
        };
    }
    if (copies == 0) {
        return;
    }
    cmd.copyBuffer(buffer, g_description.buffer,
                   vk::ArrayProxy<const vk::BufferCopy>(copies, regions.data()),
                   g_device->dispatch);
}

// Copies the curves the game has made into the atlas, as its bake program does.
void CopyCurves(vk::CommandBuffer cmd) {
    if (g_frames < g_curve_copied_frame + FramesInFlight) {
        return;
    }
    std::vector<QueuedCurve> curves;
    std::vector<u8> texels;
    {
        std::scoped_lock lock{g_curve_mutex};
        curves.swap(g_curve_queue);
        texels.swap(g_curve_texels);
    }
    if (curves.empty()) {
        return;
    }
    if (texels.size() > CurveStagingBytes) {
        LOG_ERROR(Render_Vulkan, "GR2port particles: {} bytes of curves do not fit, {} curves lost",
                  texels.size(), curves.size());
        return;
    }
    g_curve_copied_frame = g_frames;
    std::memcpy(g_curve_staging.mapped, texels.data(), texels.size());
    g_curve_atlas.resize(CurveStagingBytes);
    std::vector<vk::BufferImageCopy> regions;
    for (const QueuedCurve& curve : curves) {
        for (u32 column = 0; column < curve.columns;) {
            const u32 at = curve.destination + column;
            const u32 x = at % CurveBlockColumns;
            const u32 block = at / CurveBlockColumns;
            const u32 columns = std::min(curve.columns - column, CurveBlockColumns - x);
            if (block < CurveBlocks) {
                regions.push_back({
                    .bufferOffset = curve.offset + column * CurveTexelBytes,
                    .bufferRowLength = curve.columns,
                    .bufferImageHeight = CurveRows,
                    .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                    .imageOffset = {static_cast<s32>(x), static_cast<s32>(block * CurveRows), 0},
                    .imageExtent = {columns, CurveRows, 1},
                });
                for (u32 row = 0; row < CurveRows; row++) {
                    std::memcpy(g_curve_atlas.data() +
                                    ((u64{block} * CurveRows + row) * CurveExtent.width + x) *
                                        CurveTexelBytes,
                                texels.data() + curve.offset +
                                    (u64{row} * curve.columns + column) * CurveTexelBytes,
                                columns * CurveTexelBytes);
                }
            }
            column += columns;
        }
    }
    cmd.copyBufferToImage(g_curve_staging.buffer, g_curves.image, vk::ImageLayout::eGeneral,
                          regions, g_device->dispatch);
    g_curves_copied += curves.size();
    LOG_INFO(Render_Vulkan, "GR2port particles: {} curves copied, {} in all", curves.size(),
             g_curves_copied);
}

// Orders the next work after everything earlier: the pool passes between passes this way.
void FullBarrier(vk::CommandBuffer cmd) {
    const vk::MemoryBarrier2 barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier},
                         g_device->dispatch);
}

u32 Groups(u32 threads) {
    return (threads + GroupThreads - 1) / GroupThreads;
}

// Places the particles of the frame's meshes that do so, each after the last: they share the pool.
void RecordSamples(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet,
                   u64 address, u32 next) {
    const auto& dl = g_device->dispatch;
    const u64 samples = Scene::ParticleSamplesOffset(header.room);
    for (u32 i = 0; i < header.particles.samples; i++) {
        const u64 at = samples + u64{i} * sizeof(Scene::ParticleSample);
        Scene::ParticleSample sample;
        std::memcpy(&sample, packet + at, sizeof(sample));
        const SamplePush push{
            .vertices = sample.vertices,
            .description = g_description.address,
            .particle_out = g_particles[next].address,
            .emitter_out = g_objects[next].address,
            .constants = address + at,
            .weights = sample.weights,
            .palette = address + sample.palette_offset,
        };
        const Pipeline& pipeline = sample.weights != 0 ? g_sample_skinned : g_sample;
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline.pipeline, dl);
        cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push),
                          &push, dl);
        cmd.dispatch(1, 1, 1, dl);
        FullBarrier(cmd);
    }
}

DrawPush MakePush(const Scene::Room& room, u64 address) {
    const u32 current = g_next;
    return {
        .draws = address + Scene::ParticleDrawsOffset(room),
        .particle = g_particles[current].address,
        .emitter = g_objects[current].address,
        .effect = address + Scene::ParticleEffectsOffset,
        .description = g_description.address,
        .material = g_material.address,
        .color = g_colors.address,
        .light = address + Scene::ParticleLightOffset,
        .fog = address + Scene::ParticleFogOffset,
        .instance = g_instances.address,
        .point_lights = address + Scene::PointLightsOffset,
        .light_grid = PointLights::GridAddress(),
        .shadow_budget = address + Scene::ShadowsOffset + offsetof(Scene::Shadows, deadline),
        .live_instances = g_compactions[g_frames % FramesInFlight].live.address,
    };
}

// Whether a run's programs are the debris programs, which take their instances from the
// compaction's lists: the surfaces' model pipelines, and the shadows' model, surface and gem
// programs.
bool Compacted(const Scene::ParticleRun& run) {
    if (run.mode == Scene::ParticleSurfaceMode) {
        return run.pipeline < Scene::ParticleSurfaceVariants ||
               run.pipeline == Scene::ParticleSurfaceGem;
    }
    if (run.mode >= Scene::ParticleShadowMode) {
        const auto program = static_cast<Scene::ParticleShadowProgram>(run.pipeline);
        return program == Scene::ParticleShadowProgram::Model ||
               program == Scene::ParticleShadowProgram::Surface ||
               program == Scene::ParticleShadowProgram::Gem;
    }
    return false;
}

// Makes buffer anew, at least twice as large, when it holds less than bytes: the frames in flight
// are done with it.
bool Hold(Buffer& buffer, u64 bytes, vk::BufferUsageFlags usage, Placement placement) {
    if (buffer.size >= bytes) {
        return true;
    }
    u64 size = std::max<u64>(2 * buffer.size, 64 << 10);
    while (size < bytes) {
        size *= 2;
    }
    g_memory->Destroy(buffer);
    buffer = g_memory->CreateBuffer(size, usage, placement);
    return static_cast<bool>(buffer.buffer);
}

void SetRunState(vk::CommandBuffer cmd, const Scene::ParticleRun& run, bool can_write) {
    const auto& dl = g_device->dispatch;
    cmd.setDepthTestEnable(run.tested != 0, dl);
    cmd.setDepthWriteEnable(run.write != 0 && can_write, dl);
    cmd.setCullMode(run.cull == 1   ? vk::CullModeFlagBits::eFront
                    : run.cull == 2 ? vk::CullModeFlagBits::eBack
                                    : vk::CullModeFlagBits::eNone,
                    dl);
}

void DrawRun(vk::CommandBuffer cmd, const Scene::Room& room, const Scene::ParticleRun& run,
             vk::Buffer buffer, u64 offset) {
    const auto& dl = g_device->dispatch;
    if (run.indexed != 0) {
        cmd.drawIndexedIndirect(buffer,
                                offset + Scene::ParticleIndexedCommandsOffset(room) +
                                    run.first * sizeof(Scene::Command),
                                run.count, sizeof(Scene::Command), dl);
    } else {
        cmd.drawIndirect(buffer,
                         offset + Scene::ParticleCommandsOffset(room) +
                             run.first * sizeof(Scene::VertexCommand),
                         run.count, sizeof(Scene::VertexCommand), dl);
    }
}

// The packet's runs, in runs.
void CopyRuns(const Scene::Header& header, const u8* packet,
              std::vector<Scene::ParticleRun>& runs) {
    runs.resize(header.particles.runs);
    std::memcpy(runs.data(), packet + Scene::ParticleRunsOffset(header.room),
                runs.size() * sizeof(Scene::ParticleRun));
}

// Draws a packet's runs of one mode that have their own pipelines, inside a rendering.
void DrawOwnRuns(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet, u64 address,
                 vk::Buffer buffer, u64 offset, u32 mode, std::span<const Pipeline> pipelines) {
    const auto& dl = g_device->dispatch;
    const Scene::ParticleHeader& frame = header.particles;
    static std::vector<Scene::ParticleRun> runs;
    CopyRuns(header, packet, runs);
    const DrawPush push = MakePush(header.room, address);
    cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
    u32 bound = ~0u;
    const bool compacted = g_compacted_frame == g_frames;
    for (u32 i = 0; i < frame.runs; i++) {
        const Scene::ParticleRun& run = runs[i];
        if (run.mode != mode || run.pipeline >= pipelines.size() ||
            (Compacted(run) && (!compacted || run.indexed == 0))) {
            continue;
        }
        if (run.pipeline != bound) {
            bound = run.pipeline;
            const Pipeline& pipeline = pipelines[run.pipeline];
            const std::array sets{Textures::Set(), g_copy_set};
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0, sets, {},
                                   dl);
            if (Compacted(run) && run.mode == Scene::ParticleSurfaceMode) {
                const SurfacePush surface{
                    .draw = push,
                    .setups = g_compactions[g_frames % FramesInFlight].setups.address,
                };
                cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0,
                                  sizeof(surface), &surface, dl);
            } else {
                cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0,
                                  sizeof(push), &push, dl);
            }
        }
        SetRunState(cmd, run, true);
        if (Compacted(run)) {
            const Compaction& compaction = g_compactions[g_frames % FramesInFlight];
            // A merged run's one draw; where the run did not fit, it draws nothing and the run's
            // commands draw, and otherwise they draw nothing.
            if (g_merged_frame == g_frames) {
                cmd.bindIndexBuffer(compaction.indices.buffer, 0, vk::IndexType::eUint32, dl);
                cmd.drawIndexedIndirect(compaction.merged.buffer, u64{i} * sizeof(Scene::Command),
                                        1, sizeof(Scene::Command), dl);
                cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
            }
            cmd.drawIndexedIndirect(compaction.commands.buffer,
                                    u64{run.first} * sizeof(Scene::Command), run.count,
                                    sizeof(Scene::Command), dl);
        } else {
            DrawRun(cmd, header.room, run, buffer, offset);
        }
    }
}

// Clears the copy of the depth, which the shaders may name before any frame has copied it.
void PrepareDepthCopy(vk::CommandBuffer cmd) {
    const auto& dl = g_device->dispatch;
    const vk::ImageMemoryBarrier2 to_clear{
        .dstStageMask = vk::PipelineStageFlagBits2::eClear,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = g_depth_copy.image,
        .subresourceRange = DepthRange,
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &to_clear}, dl);
    cmd.clearDepthStencilImage(g_depth_copy.image, vk::ImageLayout::eTransferDstOptimal,
                               vk::ClearDepthStencilValue{0.0f, 0}, DepthRange, dl);
    const vk::ImageMemoryBarrier2 to_read{
        .srcStageMask = vk::PipelineStageFlagBits2::eClear,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask =
            vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
        .image = g_depth_copy.image,
        .subresourceRange = DepthRange,
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &to_read}, dl);
}

// Clears the collision copy to the far depth and leaves it in its only layout.
void ClearCollision(vk::CommandBuffer cmd) {
    const auto& dl = g_device->dispatch;
    g_collision_cleared = true;
    constexpr vk::ImageSubresourceRange Range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    const vk::ImageMemoryBarrier2 layout{
        .dstStageMask = vk::PipelineStageFlagBits2::eClear,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eGeneral,
        .image = g_collision.image,
        .subresourceRange = Range,
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &layout}, dl);
    cmd.clearColorImage(g_collision.image, vk::ImageLayout::eGeneral,
                        vk::ClearColorValue{.float32 = std::array<float, 4>{0, 0, 0, 0}}, Range,
                        dl);
    FullBarrier(cmd);
}

// Copies the scene's depth for the programs to read while draws write it, as the game's copy of
// its depth lets them, and leaves the depth an attachment.
void CopyDepth(vk::CommandBuffer cmd, const Image& depth, vk::Extent2D extent) {
    const auto& dl = g_device->dispatch;
    constexpr auto Copy = vk::PipelineStageFlagBits2::eCopy;
    constexpr auto Fragment = vk::PipelineStageFlagBits2::eFragmentShader;
    constexpr auto Tests = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                           vk::PipelineStageFlagBits2::eLateFragmentTests;
    constexpr auto ReadOnly = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    constexpr auto Source = vk::ImageLayout::eTransferSrcOptimal;
    constexpr auto Target = vk::ImageLayout::eTransferDstOptimal;
    const std::array<vk::ImageMemoryBarrier2, 2> before{{
        {.srcStageMask = Fragment | Tests,
         .dstStageMask = Copy,
         .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
         .oldLayout = ReadOnly,
         .newLayout = Source,
         .image = depth.image,
         .subresourceRange = DepthRange},
        {.srcStageMask = vk::PipelineStageFlagBits2::eVertexShader | Fragment,
         .dstStageMask = Copy,
         .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
         .oldLayout = vk::ImageLayout::eUndefined,
         .newLayout = Target,
         .image = g_depth_copy.image,
         .subresourceRange = DepthRange},
    }};
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(before.size()),
                          .pImageMemoryBarriers = before.data()},
                         dl);
    const vk::ImageCopy region{
        .srcSubresource = {vk::ImageAspectFlagBits::eDepth, 0, 0, 1},
        .dstSubresource = {vk::ImageAspectFlagBits::eDepth, 0, 0, 1},
        .extent = vk::Extent3D{extent.width, extent.height, 1},
    };
    cmd.copyImage(depth.image, Source, g_depth_copy.image, Target, region, dl);
    const std::array<vk::ImageMemoryBarrier2, 2> after{{
        {.srcStageMask = Copy,
         .dstStageMask = Tests,
         .dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
         .oldLayout = Source,
         .newLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
         .image = depth.image,
         .subresourceRange = DepthRange},
        {.srcStageMask = Copy,
         .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
         .dstStageMask = vk::PipelineStageFlagBits2::eVertexShader | Fragment,
         .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
         .oldLayout = Target,
         .newLayout = ReadOnly,
         .image = g_depth_copy.image,
         .subresourceRange = DepthRange},
    }};
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(after.size()),
                          .pImageMemoryBarriers = after.data()},
                         dl);
}

// Copies the scene so far for the passes that read it, as the game's BackupColorBuffer3 does.
void CopyScene(vk::CommandBuffer cmd, vk::Extent2D extent) {
    const auto& dl = g_device->dispatch;
    constexpr auto Output = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    constexpr auto Copy = vk::PipelineStageFlagBits2::eCopy;
    constexpr auto Attachment = vk::ImageLayout::eColorAttachmentOptimal;
    constexpr auto Source = vk::ImageLayout::eTransferSrcOptimal;
    constexpr auto Target = vk::ImageLayout::eTransferDstOptimal;
    const vk::Image scene = Look::SceneImage();
    // The last frame's draws sampled the copy.
    const std::array<vk::ImageMemoryBarrier2, 2> before{{
        {.srcStageMask = Output,
         .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
         .dstStageMask = Copy,
         .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
         .oldLayout = Attachment,
         .newLayout = Source,
         .image = scene,
         .subresourceRange = ColorRange},
        {.srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
         .dstStageMask = Copy,
         .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
         .oldLayout = vk::ImageLayout::eUndefined,
         .newLayout = Target,
         .image = g_background.image,
         .subresourceRange = ColorRange},
    }};
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(before.size()),
                          .pImageMemoryBarriers = before.data()},
                         dl);
    const vk::ImageCopy region{
        .srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .extent = vk::Extent3D{extent.width, extent.height, 1},
    };
    cmd.copyImage(scene, Source, g_background.image, Target, region, dl);
    const std::array<vk::ImageMemoryBarrier2, 2> after{{
        {.srcStageMask = Copy,
         .dstStageMask = Output,
         .dstAccessMask =
             vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
         .oldLayout = Source,
         .newLayout = Attachment,
         .image = scene,
         .subresourceRange = ColorRange},
        {.srcStageMask = Copy,
         .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
         .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
         .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
         .oldLayout = Target,
         .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
         .image = g_background.image,
         .subresourceRange = ColorRange},
    }};
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(after.size()),
                          .pImageMemoryBarriers = after.data()},
                         dl);
}

void WriteCombinedImage(vk::DescriptorSet set, vk::ImageView view, vk::ImageLayout layout) {
    const vk::DescriptorImageInfo info{.imageView = view, .imageLayout = layout};
    const vk::WriteDescriptorSet write{
        .dstSet = set,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = &info,
    };
    g_device->device.updateDescriptorSets(write, {}, g_device->dispatch);
}

// Runs one of particle_half's passes at extent, inside a rendering.
void DrawHalfPass(vk::CommandBuffer cmd, const Pipeline& pipeline, vk::DescriptorSet set, u32 pass,
                  vk::Extent2D extent) {
    const auto& dl = g_device->dispatch;
    const vk::Viewport viewport{
        .width = static_cast<float>(extent.width),
        .height = static_cast<float>(extent.height),
        .maxDepth = 1.0f,
    };
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, extent}, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0, set, {}, dl);
    cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0, sizeof(pass),
                      &pass, dl);
    cmd.draw(3, 1, 0, 0, dl);
}

// Outside rendering: writes the half depth from the scene's depth, which is readable, or an
// attachment when attached is set and is left one, and the half depth's copy, which the half draws
// read while those that write the depth write the half depth; leaves the half depth an attachment.
void DownsampleDepth(vk::CommandBuffer cmd, const Image& depth, bool attached) {
    const auto& dl = g_device->dispatch;
    constexpr auto Fragment = vk::PipelineStageFlagBits2::eFragmentShader;
    constexpr auto Tests = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                           vk::PipelineStageFlagBits2::eLateFragmentTests;
    constexpr auto ReadOnly = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    constexpr auto Attachment = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    constexpr auto Writes = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                            vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    // The last half draws tested and sampled the half depth.
    const std::array<vk::ImageMemoryBarrier2, 2> before{{
        {.srcStageMask = Tests | Fragment,
         .dstStageMask = Tests,
         .dstAccessMask = Writes,
         .oldLayout = vk::ImageLayout::eUndefined,
         .newLayout = Attachment,
         .image = g_half_depth.image,
         .subresourceRange = DepthRange},
        {.srcStageMask = Tests,
         .srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
         .dstStageMask = Fragment,
         .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
         .oldLayout = Attachment,
         .newLayout = ReadOnly,
         .image = depth.image,
         .subresourceRange = DepthRange},
    }};
    cmd.pipelineBarrier2(
        {.imageMemoryBarrierCount = attached ? 2u : 1u, .pImageMemoryBarriers = before.data()}, dl);
    const vk::RenderingAttachmentInfo target{
        .imageView = g_half_depth.view,
        .imageLayout = Attachment,
        .loadOp = vk::AttachmentLoadOp::eDontCare,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    const vk::Extent2D extent = g_half_depth.extent;
    cmd.beginRendering(
        {.renderArea = {{0, 0}, extent}, .layerCount = 1, .pDepthAttachment = &target}, dl);
    DrawHalfPass(cmd, g_half_downsample, g_downsample_set, HalfDownsample, extent);
    cmd.endRendering(dl);
    constexpr auto Copy = vk::PipelineStageFlagBits2::eCopy;
    const std::array<vk::ImageMemoryBarrier2, 3> after{{
        {.srcStageMask = Tests,
         .srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
         .dstStageMask = Copy,
         .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
         .oldLayout = Attachment,
         .newLayout = vk::ImageLayout::eTransferSrcOptimal,
         .image = g_half_depth.image,
         .subresourceRange = DepthRange},
        // The last half draws read the copy.
        {.srcStageMask = Fragment,
         .dstStageMask = Copy,
         .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
         .oldLayout = vk::ImageLayout::eUndefined,
         .newLayout = vk::ImageLayout::eTransferDstOptimal,
         .image = g_half_depth_copy.image,
         .subresourceRange = DepthRange},
        {.srcStageMask = Fragment,
         .dstStageMask = Tests,
         .dstAccessMask = Writes,
         .oldLayout = ReadOnly,
         .newLayout = Attachment,
         .image = depth.image,
         .subresourceRange = DepthRange},
    }};
    cmd.pipelineBarrier2(
        {.imageMemoryBarrierCount = attached ? 3u : 2u, .pImageMemoryBarriers = after.data()}, dl);
    constexpr vk::ImageSubresourceLayers DepthLayers{vk::ImageAspectFlagBits::eDepth, 0, 0, 1};
    const vk::ImageCopy region{
        .srcSubresource = DepthLayers,
        .dstSubresource = DepthLayers,
        .extent = {extent.width, extent.height, 1},
    };
    cmd.copyImage(g_half_depth.image, vk::ImageLayout::eTransferSrcOptimal, g_half_depth_copy.image,
                  vk::ImageLayout::eTransferDstOptimal, region, dl);
    const std::array<vk::ImageMemoryBarrier2, 2> copied{{
        {.srcStageMask = Copy,
         .srcAccessMask = vk::AccessFlagBits2::eTransferRead,
         .dstStageMask = Tests,
         .dstAccessMask = Writes,
         .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
         .newLayout = Attachment,
         .image = g_half_depth.image,
         .subresourceRange = DepthRange},
        {.srcStageMask = Copy,
         .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
         .dstStageMask = Fragment,
         .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
         .oldLayout = vk::ImageLayout::eTransferDstOptimal,
         .newLayout = ReadOnly,
         .image = g_half_depth_copy.image,
         .subresourceRange = DepthRange},
    }};
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = static_cast<u32>(copied.size()),
                          .pImageMemoryBarriers = copied.data()},
                         dl);
}

// Outside rendering, after the half draws, with the scene's depth an attachment: moves the depth
// they wrote into the scene's where it lies nearer, which every pass after them reads.
void MergeHalfDepth(vk::CommandBuffer cmd, const Image& depth, vk::Extent2D extent) {
    const auto& dl = g_device->dispatch;
    const vk::ImageMemoryBarrier2 written{
        .srcStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                        vk::PipelineStageFlagBits2::eLateFragmentTests,
        .srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
        .oldLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .newLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
        .image = g_half_depth.image,
        .subresourceRange = DepthRange,
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &written}, dl);
    const vk::RenderingAttachmentInfo target{
        .imageView = depth.view,
        .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmd.beginRendering(
        {.renderArea = {{0, 0}, extent}, .layerCount = 1, .pDepthAttachment = &target}, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_half_depth_merge.layout, 1,
                           g_merge_before_set, {}, dl);
    DrawHalfPass(cmd, g_half_depth_merge, g_merge_set, HalfDepthMerge, extent);
    cmd.endRendering(dl);
}

// Outside rendering: clears the half target and begins its rendering, tested against the half
// depth, which the draws that write the depth write, with the scene's viewport at half its size.
void BeginHalf(vk::CommandBuffer cmd, vk::Extent2D extent) {
    const auto& dl = g_device->dispatch;
    // The last composite sampled the target.
    const vk::ImageMemoryBarrier2 to_target{
        .srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dstAccessMask =
            vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .image = g_half_color.image,
        .subresourceRange = ColorRange,
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &to_target}, dl);
    // No colour yet, and all of the scene shows through.
    const vk::RenderingAttachmentInfo color{
        .imageView = g_half_color.view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = {.color = vk::ClearColorValue{.float32 = std::array<float, 4>{0, 0, 0, 1}}},
    };
    const vk::RenderingAttachmentInfo depth{
        .imageView = g_half_depth.view,
        .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    const vk::Extent2D half = g_half_color.extent;
    cmd.beginRendering({.renderArea = {{0, 0}, half},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &color,
                        .pDepthAttachment = &depth},
                       dl);
    // Half pixel x covers the scene's pixels 2x and 2x + 1, jitter included.
    vk::Viewport viewport = Upscaler::SceneViewport(extent);
    viewport.x *= 0.5f;
    viewport.y *= 0.5f;
    viewport.width *= 0.5f;
    viewport.height *= 0.5f;
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{{0, 0}, half}, dl);
    cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
}

// The half target, written by its draws, sampled by the composite.
vk::ImageMemoryBarrier2 HalfColorToRead() {
    return {
        .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
        .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        .image = g_half_color.image,
        .subresourceRange = ColorRange,
    };
}

// Outside rendering, after the half target's rendering: blends the target over the scene.
void CompositeHalf(vk::CommandBuffer cmd, vk::ImageView scene, vk::Extent2D extent) {
    const auto& dl = g_device->dispatch;
    constexpr auto Output = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    const vk::ImageMemoryBarrier2 to_read = HalfColorToRead();
    const vk::MemoryBarrier2 colors{
        .srcStageMask = Output,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .dstStageMask = Output,
        .dstAccessMask =
            vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1,
                          .pMemoryBarriers = &colors,
                          .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &to_read},
                         dl);
    const vk::RenderingAttachmentInfo color{
        .imageView = scene,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmd.beginRendering({.renderArea = {{0, 0}, extent},
                        .layerCount = 1,
                        .colorAttachmentCount = 1,
                        .pColorAttachments = &color},
                       dl);
    DrawHalfPass(cmd, g_half_composite, g_composite_set, HalfComposite, extent);
    cmd.endRendering(dl);
}

} // namespace

void QueueCurve(u32 destination, u32 columns, VAddr texels, u32 pitch) {
    const u64 row_bytes = columns * CurveTexelBytes;
    std::scoped_lock lock{g_curve_mutex};
    const u64 offset = g_curve_texels.size();
    g_curve_queue.push_back({destination, columns, offset});
    g_curve_texels.resize(offset + row_bytes * CurveRows);
    for (u32 row = 0; row < CurveRows; row++) {
        std::memcpy(g_curve_texels.data() + offset + row * row_bytes,
                    reinterpret_cast<const void*>(texels + u64{row} * pitch * CurveTexelBytes),
                    row_bytes);
    }
}

bool Start(const Device& device, Memory& memory, vk::Format scene_format, vk::Format depth_format) {
    g_device = &device;
    g_memory = &memory;
    g_scene_format = scene_format;
    g_depth_format = depth_format;
    const auto& dl = device.dispatch;
    const vk::SamplerCreateInfo curve_info{
        .magFilter = vk::Filter::eLinear,
        .minFilter = vk::Filter::eLinear,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
    };
    g_curve_sampler = device.device.createSampler(curve_info, nullptr, dl).value;
    vk::SamplerCreateInfo depth_info = curve_info;
    depth_info.magFilter = vk::Filter::eNearest;
    depth_info.minFilter = vk::Filter::eNearest;
    g_depth_sampler = device.device.createSampler(depth_info, nullptr, dl).value;
    constexpr auto Sampled = vk::DescriptorType::eSampledImage;
    constexpr auto Sampler = vk::DescriptorType::eSampler;
    constexpr auto Compute = vk::ShaderStageFlagBits::eCompute;
    constexpr vk::ShaderStageFlags Drawn =
        vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    const std::array<vk::DescriptorSetLayoutBinding, 2> compute_bindings{{
        {0, Sampled, 1, Compute},
        {1, Sampler, 1, Compute, &g_curve_sampler},
    }};
    const std::array<vk::DescriptorSetLayoutBinding, 6> draw_bindings{{
        {0, Sampled, 1, Drawn},
        {1, Sampler, 1, Drawn, &g_curve_sampler},
        {2, Sampled, 1, Drawn},
        {3, Sampler, 1, Drawn, &g_depth_sampler},
        {4, Sampled, 1, Drawn},
        {5, Sampled, 1, Drawn},
    }};
    g_compute_layout = CreateSetLayout(device, compute_bindings);
    g_draw_layout = CreateSetLayout(device, draw_bindings);
    const std::array<vk::DescriptorSetLayoutBinding, 3> backup_bindings{{
        {0, Sampled, 1, Compute},
        {1, Sampler, 1, Compute, &g_depth_sampler},
        {2, vk::DescriptorType::eStorageImage, 1, Compute},
    }};
    g_backup_layout = CreateSetLayout(device, backup_bindings);
    const std::array<vk::DescriptorPoolSize, 3> sizes{{
        {Sampled, 13},
        {Sampler, 9},
        {vk::DescriptorType::eStorageImage, 2},
    }};
    g_pool = device.device
                 .createDescriptorPool({.maxSets = 7,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_curve_sampler || !g_depth_sampler || !g_compute_layout || !g_draw_layout ||
        !g_backup_layout || !g_pool) {
        return false;
    }
    const std::array layouts{g_compute_layout, g_compute_layout, g_draw_layout,  g_draw_layout,
                             g_compute_layout, g_backup_layout,  g_backup_layout};
    const auto [result, sets] = device.device.allocateDescriptorSets(
        {.descriptorPool = g_pool,
         .descriptorSetCount = static_cast<u32>(layouts.size()),
         .pSetLayouts = layouts.data()},
        dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_compute_curve_set = sets[0];
    g_compute_depth_set = sets[1];
    g_draw_set = sets[2];
    g_copy_set = sets[3];
    g_compute_color_set = sets[4];
    g_collision_set = sets[5];
    g_color_backup_set = sets[6];

    g_curves =
        memory.CreateImage(CurveFormat, CurveExtent,
                           vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                           vk::ImageAspectFlagBits::eColor);
    g_curve_staging = memory.CreateBuffer(CurveStagingBytes, vk::BufferUsageFlagBits::eTransferSrc,
                                          Placement::Staging);
    g_staging = memory.CreateBuffer(StagingBytes, vk::BufferUsageFlagBits::eTransferSrc,
                                    Placement::Staging);
    g_description = CreateStorage(DescriptionBytes);
    g_material = CreateStorage(MaterialBytes);
    g_noise = CreateStorage(NoiseBytes);
    if (!g_curves.image || !g_staging.buffer || !g_curve_staging.buffer || !g_description.buffer ||
        !g_material.buffer || !g_noise.buffer) {
        return false;
    }
    WriteSampledImage(g_compute_curve_set, 0, g_curves.view, vk::ImageLayout::eGeneral);
    WriteSampledImage(g_draw_set, 0, g_curves.view, vk::ImageLayout::eGeneral);
    WriteSampledImage(g_copy_set, 0, g_curves.view, vk::ImageLayout::eGeneral);
    g_half = Settings::Get().graphics.half_resolution_particles;
    g_distortion = Settings::Get().graphics.distortion;
    if (g_half) {
        const vk::DescriptorSetLayoutBinding half_binding{
            0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment,
            &g_depth_sampler};
        g_half_layout = CreateSetLayout(device, std::span{&half_binding, 1});
        const std::array<vk::DescriptorPoolSize, 3> half_sizes{{
            {Sampled, 4},
            {Sampler, 2},
            {vk::DescriptorType::eCombinedImageSampler, 4},
        }};
        g_half_pool =
            device.device
                .createDescriptorPool({.maxSets = 5,
                                       .poolSizeCount = static_cast<u32>(half_sizes.size()),
                                       .pPoolSizes = half_sizes.data()},
                                      nullptr, dl)
                .value;
        if (!g_half_layout || !g_half_pool) {
            return false;
        }
        const std::array half_layouts{g_draw_layout, g_half_layout, g_half_layout, g_half_layout,
                                      g_half_layout};
        const auto [half_result, half_sets] = device.device.allocateDescriptorSets(
            {.descriptorPool = g_half_pool,
             .descriptorSetCount = static_cast<u32>(half_layouts.size()),
             .pSetLayouts = half_layouts.data()},
            dl);
        if (half_result != vk::Result::eSuccess) {
            return false;
        }
        g_half_set = half_sets[0];
        g_downsample_set = half_sets[1];
        g_composite_set = half_sets[2];
        g_merge_set = half_sets[3];
        g_merge_before_set = half_sets[4];
        WriteSampledImage(g_half_set, 0, g_curves.view, vk::ImageLayout::eGeneral);
    }
    StartPipelineBuild(Build);
    return true;
}

void DeviceGone() {
    g_ready.store(false, std::memory_order_relaxed);
    g_background = {};
    g_depth_copy = {};
    g_half_color = {};
    g_half_depth = {};
    g_half_depth_copy = {};
    g_color_copy = {};
    g_color_copy_size = {};
    g_color_dispatch = {};
    g_collision = {};
    g_collision_size = {};
    g_compactions = {};
    g_pool_ready = false;
    g_curves_ready = false;
    g_noise_copied = false;
    g_generation = 0;
    g_copied_frame = 0;
    g_alive_frame = 0;
}

bool Resize(vk::ImageView depth, vk::ImageView albedo, vk::Extent2D extent) {
    g_memory->Destroy(g_background);
    g_background = g_memory->CreateImage(g_scene_format, extent,
                                         vk::ImageUsageFlagBits::eSampled |
                                             vk::ImageUsageFlagBits::eTransferDst,
                                         vk::ImageAspectFlagBits::eColor);
    g_memory->Destroy(g_depth_copy);
    g_depth_copy = g_memory->CreateImage(g_depth_format, extent,
                                         vk::ImageUsageFlagBits::eSampled |
                                             vk::ImageUsageFlagBits::eTransferDst |
                                             vk::ImageUsageFlagBits::eDepthStencilAttachment,
                                         vk::ImageAspectFlagBits::eDepth);
    if (!g_background.image || !g_depth_copy.image) {
        return false;
    }
    g_depth_copy_ready = false;
    WriteSampledImage(g_draw_set, 5, g_background.view, vk::ImageLayout::eShaderReadOnlyOptimal);
    WriteSampledImage(g_copy_set, 5, g_background.view, vk::ImageLayout::eShaderReadOnlyOptimal);
    WriteSampledImage(g_copy_set, 2, g_depth_copy.view,
                      vk::ImageLayout::eDepthStencilReadOnlyOptimal);
    WriteSampledImage(g_draw_set, 2, depth, vk::ImageLayout::eDepthStencilReadOnlyOptimal);
    const vk::ImageView fog = Fog::ScatteredView();
    if (fog) {
        WriteSampledImage(g_draw_set, 4, fog, vk::ImageLayout::eGeneral);
        WriteSampledImage(g_copy_set, 4, fog, vk::ImageLayout::eGeneral);
        g_fog_ready = true;
    }
    if (g_half) {
        // Half pixel x covers the scene's pixels 2x and 2x + 1.
        const vk::Extent2D half{(extent.width + 1) / 2, (extent.height + 1) / 2};
        g_memory->Destroy(g_half_color);
        g_half_color = g_memory->CreateImage(g_scene_format, half,
                                             vk::ImageUsageFlagBits::eColorAttachment |
                                                 vk::ImageUsageFlagBits::eSampled,
                                             vk::ImageAspectFlagBits::eColor);
        g_memory->Destroy(g_half_depth);
        g_half_depth = g_memory->CreateImage(g_depth_format, half,
                                             vk::ImageUsageFlagBits::eDepthStencilAttachment |
                                                 vk::ImageUsageFlagBits::eSampled |
                                                 vk::ImageUsageFlagBits::eTransferSrc,
                                             vk::ImageAspectFlagBits::eDepth);
        g_memory->Destroy(g_half_depth_copy);
        // The draws read the copy in the depth read-only layout, which only an image with the
        // attachment usage may take.
        g_half_depth_copy = g_memory->CreateImage(
            g_depth_format, half,
            vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                vk::ImageUsageFlagBits::eDepthStencilAttachment,
            vk::ImageAspectFlagBits::eDepth);
        if (!g_half_color.image || !g_half_depth.image || !g_half_depth_copy.image) {
            return false;
        }
        WriteSampledImage(g_half_set, 2, g_half_depth_copy.view,
                          vk::ImageLayout::eDepthStencilReadOnlyOptimal);
        WriteCombinedImage(g_merge_set, g_half_depth.view,
                           vk::ImageLayout::eDepthStencilReadOnlyOptimal);
        WriteCombinedImage(g_merge_before_set, g_half_depth_copy.view,
                           vk::ImageLayout::eDepthStencilReadOnlyOptimal);
        WriteSampledImage(g_half_set, 5, g_background.view,
                          vk::ImageLayout::eShaderReadOnlyOptimal);
        if (fog) {
            WriteSampledImage(g_half_set, 4, fog, vk::ImageLayout::eGeneral);
        }
        WriteCombinedImage(g_downsample_set, depth, vk::ImageLayout::eDepthStencilReadOnlyOptimal);
        WriteCombinedImage(g_composite_set, g_half_color.view,
                           vk::ImageLayout::eShaderReadOnlyOptimal);
    }
    g_depth_ready_frame = g_frames + FramesInFlight;
    // A quarter of the render size, as the game's copy, which its extraction's constants name.
    constexpr u32 CopyScale = 4;
    const vk::Extent2D copy_extent{extent.width / CopyScale, extent.height / CopyScale};
    g_memory->Destroy(g_color_copy);
    g_color_backup_due = false;
    g_color_copy =
        g_memory->CreateImage(vk::Format::eR16G16B16A16Sfloat, copy_extent,
                              vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eStorage |
                                  vk::ImageUsageFlagBits::eTransferDst,
                              vk::ImageAspectFlagBits::eColor);
    if (!g_color_copy_size.buffer) {
        g_color_copy_size = g_memory->CreateBuffer(
            4 * sizeof(float), vk::BufferUsageFlagBits::eStorageBuffer, Placement::Upload);
    }
    if (!g_color_dispatch.buffer) {
        g_color_dispatch = g_memory->CreateBuffer(3 * sizeof(u32),
                                                  vk::BufferUsageFlagBits::eStorageBuffer |
                                                      vk::BufferUsageFlagBits::eIndirectBuffer,
                                                  Placement::Upload);
        if (g_color_dispatch.mapped != nullptr) {
            std::memset(g_color_dispatch.mapped, 0, 3 * sizeof(u32));
        }
    }
    if (!g_color_copy.image || g_color_copy_size.mapped == nullptr ||
        g_color_dispatch.mapped == nullptr) {
        return false;
    }
    // u_f4Size: the copy's size, then the albedo's pixels to each of the copy's.
    const std::array<float, 4> size{static_cast<float>(copy_extent.width),
                                    static_cast<float>(copy_extent.height),
                                    static_cast<float>(extent.width) / copy_extent.width,
                                    static_cast<float>(extent.height) / copy_extent.height};
    std::memcpy(g_color_copy_size.mapped, size.data(), sizeof(size));
    g_color_copy_cleared = false;
    WriteSampledImage(g_compute_color_set, 0, g_color_copy.view, vk::ImageLayout::eGeneral);
    WriteSampledImage(g_color_backup_set, 0, albedo, vk::ImageLayout::eShaderReadOnlyOptimal);
    WriteStorageImage(g_color_backup_set, 2, g_color_copy.view);

    g_memory->Destroy(g_collision);
    g_collision =
        g_memory->CreateImage(vk::Format::eR32Sfloat, CollisionExtent,
                              vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eStorage |
                                  vk::ImageUsageFlagBits::eTransferDst,
                              vk::ImageAspectFlagBits::eColor);
    if (!g_collision_size.buffer) {
        g_collision_size = g_memory->CreateBuffer(
            4 * sizeof(float), vk::BufferUsageFlagBits::eStorageBuffer, Placement::Upload);
    }
    if (!g_collision.image || g_collision_size.mapped == nullptr) {
        return false;
    }
    // u_f4Size: the copy's size, then the depth's pixels to each of the copy's.
    const std::array<float, 4> collision_size{
        static_cast<float>(CollisionExtent.width), static_cast<float>(CollisionExtent.height),
        static_cast<float>(extent.width) / CollisionExtent.width,
        static_cast<float>(extent.height) / CollisionExtent.height};
    std::memcpy(g_collision_size.mapped, collision_size.data(), sizeof(collision_size));
    g_collision_cleared = false;
    WriteSampledImage(g_compute_depth_set, 0, g_collision.view, vk::ImageLayout::eGeneral);
    WriteSampledImage(g_collision_set, 0, depth, vk::ImageLayout::eDepthStencilReadOnlyOptimal);
    WriteStorageImage(g_collision_set, 2, g_collision.view);
    return true;
}

void Choose(bool distortion) {
    g_distortion = distortion;
}

bool DepthReady() {
    return g_frames >= g_depth_ready_frame;
}

void RecordSimulation(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet,
                      u64 address, vk::Buffer buffer, u64 offset, u64 game_frames) {
    g_frames++;
    const Scene::ParticleHeader& frame = header.particles;
    if (!g_ready.load(std::memory_order_acquire) || frame.refused != 0 || frame.objects == 0 ||
        frame.particle_bytes == 0 || frame.object_bytes == 0) {
        return;
    }
    const auto& dl = g_device->dispatch;
    if (!g_depth_copy_ready) {
        g_depth_copy_ready = true;
        PrepareDepthCopy(cmd);
    }
    if (!g_collision_cleared && g_collision.image) {
        // Until the first copy, nothing is there to collide with.
        ClearCollision(cmd);
    }
    if (!g_curves_ready) {
        // The first frame leaves the curve atlas in its only layout, holding the curves a lost
        // device's atlas held.
        g_curves_ready = true;
        const vk::ImageMemoryBarrier2 layout{
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eGeneral,
            .image = g_curves.image,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
        cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &layout}, dl);
        if (g_curve_atlas.empty()) {
            cmd.clearColorImage(
                g_curves.image, vk::ImageLayout::eGeneral,
                vk::ClearColorValue{.float32 = std::array<float, 4>{}},
                vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}, dl);
        } else {
            g_curve_copied_frame = g_frames;
            std::memcpy(g_curve_staging.mapped, g_curve_atlas.data(), g_curve_atlas.size());
            const vk::BufferImageCopy region{
                .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                .imageExtent = {CurveExtent.width, CurveExtent.height, 1},
            };
            cmd.copyBufferToImage(g_curve_staging.buffer, g_curves.image, vk::ImageLayout::eGeneral,
                                  region, dl);
        }
        FullBarrier(cmd);
    }
    if (!g_pool_ready) {
        if (!CreatePool(cmd, frame)) {
            LOG_ERROR(Render_Vulkan, "GR2port particles: no memory for the pool");
            return;
        }
        g_pool_ready = true;
    }
    if (!g_noise_copied) {
        // Past the library's part of the staging buffer: it is read once.
        const u64 at = StagingBytes - NoiseBytes;
        std::memcpy(g_staging.mapped + at, reinterpret_cast<const void*>(frame.noise_source),
                    NoiseBytes);
        cmd.copyBuffer(g_staging.buffer, g_noise.buffer,
                       vk::BufferCopy{.srcOffset = at, .size = NoiseBytes}, dl);
        g_noise_copied = true;
    }
    CopyLibrary(cmd, frame);
    CopyLiveDescriptions(cmd, frame, packet, buffer, offset);
    CopyCurves(cmd);
    FullBarrier(cmd);
    PassTimes::Mark(cmd, PassTimes::Pass::SimCopies);

    const u32 last = g_next;
    const u32 next = 1 - last;
    const u64 effects = address + Scene::ParticleEffectsOffset;
    const u64 owners = address + Scene::ParticleOwnersOffset;
    // The frame's counts, within the pool: a count past it would dispatch work for records no
    // buffer holds.
    const u32 objects = std::min(frame.objects, g_pool_objects);
    const u32 object_groups = Groups(objects);
    const u32 particle_groups = Groups(std::min(frame.particles, g_pool_particles));

    if (game_frames > 1) {
        constexpr u32 records = Scene::MaxParticleEffectBytes / Scene::ParticleEffectBytes;
        const StepPush step{
            .records = effects,
            .count = records,
            .frames = static_cast<float>(game_frames),
        };
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_step_pipeline.pipeline, dl);
        cmd.pushConstants(g_step_pipeline.layout, vk::ShaderStageFlagBits::eCompute, 0,
                          sizeof(step), &step, dl);
        cmd.dispatch(Groups(records), 1, 1, dl);
        FullBarrier(cmd);
    }

    // The list starts empty, its dispatch at no groups.
    constexpr std::array<u32, ActiveListWord> empty{0, 0, 1, 1};
    cmd.updateBuffer(g_active.buffer, 0, sizeof(empty), empty.data(), dl);
    FullBarrier(cmd);
    const ActivePush list{
        .owners = owners,
        .emitters = g_objects[last].address,
        .descriptions = g_description.address,
        .steps = g_steps.address,
        .active = g_active.address,
        .objects = objects,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_active_pipeline.pipeline, dl);
    cmd.pushConstants(g_active_pipeline.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(list),
                      &list, dl);
    cmd.dispatch(object_groups, 1, 1, dl);
    FullBarrier(cmd);
    const UpdatePush update{
        .emitter_in = g_objects[last].address,
        .effect_in = effects,
        .owner_in = owners,
        .description = g_description.address,
        .emitter_out = g_objects[next].address,
        .active = g_active.address,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_update.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_update.layout, 0, g_compute_curve_set,
                           {}, dl);
    cmd.pushConstants(g_update.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(update),
                      &update, dl);
    cmd.dispatchIndirect(g_active.buffer, sizeof(u32), dl);
    FullBarrier(cmd);
    PassTimes::Mark(cmd, PassTimes::Pass::SimUpdate);

    const u64 clear_out = g_particles[next].address;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_clear.pipeline, dl);
    cmd.pushConstants(g_clear.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(clear_out),
                      &clear_out, dl);
    cmd.dispatch(particle_groups, 1, 1, dl);
    FullBarrier(cmd);
    PassTimes::Mark(cmd, PassTimes::Pass::SimClear);

    const MovePush move{
        .particle_in = g_particles[last].address,
        .emitter_in = g_objects[next].address,
        .effect_in = effects,
        .description = g_description.address,
        .particle_out = g_particles[next].address,
        .per_scene = address + Scene::ParticleSceneOffset,
        .noise = g_noise.address,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_move.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_move.layout, 0, g_compute_depth_set,
                           {}, dl);
    cmd.pushConstants(g_move.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(move), &move, dl);
    if (g_frames >= g_depth_ready_frame) {
        cmd.dispatch(particle_groups, 1, 1, dl);
    }
    FullBarrier(cmd);
    PassTimes::Mark(cmd, PassTimes::Pass::SimMove);

    const SpawnPush spawn{
        .effect_in = effects,
        .description = g_description.address,
        .particle_out = g_particles[next].address,
        .emitter_out = g_objects[next].address,
        .active = g_active.address,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_spawn.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_spawn.layout, 0, g_compute_curve_set,
                           {}, dl);
    cmd.pushConstants(g_spawn.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(spawn), &spawn,
                      dl);
    cmd.dispatchIndirect(g_active.buffer, sizeof(u32), dl);
    FullBarrier(cmd);
    PassTimes::Mark(cmd, PassTimes::Pass::SimSpawn);
    DeviceLost::Mark(*g_device, cmd, DeviceLost::Pass::MeshSampling);
    RecordSamples(cmd, header, packet, address, next);
    g_next = next;
    CheckAlive(cmd, frame, g_particles[next]);
}

void RecordCompaction(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet,
                      const SceneRing::Commands& packet_commands, u64 address) {
    const Scene::ParticleHeader& frame = header.particles;
    if (!g_ready.load(std::memory_order_acquire) || !g_pool_ready ||
        frame.surface_runs + frame.shadow_runs == 0) {
        return;
    }
    const auto& dl = g_device->dispatch;
    static std::vector<Scene::ParticleRun> runs;
    CopyRuns(header, packet, runs);
    const Scene::Command* const commands = packet_commands.particles.data();
    static std::vector<CompactJob> jobs;
    static std::vector<CompactRef> refs;
    static std::vector<u32> job_of;
    jobs.clear();
    job_of.assign(header.room.particle_draws, ~0u);
    // A job a draw, whose commands, the draw's submeshes, all draw its instances from 0; the live
    // words start with a word a draw.
    u32 words = header.room.particle_draws;
    const auto each_command = [&](auto&& visit) {
        for (u32 r = 0; r < frame.runs; r++) {
            const Scene::ParticleRun& run = runs[r];
            if (!Compacted(run) || run.indexed == 0) {
                continue;
            }
            for (u32 i = run.first; i < run.first + run.count; i++) {
                visit(run, i);
            }
        }
    };
    each_command([&](const Scene::ParticleRun& run, u32 i) {
        const u32 draw = commands[i].first_instance >> Scene::ParticleDrawShift;
        if (job_of[draw] == ~0u) {
            job_of[draw] = static_cast<u32>(jobs.size());
            const bool listed = run.mode >= Scene::ParticleShadowMode &&
                                static_cast<Scene::ParticleShadowProgram>(run.pipeline) ==
                                    Scene::ParticleShadowProgram::Surface;
            jobs.push_back({.draw = draw,
                            .listed = listed ? 1u : 0u,
                            .instances = commands[i].instance_count,
                            .setups = run.mode == Scene::ParticleSurfaceMode ? 1u : 0u});
        }
        jobs[job_of[draw]].refs++;
    });
    // The G-buffer's draws' lists first: only their words have set-ups.
    u32 setup_words = 0;
    for (const bool stored : {true, false}) {
        for (CompactJob& job : jobs) {
            if ((job.setups != 0) == stored) {
                job.list = words;
                words += job.instances;
            }
        }
        if (stored) {
            setup_words = words;
        }
    }
    u32 ref_count = 0;
    for (CompactJob& job : jobs) {
        job.first_ref = ref_count;
        ref_count += job.refs;
        job.refs = 0;
    }
    refs.resize(ref_count);
    each_command([&](const Scene::ParticleRun&, u32 i) {
        CompactJob& job = jobs[job_of[commands[i].first_instance >> Scene::ParticleDrawShift]];
        refs[job.first_ref + job.refs++] = {.command = i,
                                            .index_count = commands[i].index_count,
                                            .first_index = commands[i].first_index};
    });
    Compaction& compaction = g_compactions[g_frames % FramesInFlight];
    const u64 job_bytes = jobs.size() * sizeof(CompactJob);
    if (jobs.empty() ||
        !Hold(compaction.jobs, job_bytes + refs.size() * sizeof(CompactRef),
              vk::BufferUsageFlagBits::eStorageBuffer, Placement::Upload) ||
        !Hold(compaction.live, (u64{words} + MergedSlotRoom) * sizeof(u32),
              vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device) ||
        !Hold(compaction.setups, u64{setup_words} * SetupBytes,
              vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device) ||
        !Hold(compaction.commands, u64{header.room.particle_draws} * sizeof(Scene::Command),
              vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndirectBuffer,
              Placement::Device)) {
        return;
    }
    for (CompactJob& job : jobs) {
        if (job.setups != 0) {
            job.setups = compaction.setups.address;
        }
    }
    std::memcpy(compaction.jobs.mapped, jobs.data(), job_bytes);
    std::memcpy(compaction.jobs.mapped + job_bytes, refs.data(), refs.size() * sizeof(CompactRef));
    // The simulation wrote the particles.
    const vk::MemoryBarrier2 simulated{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderStorageRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &simulated}, dl);
    const CompactPush push{
        .draw = MakePush(header.room, address),
        .jobs = compaction.jobs.address,
        .commands = compaction.commands.address,
    };
    const std::array sets{Textures::Set(), g_compute_curve_set};
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_compact.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_compact.layout, 0, sets, {}, dl);
    cmd.pushConstants(g_compact.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push), &push,
                      dl);
    cmd.dispatch(static_cast<u32>(jobs.size()), 1, 1, dl);
    // The debris runs, each merged into one draw: the G-buffer's, then the cascades', which take
    // the room the G-buffer's leave.
    static std::vector<MergeRun> merge_runs;
    static std::vector<MergeRun> cascade_runs;
    merge_runs.clear();
    cascade_runs.clear();
    for (u32 r = 0; r < frame.runs; r++) {
        if (Compacted(runs[r]) && runs[r].indexed != 0) {
            (runs[r].mode == Scene::ParticleSurfaceMode ? merge_runs : cascade_runs)
                .push_back({.first = runs[r].first, .count = runs[r].count, .run = r});
        }
    }
    const u32 surface_runs = static_cast<u32>(merge_runs.size());
    merge_runs.insert(merge_runs.end(), cascade_runs.begin(), cascade_runs.end());
    const bool merging =
        !merge_runs.empty() &&
        Hold(compaction.merge_runs, merge_runs.size() * sizeof(MergeRun),
             vk::BufferUsageFlagBits::eStorageBuffer, Placement::Upload) &&
        Hold(compaction.merged, u64{frame.runs} * sizeof(Scene::Command),
             vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndirectBuffer,
             Placement::Device) &&
        Hold(compaction.merge_taken, 2 * sizeof(u32),
             vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
             Placement::Device) &&
        Hold(compaction.indices, u64{MergedIndexRoom} * sizeof(u32),
             vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndexBuffer,
             Placement::Device);
    if (merging) {
        std::memcpy(compaction.merge_runs.mapped, merge_runs.data(),
                    merge_runs.size() * sizeof(MergeRun));
        cmd.fillBuffer(compaction.merge_taken.buffer, 0, 2 * sizeof(u32), 0, dl);
        const vk::MemoryBarrier2 to_merge{
            .srcStageMask =
                vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eClear,
            .srcAccessMask =
                vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
            .dstAccessMask =
                vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite,
        };
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_merge}, dl);
        MergePush merge{
            .runs = compaction.merge_runs.address,
            .commands = compaction.commands.address,
            .merged = compaction.merged.address,
            .taken = compaction.merge_taken.address,
            .live = compaction.live.address,
            .indices = compaction.indices.address,
            .mesh_indices = Meshes::IndexAddress(),
            .slot_start = words,
            .index_room = MergedIndexRoom,
            .slot_room = MergedSlotRoom,
        };
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_merge.pipeline, dl);
        const u32 run_counts[2]{surface_runs, static_cast<u32>(merge_runs.size()) - surface_runs};
        for (u32 part = 0; part < 2; part++) {
            if (run_counts[part] == 0) {
                continue;
            }
            if (part != 0) {
                // The G-buffer's runs took their room.
                cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &to_merge}, dl);
                merge.runs += u64{surface_runs} * sizeof(MergeRun);
            }
            cmd.pushConstants(g_merge.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(merge),
                              &merge, dl);
            cmd.dispatch(run_counts[part], 1, 1, dl);
        }
        g_merged_frame = g_frames;
    }
    const vk::MemoryBarrier2 compacted{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eDrawIndirect |
                        vk::PipelineStageFlagBits2::eIndexInput |
                        vk::PipelineStageFlagBits2::eVertexShader,
        .dstAccessMask = vk::AccessFlagBits2::eIndirectCommandRead |
                         vk::AccessFlagBits2::eIndexRead | vk::AccessFlagBits2::eShaderStorageRead,
    };
    cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &compacted}, dl);
    g_compacted_frame = g_frames;
}

void RecordCollision(vk::CommandBuffer cmd, const Image& depth) {
    if (!g_ready.load(std::memory_order_acquire) || !g_collision.image) {
        return;
    }
    const auto& dl = g_device->dispatch;
    if (!g_collision_cleared) {
        ClearCollision(cmd);
    }
    constexpr auto Tests = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                           vk::PipelineStageFlagBits2::eLateFragmentTests;
    const auto depth_barrier = [&](vk::ImageLayout from, vk::ImageLayout to,
                                   vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                                   vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
        const vk::ImageMemoryBarrier2 barrier{
            .srcStageMask = src_stage,
            .srcAccessMask = src_access,
            .dstStageMask = dst_stage,
            .dstAccessMask = dst_access,
            .oldLayout = from,
            .newLayout = to,
            .image = depth.image,
            .subresourceRange = DepthRange,
        };
        cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier}, dl);
    };
    depth_barrier(vk::ImageLayout::eDepthStencilAttachmentOptimal,
                  vk::ImageLayout::eDepthStencilReadOnlyOptimal, Tests,
                  vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                  vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderSampledRead);
    // The last frame's move program read the copy.
    FullBarrier(cmd);
    // The game's program runs groups of 10 by 10 pixels. Larger groups copy the same pixels in
    // less time: a group has a cost of its own.
    constexpr u32 GroupPixels = 32;
    const u64 size = g_collision_size.address;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_collision_backup.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_collision_backup.layout, 0,
                           g_collision_set, {}, dl);
    cmd.pushConstants(g_collision_backup.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(size),
                      &size, dl);
    cmd.dispatch((CollisionExtent.width + GroupPixels - 1) / GroupPixels,
                 (CollisionExtent.height + GroupPixels - 1) / GroupPixels, 1, dl);
    depth_barrier(vk::ImageLayout::eDepthStencilReadOnlyOptimal,
                  vk::ImageLayout::eDepthStencilAttachmentOptimal,
                  vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eNone, Tests,
                  vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                      vk::AccessFlagBits2::eDepthStencilAttachmentWrite);
    FullBarrier(cmd);
}

void RecordEmitterColors(vk::CommandBuffer cmd, const Scene::Header& header, u64 address) {
    const Scene::ParticleHeader& frame = header.particles;
    if (!g_ready.load(std::memory_order_acquire) || !g_pool_ready || frame.objects == 0 ||
        !g_color_copy.image) {
        return;
    }
    const auto& dl = g_device->dispatch;
    if (!g_color_copy_cleared) {
        // Until the first copy, emitters stay white.
        g_color_copy_cleared = true;
        const vk::ImageMemoryBarrier2 layout{
            .dstStageMask = vk::PipelineStageFlagBits2::eClear,
            .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eGeneral,
            .image = g_color_copy.image,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
        cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &layout}, dl);
        cmd.clearColorImage(g_color_copy.image, vk::ImageLayout::eGeneral,
                            vk::ClearColorValue{.float32 = std::array<float, 4>{1, 1, 1, 1}},
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
                            dl);
    }
    FullBarrier(cmd);
    const EmitterColorPush colors{
        .emitter_in = g_objects[g_next].address,
        .description = g_description.address,
        .color_out = g_colors.address,
        .per_scene = address + Scene::ParticleColorSceneOffset,
        .active = g_active.address,
    };
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_emitter_color.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_emitter_color.layout, 0,
                           g_compute_color_set, {}, dl);
    cmd.pushConstants(g_emitter_color.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(colors),
                      &colors, dl);
    cmd.dispatchIndirect(g_active.buffer, sizeof(u32), dl);
    FullBarrier(cmd);
    g_color_backup_due = true;
}

void RecordColorBackup(vk::CommandBuffer cmd, const Scene::Header& header, bool drawn) {
    if (!g_color_backup_due) {
        return;
    }
    g_color_backup_due = false;
    const auto& dl = g_device->dispatch;
    constexpr u32 CopyGroupPixels = 8;
    const std::array<u32, 3> groups{
        (g_color_copy.extent.width + CopyGroupPixels - 1) / CopyGroupPixels,
        (g_color_copy.extent.height + CopyGroupPixels - 1) / CopyGroupPixels, 1};
    // The frame's RecordEmitterColors reads the copy for the objects the probe finds. A frame
    // without it leaves the copy to a later frame's.
    const bool probed = drawn && header.particles.objects != 0;
    if (probed) {
        const ColorProbePush probe{
            .colors = {.emitter_in = g_objects[g_next].address,
                       .description = g_description.address,
                       .active = g_active.address},
            .dispatch = g_color_dispatch.address,
            .groups = {groups[0], groups[1]},
        };
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_color_probe.pipeline, dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_color_probe.layout, 0,
                               g_compute_color_set, {}, dl);
        cmd.pushConstants(g_color_probe.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(probe),
                          &probe, dl);
        cmd.dispatchIndirect(g_active.buffer, sizeof(u32), dl);
        FullBarrier(cmd);
    }
    const std::array<u64, 2> push{g_color_copy_size.address, g_color_dispatch.address};
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_color_backup.pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_color_backup.layout, 0,
                           g_color_backup_set, {}, dl);
    cmd.pushConstants(g_color_backup.layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(push),
                      push.data(), dl);
    if (probed) {
        cmd.dispatchIndirect(g_color_dispatch.buffer, 0, dl);
    } else {
        cmd.dispatch(groups[0], groups[1], groups[2], dl);
    }
    FullBarrier(cmd);
}

void RecordSelfTranslucent(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet,
                           u64 address, vk::Buffer buffer, u64 offset) {
    const Scene::ParticleHeader& frame = header.particles;
    if (!g_ready.load(std::memory_order_acquire) || !g_pool_ready || frame.runs == 0 ||
        g_frames < g_depth_ready_frame) {
        return;
    }
    const auto& dl = g_device->dispatch;
    const DrawPush push = MakePush(header.room, address);
    static std::vector<Scene::ParticleRun> runs;
    CopyRuns(header, packet, runs);
    u32 bound = ~0u;
    for (u32 pass = 0; pass < Scene::SelfTranslucentLists; pass++) {
        cmd.setStencilReference(vk::StencilFaceFlagBits::eFrontAndBack, pass + 1, dl);
        for (u32 i = 0; i < frame.runs; i++) {
            const Scene::ParticleRun& run = runs[i];
            if (run.mode != SelfTranslucentFirstMode + pass ||
                run.pipeline >= SelfTranslucentPrograms) {
                continue;
            }
            const u32 inside = run.pipeline * 2 + run.tested;
            if (inside != bound) {
                bound = inside;
                const Pipeline& pipeline = g_self_translucent[inside];
                const std::array sets{Textures::Set(), g_draw_set};
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0, sets,
                                       {}, dl);
                cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0,
                                  sizeof(push), &push, dl);
            }
            cmd.drawIndirect(buffer,
                             offset + Scene::ParticleCommandsOffset(header.room) +
                                 run.first * sizeof(Scene::VertexCommand),
                             run.count, sizeof(Scene::VertexCommand), dl);
        }
    }
}

void RecordShadows(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet,
                   u64 address, vk::Buffer buffer, u64 offset, u32 cascade) {
    const Scene::ParticleHeader& frame = header.particles;
    if (!g_ready.load(std::memory_order_acquire) || !g_pool_ready || !g_depth_copy_ready ||
        frame.shadow_runs == 0) {
        return;
    }
    DrawOwnRuns(cmd, header, packet, address, buffer, offset, Scene::ParticleShadowMode + cascade,
                g_shadow_pipelines);
}

bool HasSurfaces(const Scene::Header& header) {
    return g_ready.load(std::memory_order_acquire) && g_pool_ready && g_depth_copy_ready &&
           header.particles.surface_runs != 0;
}

void RecordSurfaces(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet,
                    u64 address, vk::Buffer buffer, u64 offset) {
    const Scene::ParticleHeader& frame = header.particles;
    if (!g_ready.load(std::memory_order_acquire) || !g_pool_ready || !g_depth_copy_ready ||
        frame.surface_runs == 0) {
        return;
    }
    DrawOwnRuns(cmd, header, packet, address, buffer, offset, Scene::ParticleSurfaceMode,
                g_surface_pipelines);
}

bool HasDraws(const Scene::Header& header, const u8* packet, Group group) {
    const Scene::ParticleHeader& frame = header.particles;
    static std::vector<Scene::ParticleRun> runs;
    CopyRuns(header, packet, runs);
    const Modes modes = ModesOf(group);
    return std::any_of(runs.begin(), runs.begin() + frame.runs,
                       [&](const Scene::ParticleRun& run) { return Holds(modes, run.mode); });
}

void RecordDraws(vk::CommandBuffer cmd, const Scene::Header& header, const u8* packet, u64 address,
                 vk::Buffer buffer, u64 offset, vk::ImageView scene, const Image& depth,
                 vk::Extent2D extent, Group group) {
    const Scene::ParticleHeader& frame = header.particles;
    if (!g_ready.load(std::memory_order_acquire) || !g_pool_ready || !g_depth_copy_ready ||
        frame.runs == frame.shadow_runs + frame.surface_runs) {
        return;
    }
    const auto& dl = g_device->dispatch;
    bool begun = false;
    const DrawPush push = MakePush(header.room, address);
    static std::vector<Scene::ParticleRun> runs;
    CopyRuns(header, packet, runs);
    const Modes modes = ModesOf(group);
    const auto is_forward = [&modes](u32 mode) { return Holds(modes, mode); };
    // A draw that writes the depth needs the programs to read a copy of it.
    const bool writes_depth =
        std::any_of(runs.begin(), runs.begin() + frame.runs, [&](const Scene::ParticleRun& run) {
            return run.write != 0 && run.tested != 0 && is_forward(run.mode);
        });
    if (writes_depth) {
        CopyDepth(cmd, depth, extent);
    }
    const vk::DescriptorSet set = writes_depth ? g_copy_set : g_draw_set;
    u32 bound = ~0u;
    // At half size, the draws go to the half target, which is blended over the scene before the
    // scene's copy and at the end, keeping the order; the depth they write moves into the scene's.
    const bool half = g_half && group == Group::AfterFog;
    bool half_begun = false;
    bool half_wrote = false;
    // The half depth is made before the first half draw, and again after a draw at full size writes
    // the depth.
    bool half_depth_stale = true;
    const auto composite_half = [&] {
        if (half_begun) {
            cmd.endRendering(dl);
            half_begun = false;
            CompositeHalf(cmd, scene, extent);
            bound = ~0u;
        }
    };
    const auto draw_run = [&](const Scene::ParticleRun& run) {
        const u32 program = run.pipeline % ProgramCount;
        if (program >= FogFirstProgram && program < FogEndProgram && !g_fog_ready) {
            return;
        }
        const bool depth_write = run.write != 0 && run.tested != 0;
        const bool to_half = half;
        half_wrote = half_wrote || (to_half && depth_write);
        if (to_half && !half_begun) {
            if (begun) {
                cmd.endRendering(dl);
                begun = false;
            }
            if (half_depth_stale) {
                half_depth_stale = false;
                DownsampleDepth(cmd, depth, writes_depth);
            }
            half_begun = true;
            BeginHalf(cmd, extent);
            bound = ~0u;
        }
        // The half target's composite is the first draw of the rendering at full size after it.
        const bool composite = !to_half && half_begun;
        if (composite) {
            cmd.endRendering(dl);
            half_begun = false;
        }
        if (!to_half) {
            half_depth_stale = half_depth_stale || depth_write;
        }
        if (!to_half && !begun) {
            begun = true;
            const vk::MemoryBarrier2 colors{
                .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
                .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentRead |
                                 vk::AccessFlagBits2::eColorAttachmentWrite,
            };
            const vk::ImageMemoryBarrier2 to_read = HalfColorToRead();
            cmd.pipelineBarrier2({.memoryBarrierCount = 1,
                                  .pMemoryBarriers = &colors,
                                  .imageMemoryBarrierCount = composite ? 1u : 0u,
                                  .pImageMemoryBarriers = &to_read},
                                 dl);
            const vk::RenderingAttachmentInfo color{
                .imageView = scene,
                .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                .loadOp = vk::AttachmentLoadOp::eLoad,
                .storeOp = vk::AttachmentStoreOp::eStore,
            };
            const vk::RenderingAttachmentInfo depth_attachment{
                .imageView = depth.view,
                .imageLayout = writes_depth ? vk::ImageLayout::eDepthStencilAttachmentOptimal
                                            : vk::ImageLayout::eDepthStencilReadOnlyOptimal,
                .loadOp = vk::AttachmentLoadOp::eLoad,
                .storeOp =
                    writes_depth ? vk::AttachmentStoreOp::eStore : vk::AttachmentStoreOp::eNone,
            };
            cmd.beginRendering({.renderArea = {{0, 0}, extent},
                                .layerCount = 1,
                                .colorAttachmentCount = 1,
                                .pColorAttachments = &color,
                                .pDepthAttachment = &depth_attachment},
                               dl);
            if (composite) {
                DrawHalfPass(cmd, g_half_composite_in_draws, g_composite_set, HalfComposite,
                             extent);
                bound = ~0u;
            }
            // A negative height keeps the game's y-up clip space.
            const vk::Viewport viewport = Upscaler::SceneViewport(extent);
            cmd.setViewport(0, viewport, dl);
            cmd.setScissor(0, vk::Rect2D{{0, 0}, extent}, dl);
            cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
        }
        const bool effect = run.pipeline == Scene::ParticleEffectPipeline;
        const bool opaque = run.mode == OpaqueMode && (effect || program < OpaquePrograms);
        // Pass 1's pipelines take keys after all the others, and the half target's after those.
        constexpr u32 Keys = Scene::ParticleEffectPipeline + 1;
        const u32 key = run.pipeline + (opaque ? Keys : 0) + (to_half ? 2 * Keys : 0);
        if (key != bound) {
            bound = key;
            const Pipeline& pipeline =
                effect    ? (opaque    ? g_effect_opaque
                             : to_half ? g_half_effect
                                       : g_effect)
                : opaque  ? g_opaque[run.pipeline / ProgramCount * OpaquePrograms + program]
                : to_half ? g_half_draws[run.pipeline]
                          : g_draws[run.pipeline];
            const std::array sets{Textures::Set(), to_half ? g_half_set : set};
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.pipeline, dl);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.layout, 0, sets, {},
                                   dl);
            cmd.pushConstants(pipeline.layout, vk::ShaderStageFlagBits::eAllGraphics, 0,
                              sizeof(push), &push, dl);
        }
        SetRunState(cmd, run, writes_depth);
        DrawRun(cmd, header.room, run, buffer, offset);
    };
    const auto drawn = [](u32 mode) { return g_distortion || (mode != 12 && mode != 16); };
    const auto draw_modes = [&](std::span<const u32> modes) {
        for (const u32 mode : modes) {
            if (!drawn(mode)) {
                continue;
            }
            for (u32 i = 0; i < frame.runs; i++) {
                if (runs[i].mode == mode) {
                    draw_run(runs[i]);
                }
            }
        }
    };
    draw_modes(modes.before_copy);
    const bool reads_copy =
        std::any_of(runs.begin(), runs.begin() + frame.runs, [&](const auto& run) {
            return drawn(run.mode) && std::find(modes.of_copy.begin(), modes.of_copy.end(),
                                                run.mode) != modes.of_copy.end();
        });
    if (reads_copy) {
        if (begun) {
            cmd.endRendering(dl);
            begun = false;
        }
        composite_half();
        CopyScene(cmd, extent);
    }
    draw_modes(modes.of_copy);
    draw_modes(modes.after_copy);
    if (begun) {
        cmd.endRendering(dl);
    }
    composite_half();
    if (half_wrote) {
        MergeHalfDepth(cmd, depth, extent);
    }
    if (writes_depth) {
        constexpr auto Tests = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                               vk::PipelineStageFlagBits2::eLateFragmentTests;
        const vk::ImageMemoryBarrier2 to_read{
            .srcStageMask = Tests,
            .srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
            .dstStageMask = Tests | vk::PipelineStageFlagBits2::eFragmentShader,
            .dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                             vk::AccessFlagBits2::eShaderSampledRead,
            .oldLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .newLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
            .image = depth.image,
            .subresourceRange = DepthRange,
        };
        cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &to_read}, dl);
    }
}

} // namespace Gr2Port::Particles

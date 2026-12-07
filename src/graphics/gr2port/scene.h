// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>

#include "common/types.h"

// The layout of a frame's scene packet in the scene ring; shaders/scene.glsl mirrors it.
namespace Gr2Port::Scene {

/// What a packet has room for: draws, shadow casters, world draws with a material, world draws of
/// four mixed layers, bone palette rows (three a bone, of a 3x4 matrix), character draws with their
/// decals, and the records, commands and bytes of the blocks below. blended_vertices and
/// contour_triangles size the renderer's buffers that the packet's jobs and outlines write. A
/// packet's room is its slot's, which grows when a frame wants more (SceneRing).
struct Room {
    u32 draws;
    u32 casters;
    u32 materials;
    u32 layer_materials;
    u32 palette_rows;
    u32 characters;
    u32 skin_jobs;
    u32 blend_jobs;
    u32 blended_vertices;
    u32 soft_body_jobs;
    u32 contours;
    u32 contour_triangles;
    u32 leaves;
    u32 grass;
    u32 branch_jobs;
    u32 branches;
    u32 glass_materials;
    u32 dynamic_textures;
    u32 effect_draws;
    u32 water_draws;
    u32 metaballs;
    u32 enemy_draws;
    u32 character_glass_draws;
    u32 particle_draws;
    u32 particle_samples;
    u32 particle_palette_bytes;
    u32 ui_draws;
    u32 ui_runs;
    u32 ui_dynamic_textures;
    u32 ui_data_bytes;
};
/// Each count of a room.
inline constexpr std::array RoomCounts{
    &Room::draws,
    &Room::casters,
    &Room::materials,
    &Room::layer_materials,
    &Room::palette_rows,
    &Room::characters,
    &Room::skin_jobs,
    &Room::blend_jobs,
    &Room::blended_vertices,
    &Room::soft_body_jobs,
    &Room::contours,
    &Room::contour_triangles,
    &Room::leaves,
    &Room::grass,
    &Room::branch_jobs,
    &Room::branches,
    &Room::glass_materials,
    &Room::dynamic_textures,
    &Room::effect_draws,
    &Room::water_draws,
    &Room::metaballs,
    &Room::enemy_draws,
    &Room::character_glass_draws,
    &Room::particle_draws,
    &Room::particle_samples,
    &Room::particle_palette_bytes,
    &Room::ui_draws,
    &Room::ui_runs,
    &Room::ui_dynamic_textures,
    &Room::ui_data_bytes,
};
static_assert(RoomCounts.size() * sizeof(u32) == sizeof(Room));
/// The most draws and casters a room holds: MergedDraws keeps a draw's or a caster's record in an
/// index's upper 16 bits.
inline constexpr u32 MaxRecords = 1u << 16;
/// The room the slots start with, which holds a frame of Jirga Para Lhao at the game's own
/// settings (about 3000 draws). A frame with more items grows it.
inline constexpr Room StartRoom{
    .draws = 4096,
    .casters = 4096,
    .materials = 4096,
    .layer_materials = 1024,
    .palette_rows = 1u << 16,
    .characters = 1024,
    .skin_jobs = 256,
    .blend_jobs = 512,
    .blended_vertices = 1u << 19,
    .soft_body_jobs = 1024,
    .contours = 512,
    .contour_triangles = 1u << 20,
    .leaves = 2048,
    .grass = 256,
    .branch_jobs = 512,
    .branches = 512,
    .glass_materials = 1024,
    .dynamic_textures = 16,
    .effect_draws = 256,
    .water_draws = 32,
    .metaballs = 256,
    .enemy_draws = 128,
    .character_glass_draws = 32,
    .particle_draws = 1024,
    .particle_samples = 64,
    .particle_palette_bytes = 256 * 1024,
    .ui_draws = 4096,
    .ui_runs = 1024,
    .ui_dynamic_textures = 64,
    .ui_data_bytes = 4u << 20,
};
/// The commands of a cascade's caster commands: one per caster, and as many more for the casters
/// drawn as several runs of their indices.
inline u32 CasterCommands(const Room& room) {
    return 2 * room.casters;
}
inline constexpr u32 Cascades = 3;
/// The view-projections of each cascade: the plain one, and two that push casters along the light
/// (item flags 0x10 and 0x20).
inline constexpr u32 CasterTables = 3;
/// The command lists of each cascade: opaque casters that cull back faces and that cull nothing,
/// then alpha-tested casters in the same order.
inline constexpr u32 CasterLists = 4;
/// The game's item categories.
inline constexpr u32 ItemCategories = 37;
/// The effector spheres the game's view holds, as many as it makes room for (FUN_01421f60).
inline constexpr u32 MaxSpheres = 256;
/// The vertices whose clip positions each half of the renderer's clip history holds at first; it
/// grows when a frame wants more (Velocity).
inline constexpr u32 ClipHistoryVertices = 1u << 20;
/// The spheres that shade the world's ambient light, more than the 2 the game's view holds.
inline constexpr u32 MaxOccluders = 64;
/// The blades of all grass instances, the limit of the game's kernel.
inline constexpr u32 MaxBlades = 131072;
/// A blade in the renderer's buffer: root, fade, tip, instance. See shaders/scene.glsl.
inline constexpr u32 BladeBytes = 32;
/// Decals of the world per packet, the game's limit.
inline constexpr u32 MaxWorldDecals = 1024;
/// SelfTranslucent's stencil values, one draw list and one particle pass each.
inline constexpr u32 SelfTranslucentLists = 3;
inline constexpr u64 ParticleEffectBytes = 0xc0;
inline constexpr u64 ParticleObjectBytes = 0x80;
inline constexpr u64 ParticleBytes = 0x40;
/// The game's tables of effects and of their emitters' owners: as many as its simulation makes.
inline constexpr u64 MaxParticleEffectBytes = 0x600 * ParticleEffectBytes;
inline constexpr u32 MaxParticleOwners = 0x18000;
/// The records of the GPU particle pools the game makes. Particles makes the pools at least this
/// large, draws and dispatches stay within them, and shaders/particle_pools.glsl reads up to them.
inline constexpr u32 ParticlePoolParticles = 163840;
inline constexpr u32 ParticlePoolObjects = 98304;
/// Descriptions the game rewrites each frame, at most, and the bytes of one.
inline constexpr u32 MaxParticleLiveDescriptions = 0x40;
inline constexpr u64 ParticleDescriptionBytes = 0x100;
/// The words of the move program's constants, and which one holds the pool's size.
inline constexpr u32 ParticleSceneWords = 72;
inline constexpr u32 ParticlePoolWord = 46;
/// A draw's first_instance holds its index above this bit, and the game's instance below it.
inline constexpr u32 ParticleDrawShift = 20;
/// The game's sorted lists of G2_EF_Main draws.
inline constexpr u32 EffectLists = 7;
/// The pipelines of opaque/G2_EN draws: the body's, unskinned and skinned, the boss body's, the
/// same, the core's, the same, then the core's in SelfTranslucent (category 35), the same, then the
/// core's alpha pass after the sky (G_BG_ENCore, category 34), the same.
inline constexpr u32 EnemyLists = 10;
inline constexpr u32 EnemyCoreLists = 4;
inline constexpr u32 EnemySelfTranslucentLists = 6;
inline constexpr u32 EnemyAlphaLists = 8;
/// The bit of a G_CH_Glass draw's state (category 12) that marks a skinned one; the bits below hold
/// its blend mode.
inline constexpr u32 CharacterGlassSkinned = 8;
/// The game's limit on a view's point lights.
inline constexpr u32 MaxPointLights = 1024;
/// LightCompute's grid of the view: 60 columns, 36 rows and 8 depth slices, 48 light indices to a
/// cell, the last after the cell's lights being ~0.
inline constexpr u32 LightGridColumns = 60;
inline constexpr u32 LightGridRows = 36;
inline constexpr u32 LightGridSlices = 8;
inline constexpr u32 LightsPerCell = 48;
/// The effector grid: 6 x 6 x 10 cells of the view, each listing up to 127 spheres and an end
/// marker.
inline constexpr u32 GridCells = 360;
inline constexpr u32 GridEntries = 128;
/// The game's targets of the screen drawing that the renderer keeps an image for, at most.
inline constexpr u32 MaxUiTargets = 32;
/// The inputs of the screen drawing's vertex programs, at most.
inline constexpr u32 UiAttributes = 6;
/// The texture handles of the targets: the last MaxUiTargets of the texture array.
inline constexpr u32 UiTargetHandles = (1u << 15) - MaxUiTargets;
/// The texture handles of the emulator's ImGui textures: the MaxImGuiTextures below the targets'.
inline constexpr u32 MaxImGuiTextures = 256;
inline constexpr u32 ImGuiHandles = UiTargetHandles - MaxImGuiTextures;
/// The texture handle of the copy of the picture that the photo filter's view reads: the one
/// below the ImGui textures'.
inline constexpr u32 UiCopyHandle = ImGuiHandles - 1;
/// The texture handle of frame generation's picture, which the window's present draws: the one
/// below the picture's copy.
inline constexpr u32 GeneratedHandle = UiCopyHandle - 1;
/// The texture handles of the world's picture at the render size, and of that picture as a larger
/// back buffer took it before the screen drawing, which the window's present reads: the two below
/// frame generation's picture.
inline constexpr u32 UiWorldHandle = GeneratedHandle - 1;
inline constexpr u32 UiStretchedHandle = UiWorldHandle - 1;
/// The game's primitive types of the screen drawing: triangle lists and strips.
inline constexpr u32 UiPrimitiveList = 4;
inline constexpr u32 UiPrimitiveStrip = 6;

/// Why the capture does not run a SoftBody record.
enum class SoftBodyDrop : u32 {
    /// The shape's mesh is not uploaded.
    Mesh,
    /// The instance's copy is not ready.
    Copy,
    /// The record's fields are not the shape's cloth data.
    Record,
    /// The game's constants do not fit the mesh.
    Constants,
    /// The packet has no room for more jobs.
    JobCap,
    Count,
};

/// The command lists of a frame's draws.
enum class DrawList : u32 {
    /// World draws without alpha test, that cull back faces and that cull nothing.
    OpaqueCulled,
    Opaque,
    /// Alpha-tested world draws, that cull back faces and that cull nothing.
    AlphaCulled,
    Alpha,
    /// Character draws.
    Character,
    /// G2_CH_Interior draws. world_view holds their world matrix. material names a Character whose
    /// pixel_constants start with the game's 44 words, with their cube maps in normal_map and
    /// reflection and a bend_bias of 0.
    Interior,
    /// opaque/Lambert draws. Both matrices hold the game's WorldViewProj. material names a
    /// Character whose pixel_constants hold the game's 8 pixel constant words, then the three
    /// ShadowProj of its vertex constants.
    Lambert,
    /// opaque/G2_BG_Vision draws, the screens of televisions. texture is the screen and
    /// texcoord_transform flips v. material names a Character whose pixel_constants hold the
    /// game's 12 pixel constant words, with the damage map in normal_map and the overlay in
    /// reflection.
    Vision,
    /// The televisions' glow, category 25: Vision draws for the bloom's image, whose word 9 holds
    /// the game's blend constant.
    VisionGlow,
    /// The characters' glow, category 9: Character draws for the bloom's image, whose Character
    /// holds the game's blend constant in glow.
    CharacterGlow,
    /// G2_BG_Glass draws. material names a GlassMaterial, texture is the normal map.
    Glass,
    /// SelfTranslucent draws of the characters with stencil value 1, 2 and 3. world_view holds
    /// the game's WorldViewProj and color_scale its colour; the first word of
    /// world_view_projection is the distance to move the skin along its normal.
    SelfTranslucent1,
    SelfTranslucent2,
    SelfTranslucent3,
    Count,
};

/// The parts of the capture's time.
enum class CapturePart : u32 {
    /// The frame's constants: shadows, sky, exposure, light.
    Constants,
    Deformers,
    Casters,
    /// The world's draws and materials.
    World,
    /// The characters' draws and outlines, and copying the commands to the packet.
    Characters,
    Count,
};

/// The particle system's vertex programs that are ported, by what they draw.
enum class ParticleShape : u32 {
    Sprite,
    Ribbon,
    Model,
    Count,
};

/// The programs of particles in a cascade's map. Kind 4's meshes have one per material class.
enum class ParticleShadowProgram : u32 {
    Sprite,
    SpriteSoft,
    Model,
    Ribbon,
    RibbonSoft,
    Surface,
    Gem,
    Effect,
    Count,
};

/// A run's mode when it draws into the world's surfaces, and when it draws into a cascade's map:
/// the second plus the cascade.
inline constexpr u32 ParticleSurfaceMode = 6;
inline constexpr u32 ParticleShadowMode = 32;
/// The vertex and pixel programs of mesh particles in the world's surfaces, by what the mesh has,
/// then those of sprites, ribbons and models there, each plain and soft, then gem meshes.
inline constexpr u32 ParticleSurfaceVariants = 4;
inline constexpr u32 ParticleSurfaceGem = ParticleSurfaceVariants + 6;
inline constexpr u32 ParticleSurfacePipelines = ParticleSurfaceGem + 1;

/// The pixel programs of the particle system that are ported. Sprites and ribbons share a set, and
/// models have their own, in this order.
enum class ParticleProgram : u32 {
    Plain,
    PlainSoft,
    Lit,
    LitSoft,
    Fog,
    FogSoft,
    FogLit,
    FogLitSoft,
    Distortion,
    DistortionSoft,
    Blur,
    BlurSoft,
    Count,
};

/// The pipeline of a run of kind 4's effect meshes, after the shapes' programs.
inline constexpr u32 ParticleEffectPipeline =
    static_cast<u32>(ParticleShape::Count) * static_cast<u32>(ParticleProgram::Count);

/// The numbers of a packet's particle blocks.
struct ParticleHeader {
    /// Guest memory of the effect library, which changes when generation does, and of the noise.
    u64 description_source;
    u64 material_source;
    u64 curve_source;
    u64 noise_source;
    /// The game's sizes of a particle and an object buffer.
    u64 particle_bytes;
    u64 object_bytes;
    u32 generation;
    u32 objects;
    u32 particles;
    u32 draws;
    u32 runs;
    /// Draws without a mesh or past the room, and items of classes or modes not ported.
    u32 dropped;
    u32 unported;
    /// The simulation's input did not fit the packet.
    u32 refused;
    /// Effects the game has running, and the time this block took to capture.
    u32 live_effects;
    u32 capture_ns;
    /// Descriptions of the library this packet holds fresh copies of.
    u32 live_descriptions;
    /// The commands of the draws without indices and of the draws with them.
    u32 vertex_commands;
    u32 indexed_commands;
    /// The runs that draw into the cascades' maps, and into the world's surfaces.
    u32 shadow_runs;
    u32 surface_runs;
    /// The meshes that place particles on themselves, and those without room or data.
    u32 samples;
    u32 dropped_samples;
};

/// The game's programs of the screen drawing that are ported.
enum class UiVertexProgram : u32 {
    Pass,
    PassFlat,
    Master,
    TransformB,
    Transform,
    Skinned,
    SkinnedB,
    Photo,
    /// The comic's ink strokes: an export and a geometry program, whose constants ride in the
    /// palette's place.
    Stroke,
    Count,
};
enum class UiPixelProgram : u32 {
    Color,
    Copy,
    Gamma,
    Threshold,
    Movie,
    Sprite,
    Frame,
    Masked,
    Blur,
    BlurHistory,
    ColorControl,
    Photo,
    /// The comic's panels: a shape's number into the mask target, a sprite where the mask target
    /// holds its number, and the ink strokes.
    Mask,
    MaskSprite,
    Stroke,
    /// The sprite through a colour matrix, as the menus draw some pictures.
    SpriteMatrix,
    Count,
};

/// The numbers of a packet's screen drawing.
struct UiHeader {
    /// 1 when the frame graph did not run: the packet holds the screen drawing alone.
    u32 only;
    u32 draws;
    u32 runs;
    u32 targets;
    /// Textures read that change each frame.
    u32 dynamic;
    /// The target of the frame's back buffer, and the target the world's picture goes to.
    u32 picture;
    u32 world;
    /// Draws without room, state or data, draws of programs not ported, and reads of textures
    /// the renderer does not have.
    u32 dropped;
    u32 unported;
    u32 unknown_textures;
    /// The target the game drew a photo into, plus one; 0 when the frame drew none.
    u32 photo;
    /// A bit per target other than a back buffer that the frame writes after a while without
    /// writes, which later frames read as it is.
    u32 fresh_targets;
    /// 1 when the screen drawing over the picture is hidden, by photo mode's R3.
    u32 hidden;
    /// The run that draws the photo filter's view, plus one, or 0. It reads UiCopyHandle, a copy
    /// of its target taken just before it.
    u32 copy;
};

struct EffectHeader {
    u32 draws;
    u32 runs;
    /// Entries of the game's lists not drawn, and those of categories not ported.
    u32 dropped;
    u32 unported;
    /// A bit per list that holds draws, and one per list with a draw that reads the scene's copy.
    u32 lists;
    u32 background;
    /// G2_BG_Water draws in the packet, and items without room or a mesh.
    u32 water_draws;
    u32 dropped_water;
};

/// The Branch kernel's literals, per 30 fps frame: the phase's step on a steady hit, while shaken
/// and as a shake starts, and the frames a shake lasts.
struct BranchTiming {
    float steady_phase;
    float shaken_phase;
    float start_phase;
    float shake_frames;
};
static_assert(sizeof(BranchTiming) == 16);

/// The start of each packet.
struct Header {
    u64 frame;
    /// The room of the packet's slot, and the items that found none in it, palettes counting their
    /// rows.
    Room room;
    u32 past_room;
    /// The length of the game's frames up to this one, in 30 fps frames.
    double game_time;
    /// The index count of all draws, and of the largest.
    u64 indices;
    u32 max_indices;
    u32 draws;
    /// The world draws' indices in chunks wholly outside the view, which their commands leave out,
    /// and the commands past one a draw that their runs of chunks take.
    u32 view_culled_indices;
    u32 view_runs;
    /// Items with no drawable mesh or palette, or past the room for draws.
    u32 dropped;
    /// The capture's time on the game's draw thread, and its parts.
    u32 capture_ns;
    /// The time since the last frame's capture began.
    u32 frame_gap_ns;
    u32 capture_parts_ns[static_cast<u32>(CapturePart::Count)];
    /// Draws whose colour texture is not converted.
    u32 untextured;
    /// Draws of skinned meshes; draws of items whose vertices the game's compute deforms each
    /// frame, from the renderer's copies; deformed items whose copy is not ready; palette rows
    /// written.
    u32 skinned;
    u32 deformed;
    u32 deformed_waiting;
    u32 palette_rows;
    /// Skin jobs written, the workgroups of the largest, and Skin records not written.
    u32 skin_jobs;
    u32 skin_groups;
    u32 dropped_skins;
    /// Blend jobs written and their vertices; outlined instances past the room, whose outlines
    /// blend their bones themselves; the device address of the renderer's blended vertices that
    /// the outlines read.
    u32 blend_jobs;
    u32 blended_vertices;
    u32 dropped_blends;
    u64 blended_base;
    /// SoftBody jobs written, the workgroups of the largest particle count and of the largest
    /// vertex count, SoftBody records not written by reason, and the effector spheres copied.
    u32 soft_body_jobs;
    u32 soft_body_groups;
    u32 write_groups;
    u32 dropped_soft_bodies[static_cast<u32>(SoftBodyDrop::Count)];
    u32 spheres;
    /// Draws with decals, and draws past the characters' room, which lose theirs.
    u32 decals;
    u32 dropped_decals;
    /// Draws with a material, and draws past the room for materials, which lose theirs.
    u32 materials;
    u32 dropped_materials;
    /// Character draws, and those past their room, which are not drawn.
    u32 characters;
    u32 dropped_characters;
    /// The clip history's vertices that the Character list's draws take, and the vertices of draws
    /// past its room, which keep none.
    u32 clip_vertices;
    u32 past_clip_vertices;
    /// Outlines, and those that cannot be drawn; the outlines' triangles.
    u32 contours;
    u32 dropped_contours;
    u32 contour_triangles;
    /// The commands of each draw list, which follow each other in the packet.
    u32 draw_commands[static_cast<u32>(DrawList::Count)];
    /// Shadow casters written, of them skinned ones; casters with no drawable mesh or palette, or
    /// past the room for casters.
    u32 casters;
    u32 skinned_casters;
    u32 dropped_casters;
    /// Casters drawn from deformed copies.
    u32 deformed_casters;
    /// The commands of each cascade's lists, and the indices of each cascade.
    u32 caster_commands[Cascades][CasterLists];
    u32 caster_indices[Cascades];
    /// One bit per cascade the game fills.
    u32 cascades;
    /// The game's depth bias of each cascade in GCN units: constant, then slope.
    float depth_bias[Cascades][2];
    /// The handle of the sky's first cube map, 0 when no sky is drawn, and the colour the scene
    /// starts from, which shows where no sky is drawn.
    u32 sky;
    float background[3];
    /// BloomOn when the game runs bloom, with BloomFeedback when it blends the last frame's in.
    u32 bloom;
    /// FogShadow when the fog's sun shadow runs.
    u32 fog;
    /// Counts of the changes to the inputs of the stratus and region maps, and of their darkness,
    /// which the sun's direction changes as well.
    u32 fog_maps[2];
    u32 fog_darkness[2];
    /// The guest addresses of the fog's two noise volumes, Perlin then fbm: 64^3 bytes each, x
    /// fastest. 0 until the game has made them.
    u64 fog_noise[2];
    /// Leaf records written; the commands of the leaves and of each cascade's leaf shadows; leaf
    /// items not drawn (no mesh, texture or room).
    u32 leaves;
    u32 leaf_commands;
    u32 leaf_shadow_commands[Cascades];
    u32 dropped_leaves;
    /// LayerMaterial records written; draws past their room count in dropped_materials.
    u32 layer_materials;
    /// Grass records written, the workgroups in x of their kernel, and grass items not drawn (no
    /// record, mesh, texture or room).
    u32 grass;
    u32 grass_groups;
    u32 dropped_grass;
    /// BranchJob records written, the workgroups in x of their kernel, and Branch records not run
    /// (no mesh, copy or room); Branch records' ribbons written and ribbon items not drawn.
    u32 branch_jobs;
    u32 branch_groups;
    u32 dropped_branch_jobs;
    u32 branches;
    u32 dropped_branches;
    /// The Branch kernel's literals in the game's program, read in frames with Branch records.
    BranchTiming branch_timing;
    /// WorldDecal records written, and decals not drawn (no colour map).
    u32 world_decals;
    u32 dropped_world_decals;
    /// GlassMaterial records written, and glass items not drawn.
    u32 glass_materials;
    u32 dropped_glass;
    /// MetaballDraw records written, the commands of the unskinned and of the skinned ones, and
    /// metaball items not drawn.
    u32 metaballs;
    u32 metaball_commands[2];
    u32 dropped_metaballs;
    /// EnemyDraw records written, the commands of each enemy pipeline, and enemy items not drawn.
    u32 enemies;
    u32 enemy_commands[EnemyLists];
    u32 dropped_enemies;
    /// CharacterGlassDraw records written, each with its command and state, and G_CH_Glass items
    /// not drawn.
    u32 character_glass;
    u32 dropped_character_glass;
    /// The view's point lights, as in Light.
    u32 point_lights;
    /// Textures of the world's draws that change each frame, which the renderer copies again
    /// before drawing; their handles are at DynamicTexturesOffset.
    u32 dynamic_textures;
    ParticleHeader particles;
    EffectHeader effects;
    UiHeader ui;
    /// The items of each category in the frame, at most 65535.
    u16 category_items[ItemCategories];
};
inline constexpr u32 BloomOn = 1;
inline constexpr u32 BloomFeedback = 2;
inline constexpr u32 FogShadow = 1;

/// The frame's shadow cascades. Matrices are as in Draw.
struct Shadows {
    /// View space to world space.
    float inverse_view[16];
    /// World space to each cascade's clip space, at cascade * CasterTables + table.
    float view_projection[Cascades * CasterTables][16];
    /// The direction toward the key light in view space, from the first cascade; w is 0.
    float light_direction[4];
    /// The game's key light: colour times intensity (w = intensity), and the view-space direction
    /// its light travels in.
    float key_light_color[4];
    float key_light_direction[4];
    /// The device clock at which the shadow pass stops drawing, low word first, which the GPU
    /// writes as the pass begins (shadow_budget.comp).
    u32 deadline[2];
};
static_assert(sizeof(Shadows) == 696 && offsetof(Shadows, deadline) == 688);

/// A draw of a mesh, read by the vertex shader at gl_InstanceIndex. Matrices are the game's:
/// row-major, positions multiply from the left, OpenGL clip space. World and Lambert draws hold
/// the reversed depth, 1 near to 0 far, in world_view_projection's third column.
struct Draw {
    float world_view[16];
    float world_view_projection[16];
    /// The material's colour scale; the alpha is unused.
    float color_scale[4];
    /// Texture coordinates are xy + zw * the vertex's.
    float texcoord_transform[4];
    u64 vertices;
    u32 stride;
    /// The position element: byte offset in the low 8 bits, format index above.
    u32 position;
    /// The texture coordinate element, encoded as position; format 0 when there is none.
    u32 texcoord;
    /// The colour texture's handle; 0 is white.
    u32 texture;
    /// Skinned meshes: the device addresses of the skin stream (four RGBA16 FLOAT weights, then
    /// four RGBA16 SINT bone indices, 16 bytes a vertex) and of the palette, and the palette's
    /// bone count. bones is 0 for meshes that are not skinned.
    u64 skin;
    u64 palette;
    u32 bones;
    /// The index of the draw's decals in the packet, plus 1; 0 for none.
    u32 decal;
    /// The elements of the packed normal, the tangent and the vertex colour, encoded as position;
    /// format 0 for none.
    u32 normal;
    u32 tangent;
    u32 vertex_color;
    /// The index of the draw's material or, for a character's draw, its Character in the packet,
    /// plus 1; 0 for none.
    u32 material;
};
static_assert(sizeof(Draw) == 224);
/// With the experimental speedups, the bit of a world Draw's stride that has world.vert read each
/// vertex's first WholeVertexBytes at once: a draw of its mesh's own vertex data, whose buffer
/// ends in a zeroed tail, in the layout of vertex.glsl's WholeVertex.
inline constexpr u32 WholeVertexStride = 1u << 31;
inline constexpr u32 WholeVertexBytes = 32;

/// A static shadow caster, read by the vertex shader at gl_InstanceIndex.
struct Caster {
    float world[16];
    u64 vertices;
    u32 stride;
    u32 position;
    /// Its view-projection in the cascade's tables.
    u32 table;
    /// Alpha-tested casters: the colour texture's handle, the texture coordinate element (as
    /// Draw's) and the alpha below which the caster lets light through.
    u32 texture;
    u32 texcoord;
    float alpha_reference;
    /// Skinned casters: as Draw's.
    u64 skin;
    u64 palette;
    u32 bones;
    /// The game's screen door, the second pixel constant of an alpha-tested caster: a fragment
    /// casts where its hash is no more than this, so a prop fading in casts as much shadow as it
    /// shows. 1 casts every fragment and -1 none.
    float fade;
    u32 padding[2];
};
static_assert(sizeof(Caster) == 128);

/// A deformed instance the renderer skins as the game's Skin deformer does: from its shape's
/// vertex data at source into the renderer's copy at destination, both of stride bytes a vertex
/// with the position as RGB32 FLOAT at 0. The skin stream and palette are as Draw's.
struct SkinJob {
    u64 source;
    u64 destination;
    u64 skin;
    u64 palette;
    u32 bones;
    u32 vertices;
    u32 stride;
    /// The byte offsets of the packed normal and of the RGBA16 FLOAT tangent; 0 for none.
    u32 normal;
    u32 tangent;
    u32 padding[3];
};
static_assert(sizeof(SkinJob) == 64);

/// An outlined skinned instance whose bones the renderer blends once a frame, for all its outlines
/// to read: each of the count vertices of its shape's vertex data, from first on in the renderer's
/// blended vertices, as its position and normal skinned in the steps the outlines' programs skin
/// them in, each four floats. The shape's values are as Draw's.
struct BlendJob {
    u64 vertices;
    u64 skin;
    u64 palette;
    u32 bones;
    u32 stride;
    u32 position;
    u32 normal;
    u32 count;
    u32 first;
};
static_assert(sizeof(BlendJob) == 48);
/// The bytes of a blended vertex.
inline constexpr u32 BlendedVertexBytes = 32;

/// The effector constants as the game's effector program reads them, then the spheres: 32 bytes
/// each, {center xyz, radii (outer and inner half floats), ..., mask and strength half float}.
struct Effectors {
    /// World space to view space.
    float view[16];
    /// The depth the 10 slices cover, the depth where they start and the depth of one slice.
    float depth;
    float start;
    float slice;
    u32 count;
    float projection_x;
    float projection_y;
    u32 padding[2];
    u32 spheres[MaxSpheres][8];
};
static_assert(sizeof(Effectors) == 96 + MaxSpheres * 32);

/// A deformed instance the renderer simulates as the game's SoftBody deformer does. Anchors come
/// from skinned (the instance's copy after Skin, or its shape's vertex data); particles,
/// constraints and map are the shape's, state is the renderer's (see Deformers::Copy), and the
/// write pass puts positions into the copy at destination. constants holds the game's simulate
/// constants, or its reset constants when reset is 1; write holds its write constants.
struct SoftBodyJob {
    u64 skinned;
    u64 particles;
    u64 constraints;
    u64 map;
    u64 state;
    u64 destination;
    u32 reset;
    u32 padding[3];
    u32 constants[60];
    u32 write[20];
};
static_assert(sizeof(SoftBodyJob) == 384);

/// A character draw's decals, as the game's CH_Main programs read them. Each of the three projects
/// the texture along its target direction onto the mesh around its position, in model space; a
/// vertex takes the nearest. The result multiplies the colour map.
struct Decal {
    float positions[3][4];
    float targets[3][4];
    float scales[3][2];
    /// The texture's handle.
    u32 texture;
    /// 1 when the colour map's alpha masks the decal.
    u32 color_alpha;
    /// The game's GradationColor: its alpha replaces the decal's colour with its colour.
    float gradation[4];
};
static_assert(sizeof(Decal) == 144);

/// What a world draw's material reads, from the game's G2_BG_Main constants (the pixel program's,
/// then the gradation of the vertex program's) and the item's texture objects.
struct Material {
    float color_scale[4];
    float layered_color_scale[4];
    float color_transform[4];
    float layered_color_transform[4];
    float normal_transform[4];
    float layered_normal_transform[4];
    float mask_transform[4];
    float punch_through;
    float roughness;
    float metallic;
    float translucency;
    float emissive;
    float parallax;
    float layered_roughness;
    float layered_metallic;
    float layered_translucency;
    float layered_emissive;
    float layered_parallax;
    float hatching_repeat;
    /// The colours a model's height blends between: the height where low applies in w of low, and
    /// the inverse of the distance to high in w of high.
    float gradation_low[4];
    float gradation_high[4];
    /// Texture handles; 0 is white. A normal map of 0 means the draw has none.
    u32 normal_map;
    u32 layered_color;
    u32 layered_normal;
    u32 mask;
    u32 hatching;
    u32 flags;
    /// With MaterialLayers or MaterialGem, the index of the draw's LayerMaterial.
    u32 layer_material;
    u32 padding;
};
static_assert(sizeof(Material) == 224);
/// The material has a second layer, weighted by the vertex colour's alpha.
inline constexpr u32 MaterialLayered = 1;
/// The material's gradation applies.
inline constexpr u32 MaterialGradation = 2;
/// The draw's surface is its LayerMaterial; the material holds only its gradation and hatching.
inline constexpr u32 MaterialLayers = 4;
/// The draw is a gem's: its LayerMaterial holds the game's G2_BG_Gem pixel constants, its
/// colour map first of the colour maps and its normal map first of the normal maps.
inline constexpr u32 MaterialGem = 8;
/// The draw shows the rooms behind a building's windows: its LayerMaterial holds the game's
/// G2_BG_Interior pixel constants and then the eye in the model's space, its plane map first of
/// the colour maps, and its normal map and room cube map first of the normal maps.
inline constexpr u32 MaterialRooms = 16;
/// The game draws the material's back faces too.
inline constexpr u32 MaterialTwoSided = 32;

/// A surface of four mixed layers: the game's G2_BG_Layer pixel constants, which shaders/scene.glsl
/// names, then the layers' texture handles; 0 is white. A normal map of 0 means the layer has none.
struct LayerMaterial {
    u32 pixel_constants[80];
    u32 color_maps[4];
    u32 normal_maps[4];
};
static_assert(sizeof(LayerMaterial) == 352);

/// What a character draw reads: the game's G2_CH_Main pixel constants, then the normal bend of its
/// vertex constants and the item's texture objects. shaders/scene.glsl names the constants.
struct Character {
    u32 pixel_constants[152];
    float bend_position[4];
    float bend_range;
    float bend_bias;
    /// Texture handles; 0 is white. A normal map of 0 means the draw has none.
    u32 normal_map;
    u32 reflection;
    u32 detail;
    /// A glow draw's blend constant, linear, the same for red, green and blue; 1 for the others.
    float glow;
    /// A Character list draw's vertices in the renderer's clip history: where the frame keeps
    /// their clip positions, and where the last frame kept them; NoClipHistory for none. A draw
    /// that took over from another shape of its character has ClipSwap in last_clip_history.
    u32 clip_history;
    u32 last_clip_history;
};
static_assert(sizeof(Character) == 656);
inline constexpr u32 NoClipHistory = ~0u;
/// With this bit, the rest of last_clip_history counts the palette rows from the draw's palette to
/// the last frame's world-view-projection matrix and palette of the shape it took over from, in
/// the packet's palette rows in that order.
inline constexpr u32 ClipSwap = 1u << 31;

/// A character's outline: the game's G2_CH_Contour constants of the vertex, geometry and pixel
/// programs, whose names are in shaders/scene.glsl, then its mesh. The elements are as in Draw.
struct Contour {
    float vertex_constants[40];
    float geometry_constants[8];
    float pixel_constants[12];
    u64 vertices;
    u32 stride;
    u32 position;
    u32 normal;
    u32 bones;
    u64 skin;
    u64 palette;
    /// The mesh's first adjacency index, and the record's first triangle among the frame's.
    u32 first_index;
    u32 first_triangle;
    /// A skinned mesh's blended vertices (BlendJob), 0 when the outline blends its bones itself.
    u64 blended;
    u64 padding;
};
static_assert(sizeof(Contour) == 304);

/// A tree's leaves, from the game's Branch draws: each patch of three vertices is a quadratic
/// Bezier curve that grows isolines leaves, as the game's leaf hull, domain, geometry and pixel
/// programs build them. Shadow casters use world, the shape values, texture, alpha_reference and
/// the tessellation with their cascade's view-projection. Matrices are as in Draw.
struct Leaf {
    float world_view_projection[16];
    float world[16];
    float view_projection[16];
    /// The colour at the tip of a leaf and at its base.
    float tip_color[4];
    float root_color[4];
    /// The shape's vertices; the position element as in Draw.
    u64 vertices;
    u32 stride;
    u32 position;
    /// The leaf texture's handle.
    u32 texture;
    /// Segments along each leaf, and leaves on each patch.
    float tessellation;
    float isolines;
    /// How far a leaf turns from the branch (the cosine of the angle), how far its width twists
    /// along it, its width, how far it droops and its length.
    float direction;
    float twist;
    float width;
    float gravity;
    float leaf_length;
    float alpha_reference;
    float translucency;
    float roughness;
    float metallic;
    /// The screen door's threshold.
    float punch_through;
    u32 padding[3];
};
static_assert(sizeof(Leaf) == 304);

/// A decal of the world: a box whose back faces blend the decal into the surfaces inside it, as the
/// game's Decal pass does. Matrices are as in Draw.
struct WorldDecal {
    /// The box's space, x and y from -1 to 1 and z from 0 to 1, to view and clip space.
    float world_view[16];
    float world_view_projection[16];
    /// View space to the decal's: the box's, with x from 1 to 0 and y from 0 to -1.
    float view_to_decal[16];
    float color_scale[4];
    float normal_scale[4];
    /// Texture coordinates are xy + zw * the decal's xy.
    float color_transform[4];
    float normal_transform[4];
    /// The direction away from the box's z in view space, and the parallax depth.
    float parallax[4];
    float roughness;
    float metallic;
    float translucency;
    /// Texture handles. A normal map of 0 means the decal has none.
    u32 color_map;
    u32 normal_map;
    u32 padding[3];
};
static_assert(sizeof(WorldDecal) == 304);

/// The constants of a G2_BG_Glass pixel program, the game's 48 words: the view's inverse, the
/// cascades' split depths, the key light's colour and direction, the normal map's transform, the
/// reflectance, the translucency, the refraction ratios, the projection's scales, the roughness and
/// the normal scale. Matrices are as in Draw.
struct GlassMaterial {
    float constants[48];
};
static_assert(sizeof(GlassMaterial) == 192);

/// What the game's effect, water and model particle programs fetch and sample: a mesh, encoded as
/// Draw's, and the handles of its displacement map, its other maps and its reflection cube. A
/// skinned mesh's stride holds its palette's bones in the high 16 bits (SkinnedStride).
struct EffectMesh {
    u64 vertices;
    u64 skin;
    u64 palette;
    u32 stride;
    u32 position;
    u32 texcoord;
    u32 texcoord1;
    u32 normal;
    u32 tangent;
    u32 vertex_color;
    u32 displacement;
    u32 textures[5];
    u32 reflection;
};
static_assert(sizeof(EffectMesh) == 80);

/// A mesh that places particles on itself: the game's PfxBufferSampleMesh, its vertices and, when
/// skinned, its skin stream and where in the packet its palette lies.
struct ParticleSample {
    u32 constants[28];
    u64 vertices;
    u64 weights;
    u64 palette_offset;
};
static_assert(sizeof(ParticleSample) == 136);

/// A particle draw: the game's PfxBufferCommon, then the handles of its four textures. A model's
/// draw adds how many meshes its set has and which this is, the mesh, and at the end the box of
/// the mesh's points, which the debris compaction tests against the view. A kind 4 mesh adds the
/// constants of its material's programs and the handles of its maps: a surface's colour map,
/// normal map, mask, layered colour map and layered normal map, a gem's colour and normal maps, an
/// effect's four colour maps, with its displacement map in the mesh.
struct ParticleDraw {
    float constants[88];
    u32 textures[4];
    float model_count[2];
    u32 padding[2];
    EffectMesh mesh;
    float vertex_constants[104];
    float pixel_constants[72];
    u32 maps[5];
    float box_low[3];
    float box_high[3];
    u32 padding2;
};
static_assert(sizeof(ParticleDraw) == 1216);

/// Consecutive particle commands of one pipeline and state. The pipeline is the vertex program's
/// shape times the programs per shape, plus the pixel program, or ParticleEffectPipeline.
struct ParticleRun {
    u32 pipeline;
    u32 mode;
    u32 first;
    u32 count;
    /// Whether the draws test and write depth, and the game's cull mode: 0 none, 1 front, 2 back.
    u32 tested;
    u32 write;
    u32 cull;
    /// The commands are Command, with indices, or VertexCommand.
    u32 indexed;
};

/// A G2_EF_Main draw: the constants of the game's programs, then its mesh.
struct EffectDraw {
    u32 vertex_constants[104];
    u32 pixel_constants[72];
    EffectMesh mesh;
};
static_assert(sizeof(EffectDraw) == 784);

/// A G2_BG_Water draw: the constants of the game's programs, then its mesh.
struct WaterDraw {
    u32 vertex_constants[152];
    u32 pixel_constants[128];
    EffectMesh mesh;
};
static_assert(sizeof(WaterDraw) == 1200);

/// A G2_BG_Metaball draw, as shaders/metaball.vert and shaders/metaball.frag read it: the game's
/// vertex constants, with the neighbours its draw writes at +0x110 filled in, its pixel constants,
/// then its mesh, whose displacement is the displacement map.
struct MetaballDraw {
    u32 vertex_constants[96];
    u32 pixel_constants[12];
    EffectMesh mesh;
};
static_assert(sizeof(MetaballDraw) == 512);

/// What the game's enemy programs fetch and sample: a mesh, the element of each of the engine's
/// semantics (byte offset in the low 8 bits, the game's vertex format above, 0 for none), the
/// handle of the displacement map, and the handles of the pixel program's textures: the body's
/// t1, t2, t4, t5, t6, t8 and t9, the core's t1 and t2. A skinned mesh's stride holds its palette's
/// bones in the high 16 bits (SkinnedStride).
struct EnemyMesh {
    u64 vertices;
    u64 skin;
    u64 palette;
    u32 stride;
    u32 displacement;
    u32 elements[16];
    u32 maps[8];
};
static_assert(sizeof(EnemyMesh) == 128);

/// An opaque/G2_EN draw: the constants of the game's programs, then its mesh.
struct EnemyDraw {
    u32 vertex_constants[68];
    u32 pixel_constants[124];
    EnemyMesh mesh;
};
static_assert(sizeof(EnemyDraw) == 896);

/// A G_CH_Glass draw: the constants of the game's programs, then its mesh.
struct CharacterGlassDraw {
    u32 vertex_constants[80];
    u32 pixel_constants[28];
    EnemyMesh mesh;
};
static_assert(sizeof(CharacterGlassDraw) == 560);

/// Consecutive effect draws of one list and one state.
struct EffectRun {
    u32 list;
    u32 blend;
    u32 depth_mode;
    u32 skinned;
    u32 first;
    u32 count;
};

/// A Branch instance the renderer's kernel sways as the game's does, in its copy of the vertices,
/// from its shape's. The kernel writes the state, a timer and a phase per segment. Matrices are as
/// in Draw.
struct BranchJob {
    float world[16];
    float world_inverse[16];
    float world_view_projection[16];
    u64 source;
    u64 destination;
    u64 state;
    u32 segments;
    /// The sway's place in its cycle.
    float cycle;
    /// Clip depth to the effector grid's depth.
    float cluster_scale;
    u32 padding[3];
};
static_assert(sizeof(BranchJob) == 240);

/// A branch ribbon: each three vertices are a quadratic Bezier curve, drawn as a ribbon of segments
/// that faces the eye, as the game's branch programs build it. Matrices are as in Draw.
struct Branch {
    float world_view_projection[16];
    /// In model space.
    float eye[4];
    /// The texture's offset in xy and its repeat in zw, across and along the ribbon.
    float uv_range[4];
    float tip_color[4];
    float root_color[4];
    /// The instance's copy of the vertices, or the shape's; RGB32 FLOAT positions at offset 0.
    u64 vertices;
    u32 stride;
    u32 segments;
    /// The texture's handle.
    u32 texture;
    float tip_width;
    float root_width;
    float alpha_reference;
    float translucency;
    float roughness;
    float metallic;
    /// The screen door's threshold.
    float punch_through;
};
static_assert(sizeof(Branch) == 176);

/// A grass instance, whose tufts the renderer's kernel grows into blades as the game's grass
/// kernels do, and which its draw shades as the game's grass programs do. Matrices are as in Draw.
struct Grass {
    float world[16];
    float world_inverse[16];
    float world_view[16];
    /// By the view's own clip matrix, as the kernels read it.
    float world_view_projection[16];
    /// A direction, and in w the instance's speed: blades lean around the axis across it.
    float extra_force[4];
    /// The device address of the tufts: 64 bytes each, in the shape's vertices.
    u64 tufts;
    u32 tuft_count;
    /// The eye's distance where blades start to thin and where they end.
    float clip_min;
    float clip_max;
    /// The game's blade shape: how far blades scatter from their tuft's direction, how far from
    /// its root, how they sink with that, and how far they may lean from up.
    float coherency;
    float range_min;
    float range_max;
    float height_offset;
    float offset_curve;
    float normal_lerp;
    float normal_limit;
    /// Clip depth to the effector grid's depth.
    float cluster_scale;
    /// The wind's place in its cycle.
    float phase;
    u32 padding[2];
    /// As the draw reads it.
    float draw_world_view_projection[16];
    /// In model space.
    float eye[4];
    float tip_color[4];
    float root_color[4];
    float width;
    float alpha_reference;
    float translucency;
    float roughness;
    float metallic;
    /// The screen door's threshold.
    float punch_through;
    float normal_scale;
    /// Texture handles. A normal map of 0 means the draw has none.
    u32 color_map;
    u32 normal_map;
    u32 draw_padding[3];
};
static_assert(sizeof(Grass) == 496);

/// The frame's sky, as the game's sky pixel programs read it. Rays run in the sky's space, which
/// the view's sky rotation sets. Matrices are as in Draw.
struct Sky {
    /// Clip space to the sky's space, without the camera's position.
    float inverse_view_projection[16];
    /// A ray to the direction each cube map is sampled in.
    float transforms[2][16];
    float sun_color[4];
    float sun_direction[4];
    /// The clouds' colour; w is their opacity.
    float cloud_color[4];
    /// Each cloud layer: its scale, its offset in xy after the scale, its texture coordinate scale.
    float cloud_layers[2][4];
    /// The clouds fade out from a scaled distance x over the inverse of y.
    float cloud_fade[2];
    /// The sun's angle in radians, below 0 for no disc, and the inverse of its soft edge.
    float sun_size;
    float sun_outer;
    /// The second cube map's share of the sky.
    float blend;
    /// The cube maps' handles: the first is never 0, the second is 0 when blend is 0.
    u32 cubes[2];
    /// The cloud texture's handle; 0 is white.
    u32 cloud;
};
static_assert(sizeof(Sky) == 304);

/// How the scene's HDR colour becomes the picture, as the game's exposure, Tonemap and Composite
/// programs read it.
struct Grade {
    /// The base exposure in stops, how many stops the meter may move it, the share of the way to
    /// the measured brightness each frame moves, and the brightness the meter aims for.
    float exposure;
    float adaption_range;
    float adaption_speed;
    float key_value;
    /// Each channel's curve: 7 knots evenly over 0 to 1.
    float knots[3][8];
    /// The lens: x and y shape it, z bends it.
    float distortion[4];
    /// The screen's wobble: its phase and its amount.
    float fluctuation[2];
    float saturation;
    /// 1 when the lens and the wobble apply.
    u32 distorted;
    /// The bloom's bright pass: per channel, then for luma in w, the levels where it starts and
    /// where it is full.
    float bloom_low[4];
    float bloom_high[4];
    /// The bright pass's power, the power its depth term takes, and the depth term's near and far
    /// scales.
    float bloom_correction[4];
    /// The depth term's near fade (x to y) and far fade (z to w).
    float bloom_depths[4];
    /// The bloom's strength per channel after the tone curve; w is 1 when the game runs bloom.
    float bloom_strength[4];
    /// The depth term's range that picks the blur's width, and the share of the last frame's bloom
    /// that stays.
    float bloom_width[2];
    float bloom_feedback;
    float bloom_padding;
};
static_assert(sizeof(Grade) == 240);

/// The volumetric fog, as the game's FogCloud, FogDist, FogCast and FogRender passes read it.
/// Matrices are as in Draw.
struct Fog {
    /// View space to the fog's space, to world space, and to the sky's rotated world space.
    float view_to_fog[16];
    float view_to_world[16];
    float view_to_rotated[16];
    /// 1 / P00, 1 / P11, near - far, -near, with the fog's own far distance.
    float projection[4];
    /// Each cumulus layer: its base, the inverse of half its height, its density and its scale;
    /// then its offsets in x and z.
    float cumulus[3][4];
    float cumulus_offsets[3][4];
    /// The stratus, then the region map: the height of its centre, the inverse of half its
    /// height, its density and scale; then its offsets in x and z and its darkness.
    float layers[2][4];
    float layer_offsets[2][4];
    /// The sun's colour, w the least extinction; its direction in view space; the noise's offset
    /// and, in w, its frequency.
    float light_color[4];
    float light_direction[4];
    float noise[4];
    /// The Henyey-Greenstein terms of the air and the clouds, and the clouds' colour.
    float phase_air[4];
    float phase_cloud[4];
    float cloud_color[4];
    float depth_scale;
    float darkness_scale;
    float noise_scale;
    float noise_attenuation;
    /// How much the sun's shadow darkens the air and the clouds; the jitter's two clocks.
    float shadow_darkness;
    float cloud_shadow;
    float time;
    float shadow_time;
    /// The apply pass: depth to distance as 1 / (x (2z - 1) + y), near, 1 / (far - near); the
    /// colour the fog fades to, w its share; the eye in rotated world space.
    float apply_depth[4];
    float apply_color[4];
    float eye[4];
    /// The height fog: its top, density and longest path.
    float puddle_height;
    float puddle_density;
    float puddle_range;
    /// The handle of the cumulus texture the layers read.
    u32 cumulus_texture;
    /// The stratus, then the region bake: top and bottom humidity, humidity, the cumulus' share,
    /// edge range and edge power.
    float bakes[2][8];
    /// The handles of the cumulus textures the bakes read.
    u32 bake_cumulus[2];
    u32 padding[2];
    /// The sun's direction for the darkness bakes.
    float sun[4];
};
static_assert(sizeof(Fog) == 656);

/// A point light as the view lists it: its position in view space and its range, its colour, the
/// distance its falloff starts at, the falloff's power and the share the screen-space shadow takes.
/// ShadowTrace's constants, as its program reads them: the view's projection and inverse view
/// constants, the game's target size, the view's point lights, and the trace's radius, density
/// and jitter.
struct ShadowTrace {
    float projection[16];
    float inverse_view[4];
    float target_size[4];
    u32 lights;
    float radius;
    float density;
    float jitter;
};
static_assert(sizeof(ShadowTrace) == 112);

/// MotionBlur's constants, as its programs read them: the compression's (the game's target size,
/// its inverse z and the velocity scale), the tile maxima's (the target size, the scale and a
/// tile's size in pixels) and the reconstruction's (the inverse view constants, the target size
/// and the scale).
struct MotionBlur {
    float target_size[4];
    float inverse_z[2];
    float velocity_scale;
    float padding0;
    float tile_target_size[4];
    float tile_velocity_scale;
    u32 tile_width;
    u32 tile_height;
    u32 padding1;
    float inverse_view[4];
    float blur_target_size[4];
    float blur_velocity_scale;
    float padding2[3];
};
static_assert(sizeof(MotionBlur) == 112);

/// What the render thread measures a frame's motion with, against the frame it drew last: world
/// space to the frame's clip space and the view's inverse, matrices as in Draw; the game's render
/// clock in seconds and the frame's step of it; and MotionBlur's velocity scale for the motion of
/// that step.
struct Camera {
    float world_to_clip[16];
    float inverse_view[16];
    double time;
    float time_step;
    float blur_scale;
};
static_assert(sizeof(Camera) == 144);

struct PointLight {
    float position[3];
    float range;
    float color[3];
    float falloff_start;
    float falloff_power;
    float shadow;
    u32 padding[2];
};
static_assert(sizeof(PointLight) == 48);

/// The key light, ambient light and comic shading of the world, as the game's LightPass, IBL and
/// Resolve programs read them. Matrices are as in Draw.
struct Light {
    /// View space to each cascade's texture coordinates and depth, and back.
    float shadow_projection[Cascades][16];
    float inverse_shadow_projection[Cascades][16];
    /// View space to the sky's space, and to the clip space of the last frame.
    float view_to_sky[16];
    float view_to_previous[16];
    /// A depth d from 0 to 1 gives the distance 1 / (z (2d - 1) + w), and a pixel's view position
    /// from x and y.
    float inverse_projection[4];
    /// The first cascade ends at the distance y, the second at z.
    float split_depths[4];
    float light_color[4];
    /// The direction the key light's light travels in, in view space.
    float light_direction[4];
    /// The direction the occluders shade the ambient light along, in view space.
    float occluder_direction[4];
    /// The colours distant surfaces fade to, by the height of the view ray.
    float gradation_high[4];
    float gradation_middle[4];
    float gradation_low[4];
    float contour_color[4];
    /// Between these distances surfaces lose their highlights.
    float specular_fade[2];
    float shadow_fade_start;
    float ibl_intensity;
    float contour_blend;
    float contour_distant_blend;
    float contour_start;
    float contour_range;
    float gradation_start;
    float gradation_range;
    float background_start;
    float background_range;
    float background_intensity;
    float background_lod;
    float hatching_intensity;
    float toning;
    float occluder_intensity;
    float occluder_penumbra;
    float occluder_range;
    u32 occluders;
    /// The ambient light's cube map handles; 0 for none. The second pair applies by ibl_blend.
    u32 radiance[2];
    u32 irradiance[2];
    float ibl_blend;
    /// The distance the world's lines measure depth against.
    float depth_range;
    /// The strength of the ambient occlusion, and the value that picks its program: above 0.9 its
    /// samples skip pixels that are not the world's.
    float occlusion_intensity;
    float occlusion_select;
    /// LightCompute's constants: the projection's x and y scales, the distance its depth slices
    /// start from, and the view's point lights.
    float grid_scale[2];
    float grid_start;
    u32 point_lights;
    /// How much the point lights fade where the key light is shadowed or faces away.
    float shadow_influence;
    /// Whether the game traced the point lights' screen-space shadows (view+0xc1c).
    u32 shadow_trace;
    /// 1 at the High and Max shadow qualities: the last cascade's shadows take the four taps of the
    /// first two (the game takes one), and each cascade's end blends into the next. The render
    /// thread writes it.
    u32 fine_shadows;
    u32 fine_shadows_padding[3];
    /// The upscaler's jitter in the scene's pixels, by which it moves the scene's draws. The render
    /// thread writes it.
    float jitter[2];
    /// Occluders in view space: centre, radius.
    float occluder_spheres[MaxOccluders][4];
    /// The ambient light's spherical harmonics for characters: Ar, Ag, Ab, Br, Bg, Bb, Cc.
    float sh[7][4];
};
static_assert(sizeof(Light) % 16 == 0);

/// An input of a screen draw: its vertices' device address, stride and the V#'s last word, which
/// holds the format and the components' order. The stride's high 16 bits hold the vertices copied,
/// which bound the programs' reads (0 leaves them unbounded).
struct UiAttribute {
    u64 address;
    u32 stride;
    u32 format;
};

/// A screen draw, as the UI programs read it (shaders/ui_draw.glsl): the device addresses of its
/// indices (0 for none) and constants, the handles of its textures, its samplers (bit 0 clamps,
/// bit 1 picks point filtering), its inputs, and the size and first of its indices.
struct UiDraw {
    u64 indices;
    u64 vs_constants;
    u64 vs_palette;
    u64 ps_constants;
    u32 textures[2];
    u32 samplers[2];
    UiAttribute attributes[UiAttributes];
    u32 index_bits;
    u32 first_index;
    /// UiDrawText for text: its first texture is a linear image the game writes the text into.
    u32 flags;
    /// The rows of 16 bytes the palette holds, which bound the skinned programs' bones.
    u32 palette_rows;
};
static_assert(sizeof(UiDraw) == 160);
inline constexpr u32 UiDrawText = 1;
/// With UiDrawText: the vertex program places the text by the 4x4 matrix at the start of its
/// constants, whose origin is the point the game lays the text out from.
inline constexpr u32 UiDrawAnchored = 2;
/// A piece of the photo viewfinder: its window and what lies in it, or the dimmed surround from the
/// window to the picture's edge.
inline constexpr u32 UiDrawFinder = 4;
/// A movie's frame copied over the whole picture: a movie the game plays on the screen.
inline constexpr u32 UiDrawMovie = 8;
/// A Transform program's draw by a camera that keeps the game's 16:9 shape whatever the screen's: a
/// comic page's, whose matrix gives no depth or projects at 16:9.
inline constexpr u32 UiDrawCanvasCamera = 16;
/// A piece of a marker that follows an object on the screen, which may lie past the 16:9 canvas.
inline constexpr u32 UiDrawMarker = 32;
/// The photo filter's view in the viewfinder, whose blur fetches each texel it reads once.
inline constexpr u32 UiDrawPreview = 64;

/// Consecutive screen draws of one target, pair of programs, blend, primitive type and viewport:
/// x, y, width and height, with a negative height where the game's y scale is.
struct UiRun {
    u32 target;
    u32 vertex;
    u32 pixel;
    /// CB_BLEND0_CONTROL.
    u32 blend;
    u32 topology;
    float viewport[4];
    u32 first;
    u32 count;
    /// 1 when the run stays while the screen drawing over the picture is hidden.
    u32 kept;
    /// 1 when the run draws the HUD, which frame generation does not move.
    u32 hud;
};

/// A target of the game's: its address, which names it, and its size.
struct UiTarget {
    u64 base;
    u32 width;
    u32 height;
};

/// The indirect command of a draw or a caster, which gives its index as the first instance.
struct Command {
    u32 index_count;
    u32 instance_count;
    u32 first_index;
    s32 vertex_offset;
    u32 first_instance;
};
static_assert(sizeof(Command) == 20);

/// The indirect command of a draw without indices, which gives its index as the first instance.
struct VertexCommand {
    u32 vertex_count;
    u32 instance_count;
    u32 first_vertex;
    u32 first_instance;
};
static_assert(sizeof(VertexCommand) == 16);

/// The index of a draw list's first command in the packet's commands.
inline u32 FirstCommand(const Header& header, DrawList list) {
    u32 first = 0;
    for (u32 i = 0; i < static_cast<u32>(list); i++) {
        first += header.draw_commands[i];
    }
    return first;
}

/// The index of the first command of a cascade's list in the packet's caster commands: a cascade's
/// lists share one region, each list after the one before.
inline u32 FirstCasterCommand(const Header& header, u32 cascade, u32 list) {
    u32 first = cascade * CasterCommands(header.room);
    for (u32 i = 0; i < list; i++) {
        first += header.caster_commands[cascade][i];
    }
    return first;
}

/// The header takes the start of the packet, and the blocks of a fixed size follow it.
inline constexpr u64 ShadowsOffset = 2048;
inline constexpr u64 EffectorsOffset = ShadowsOffset + 1024;
inline constexpr u64 SkyOffset = EffectorsOffset + sizeof(Effectors);
inline constexpr u64 GradeOffset = SkyOffset + sizeof(Sky);
inline constexpr u64 LightOffset = GradeOffset + sizeof(Grade);
inline constexpr u64 FogOffset = LightOffset + sizeof(Light);
/// The one draw of all blades. The renderer's kernel counts its vertices.
inline constexpr u64 GrassCommandOffset = FogOffset + sizeof(Fog);
inline constexpr u64 WorldDecalsOffset = GrassCommandOffset + 16;
inline constexpr u64 ParticleSceneOffset = WorldDecalsOffset + MaxWorldDecals * sizeof(WorldDecal);
/// The light's constants; the zeros after them stand for an empty list of point lights.
inline constexpr u64 ParticleLightOffset = ParticleSceneOffset + ParticleSceneWords * 4 + 16 * 8;
/// The fog's constants, for the fog programs.
inline constexpr u64 ParticleFogOffset = ParticleLightOffset + 256;
inline constexpr u32 ParticleFogWords = 36;
/// ExtractEmitterColor's constants as the game's FUN_014a7350 sets them: the view's matrix and
/// its projection, each transposed, both twice, then the size of the albedo's quarter copy.
inline constexpr u64 ParticleColorSceneOffset = ParticleLightOffset + 512;
inline constexpr u32 ParticleColorSceneWords = 68;
inline constexpr u64 ParticleLiveIndicesOffset = ParticleLightOffset + 1024;
inline constexpr u64 ParticleLiveOffset =
    ParticleLiveIndicesOffset + MaxParticleLiveDescriptions * sizeof(u32);
inline constexpr u64 ParticleOwnersOffset =
    ParticleLiveOffset + MaxParticleLiveDescriptions * ParticleDescriptionBytes;
inline constexpr u64 ParticleEffectsOffset = ParticleOwnersOffset + MaxParticleOwners * sizeof(u64);
/// The view's point lights, Light::point_lights of them.
inline constexpr u64 PointLightsOffset = ParticleEffectsOffset + MaxParticleEffectBytes;
inline constexpr u64 UiTargetsOffset = PointLightsOffset + MaxPointLights * sizeof(PointLight);
inline constexpr u64 ShadowTraceOffset =
    (UiTargetsOffset + MaxUiTargets * sizeof(UiTarget) + 15) & ~u64{15};
inline constexpr u64 MotionBlurOffset = ShadowTraceOffset + sizeof(ShadowTrace);
inline constexpr u64 CameraOffset = MotionBlurOffset + sizeof(MotionBlur);
/// The arrays that take the packet's room come last, each after the one before at a multiple of
/// 64 bytes: the draws, their commands, the casters, CasterCommands() commands per cascade, the
/// world materials, the layer materials, the palette rows of 16 bytes, the characters and their
/// decals, then the blocks of the jobs, the vegetation, the effects and the screen drawing.
inline constexpr u64 DrawsOffset = (CameraOffset + sizeof(Camera) + 63) & ~u64{63};
inline u64 Aligned(u64 offset) {
    return (offset + 63) & ~u64{63};
}
inline u64 CommandsOffset(const Room& room) {
    return Aligned(DrawsOffset + u64{room.draws} * sizeof(Draw));
}
/// A draw has a command, none, or a command for each run of its chunks in the view; the room
/// holds as many again as draws for the runs.
inline u64 CastersOffset(const Room& room) {
    return Aligned(CommandsOffset(room) + u64{room.draws} * 2 * sizeof(Command));
}
inline u64 CasterCommandsOffset(const Room& room) {
    return Aligned(CastersOffset(room) + u64{room.casters} * sizeof(Caster));
}
inline u64 MaterialsOffset(const Room& room) {
    return Aligned(CasterCommandsOffset(room) +
                   u64{Cascades} * CasterCommands(room) * sizeof(Command));
}
inline u64 LayerMaterialsOffset(const Room& room) {
    return Aligned(MaterialsOffset(room) + u64{room.materials} * sizeof(Material));
}
inline u64 PalettesOffset(const Room& room) {
    return Aligned(LayerMaterialsOffset(room) + u64{room.layer_materials} * sizeof(LayerMaterial));
}
inline u64 CharactersOffset(const Room& room) {
    return Aligned(PalettesOffset(room) + u64{room.palette_rows} * 16);
}
inline u64 DecalsOffset(const Room& room) {
    return Aligned(CharactersOffset(room) + u64{room.characters} * sizeof(Character));
}
inline u64 SkinJobsOffset(const Room& room) {
    return Aligned(DecalsOffset(room) + u64{room.characters} * sizeof(Decal));
}
inline u64 BlendJobsOffset(const Room& room) {
    return Aligned(SkinJobsOffset(room) + u64{room.skin_jobs} * sizeof(SkinJob));
}
inline u64 SoftBodyJobsOffset(const Room& room) {
    return Aligned(BlendJobsOffset(room) + u64{room.blend_jobs} * sizeof(BlendJob));
}
inline u64 ContoursOffset(const Room& room) {
    return Aligned(SoftBodyJobsOffset(room) + u64{room.soft_body_jobs} * sizeof(SoftBodyJob));
}
inline u64 ContourCommandsOffset(const Room& room) {
    return Aligned(ContoursOffset(room) + u64{room.contours} * sizeof(Contour));
}
inline u64 LeavesOffset(const Room& room) {
    return Aligned(ContourCommandsOffset(room) + u64{room.contours} * sizeof(VertexCommand));
}
inline u64 LeafCommandsOffset(const Room& room) {
    return Aligned(LeavesOffset(room) + u64{room.leaves} * sizeof(Leaf));
}
/// room.leaves commands per cascade, at cascade * room.leaves.
inline u64 LeafShadowCommandsOffset(const Room& room) {
    return Aligned(LeafCommandsOffset(room) + u64{room.leaves} * sizeof(VertexCommand));
}
inline u64 GrassOffset(const Room& room) {
    return Aligned(LeafShadowCommandsOffset(room) +
                   u64{Cascades} * room.leaves * sizeof(VertexCommand));
}
inline u64 BranchJobsOffset(const Room& room) {
    return Aligned(GrassOffset(room) + u64{room.grass} * sizeof(Grass));
}
inline u64 BranchesOffset(const Room& room) {
    return Aligned(BranchJobsOffset(room) + u64{room.branch_jobs} * sizeof(BranchJob));
}
inline u64 BranchCommandsOffset(const Room& room) {
    return Aligned(BranchesOffset(room) + u64{room.branches} * sizeof(Branch));
}
inline u64 GlassMaterialsOffset(const Room& room) {
    return Aligned(BranchCommandsOffset(room) + u64{room.branches} * sizeof(VertexCommand));
}
/// The handles of the textures of the world's draws that change each frame.
inline u64 DynamicTexturesOffset(const Room& room) {
    return Aligned(GlassMaterialsOffset(room) + u64{room.glass_materials} * sizeof(GlassMaterial));
}
inline u64 EffectDrawsOffset(const Room& room) {
    return Aligned(DynamicTexturesOffset(room) + u64{room.dynamic_textures} * sizeof(u32));
}
inline u64 EffectCommandsOffset(const Room& room) {
    return Aligned(EffectDrawsOffset(room) + u64{room.effect_draws} * sizeof(EffectDraw));
}
inline u64 EffectRunsOffset(const Room& room) {
    return Aligned(EffectCommandsOffset(room) + u64{room.effect_draws} * sizeof(Command));
}
inline u64 WaterDrawsOffset(const Room& room) {
    return Aligned(EffectRunsOffset(room) + u64{room.effect_draws} * sizeof(EffectRun));
}
inline u64 WaterCommandsOffset(const Room& room) {
    return Aligned(WaterDrawsOffset(room) + u64{room.water_draws} * sizeof(WaterDraw));
}
inline u64 MetaballDrawsOffset(const Room& room) {
    return Aligned(WaterCommandsOffset(room) + u64{room.water_draws} * sizeof(Command));
}
/// room.metaballs commands of the unskinned draws, then of the skinned ones.
inline u64 MetaballCommandsOffset(const Room& room) {
    return Aligned(MetaballDrawsOffset(room) + u64{room.metaballs} * sizeof(MetaballDraw));
}
inline u64 EnemyDrawsOffset(const Room& room) {
    return Aligned(MetaballCommandsOffset(room) + u64{2} * room.metaballs * sizeof(Command));
}
/// room.enemy_draws commands of each enemy pipeline.
inline u64 EnemyCommandsOffset(const Room& room) {
    return Aligned(EnemyDrawsOffset(room) + u64{room.enemy_draws} * sizeof(EnemyDraw));
}
inline u64 CharacterGlassDrawsOffset(const Room& room) {
    return Aligned(EnemyCommandsOffset(room) +
                   u64{EnemyLists} * room.enemy_draws * sizeof(Command));
}
inline u64 CharacterGlassCommandsOffset(const Room& room) {
    return Aligned(CharacterGlassDrawsOffset(room) +
                   u64{room.character_glass_draws} * sizeof(CharacterGlassDraw));
}
/// Each G_CH_Glass draw's state: its blend mode, and CharacterGlassSkinned.
inline u64 CharacterGlassStatesOffset(const Room& room) {
    return Aligned(CharacterGlassCommandsOffset(room) +
                   u64{room.character_glass_draws} * sizeof(Command));
}
inline u64 ParticleDrawsOffset(const Room& room) {
    return Aligned(CharacterGlassStatesOffset(room) +
                   u64{room.character_glass_draws} * sizeof(u32));
}
inline u64 ParticleCommandsOffset(const Room& room) {
    return Aligned(ParticleDrawsOffset(room) + u64{room.particle_draws} * sizeof(ParticleDraw));
}
inline u64 ParticleIndexedCommandsOffset(const Room& room) {
    return Aligned(ParticleCommandsOffset(room) + u64{room.particle_draws} * sizeof(VertexCommand));
}
inline u64 ParticleRunsOffset(const Room& room) {
    return Aligned(ParticleIndexedCommandsOffset(room) +
                   u64{room.particle_draws} * sizeof(Command));
}
/// A run holds at least one command, of which there are at most room.particle_draws of each kind.
inline u64 ParticleSamplesOffset(const Room& room) {
    return Aligned(ParticleRunsOffset(room) + u64{2} * room.particle_draws * sizeof(ParticleRun));
}
inline u64 ParticleSamplePalettesOffset(const Room& room) {
    return Aligned(ParticleSamplesOffset(room) +
                   u64{room.particle_samples} * sizeof(ParticleSample));
}
inline u64 UiRunsOffset(const Room& room) {
    return Aligned(ParticleSamplePalettesOffset(room) + room.particle_palette_bytes);
}
inline u64 UiDrawsOffset(const Room& room) {
    return Aligned(UiRunsOffset(room) + u64{room.ui_runs} * sizeof(UiRun));
}
inline u64 UiCommandsOffset(const Room& room) {
    return Aligned(UiDrawsOffset(room) + u64{room.ui_draws} * sizeof(UiDraw));
}
/// The draws' commands as lists of their triangles: 3 vertices a triangle, or 12 for the strokes'
/// program, which draws two lines of two triangles for each.
inline u64 UiListCommandsOffset(const Room& room) {
    return Aligned(UiCommandsOffset(room) + u64{room.ui_draws} * sizeof(VertexCommand));
}
/// The handles of the textures that change each frame.
inline u64 UiDynamicOffset(const Room& room) {
    return Aligned(UiListCommandsOffset(room) + u64{room.ui_draws} * sizeof(VertexCommand));
}
/// Copies of the game's vertices, indices and constants.
inline u64 UiDataOffset(const Room& room) {
    return Aligned(UiDynamicOffset(room) + u64{room.ui_dynamic_textures} * sizeof(u32));
}
inline u64 PacketBytes(const Room& room) {
    return UiDataOffset(room) + room.ui_data_bytes;
}
static_assert(sizeof(Header) <= ShadowsOffset &&
              sizeof(Shadows) <= EffectorsOffset - ShadowsOffset && EffectorsOffset % 16 == 0 &&
              SkyOffset % 16 == 0 && GradeOffset % 16 == 0 && LightOffset % 16 == 0 &&
              FogOffset % 16 == 0 && GrassCommandOffset % 16 == 0 && WorldDecalsOffset % 16 == 0 &&
              ParticleSceneOffset % 16 == 0 && ParticleLiveOffset % 16 == 0 &&
              ParticleOwnersOffset % 16 == 0 && ParticleEffectsOffset % 16 == 0 &&
              PointLightsOffset % 16 == 0 && UiTargetsOffset % 16 == 0 &&
              ShadowTraceOffset % 16 == 0 && MotionBlurOffset % 16 == 0 && CameraOffset % 16 == 0);

} // namespace Gr2Port::Scene

// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "common/types.h"

// GR2port's own settings: how the renderer's window shows and which built-in patches apply. They
// are the GR2port section of the user folder's config.json.
namespace Gr2Port::Settings {

enum class VSync : u32 {
    Off,
    DoubleBuffered,
    TripleBuffered,
};

struct Point {
    s32 x;
    s32 y;
};

/// The GPU Crash Catcher: Lite marks each call; Max also sends each draw of a multi-draw apart and
/// keeps each call's state for the report, at a cost in frame time.
enum class CrashCatcher : u32 {
    Off,
    Lite,
    Max,
};

struct Display {
    bool fullscreen{false};
    /// With fullscreen, switches the monitor to width x height at refresh_rate.
    bool exclusive{false};
    /// A point on the chosen monitor in desktop pixels, or none for the primary monitor.
    std::optional<Point> monitor;
    /// The window's size, or the display mode in exclusive fullscreen.
    u32 width{1280};
    u32 height{720};
    /// In Hz, 0 for the monitor's current rate.
    u32 refresh_rate{0};
    VSync vsync{VSync::Off};
    /// HDR10 output where the window takes it: the game's white at hdr_paper_white_nits and its
    /// highlights brighter, up to hdr_peak_nits.
    bool hdr{false};
    u32 hdr_peak_nits{1000};
    u32 hdr_paper_white_nits{200};
    /// The next start traces the GPU and watches it, the renderer and the game for a stop, for
    /// the log (Gr2Port::Catcher).
    CrashCatcher gpu_crash_catcher{CrashCatcher::Off};
    /// The next start draws with the renderer's experimental speedups (Speedups()), made for
    /// Android's GPUs and on by default there: vertex programs that load before they test, one
    /// blend of a skinned vertex's bones for its position and directions, the outlines' bones
    /// blended once and their ribbons listed before they draw, and an anti-aliased image that the
    /// driver may keep compressed.
#if defined(__ANDROID__) || defined(GR2_HORIZON_NATIVE)
    bool experimental_speedups{true};
#else
    bool experimental_speedups{false};
#endif
};

struct Game {
    /// Frames per second: 30 is the game's own rate, the others apply that frame rate's patch.
    u32 frame_rate{30};
    /// "16:9", the game's own shape, or the aspect of the patch that reshapes the picture.
    std::string aspect{"16:9"};
    /// The size the game renders at, a GamePatches::RenderSizes name; "1080p" is the game's own.
    std::string render_size{"1080p"};
    bool dlc_entitlements{true};
    /// The Halloween photo items mod pack. GR2Fork's setting gr2HalloweenItems holds it.
    bool halloween_items{true};
    /// If screenshot_popup is true, a screenshot shows a notice with its picture and its path.
    bool screenshot_popup{true};
    /// The volume of the alert that sounds while Kat's gravity energy is low, as the Sound page's
    /// slider holds it: 0 is silent, 50 the game's own, 100 twice the game's.
    u32 low_energy_alert{50};
    /// Extras the player turned on or off, by patch name; the others keep the patch file's flag.
    std::map<std::string, bool> extras;
};

/// Mouse look speeds, in percent of the base speed: on foot and while shifting gravity, each
/// horizontal and vertical.
struct Mouse {
    u32 foot_horizontal{100};
    u32 foot_vertical{100};
    u32 shift_horizontal{100};
    u32 shift_vertical{100};
    /// Button prompts: "auto" shows the connected pad's, or without a pad the keyboard's, or on
    /// Android the touchscreen's with the on screen controls on; "playstation", "xbox", "switch",
    /// "steamdeck", "steamcontroller", "keyboard" and "touchscreen" always show those.
    std::string prompts{"auto"};
    /// The control type of the game's Controls option as the game last used it, 0 to 4 for Type A
    /// to Type E. The keyboard prompts label the buttons for it.
    u32 control_type{0};
    /// The camera's turn speed in the Normal style's Special Attack flight and in Panther Mode, in
    /// percent of the game's own, at most 200. The game's Camera Sensitivity leaves both alone.
    u32 special_attack_camera{100};
    u32 panther_camera{100};
    /// The game's Camera Sensitivity, which scales the right stick's and the mouse's turn, and its
    /// Motion Sensitivity, which scales the motion sensor's: in percent of the game's default, 0
    /// to 200 in steps of 2 for the 101 places of the game's sliders.
    u32 camera_sensitivity{100};
    u32 motion_sensitivity{100};
    /// The scale of the mouse's movement, in percent, MouseDpiLow to MouseDpiHigh, as the mouse's
    /// own DPI setting changes it: before the camera sensitivities, and for the stick and the gyro
    /// that the mouse drives.
    u32 dpi{100};
};

inline constexpr u32 MouseDpiLow = 25;
inline constexpr u32 MouseDpiHigh = 400;

/// Android's on screen controls: a PlayStation pad drawn over the game, which the touchscreen
/// plays. A touch outside its buttons stays a touch of the touchpad.
struct OnScreen {
    bool on{true};
    /// The size of every control, in percent of its own size: OnScreenSizeLow to OnScreenSizeHigh.
    u32 size{100};
    /// How opaque the controls are, in percent: OnScreenOpacityLow to 100.
    u32 opacity{50};
    /// The seconds without a touch after which the controls hide, at most OnScreenHideHigh; 0 keeps
    /// them shown. A touch shows them again.
    u32 hide_after{10};
    /// Where the player put the controls, as the layout's editor writes it: each control's name,
    /// its centre in ten thousandths of the screen's width and height and its size in percent.
    /// Empty for the default layout, which follows the screen.
    std::string layout;
};

inline constexpr u32 OnScreenSizeLow = 50;
inline constexpr u32 OnScreenSizeHigh = 200;
inline constexpr u32 OnScreenOpacityLow = 10;
inline constexpr u32 OnScreenHideHigh = 60;

/// A pass's quality: Original draws it as the game does, the lower ones cost less and show less.
/// High and Max, which only the shadows offer, draw finer than the game; Lowest, which only the
/// shadows offer too, is Low with a coarser last cascade.
enum class Quality : u32 {
    Original,
    Medium,
    Low,
    Off,
    Max,
    High,
    Lowest,
};

/// The world's lines and the characters' contours: none, the game's, or a comic look's, as in the
/// game's alpha builds: the city's lines also outline each silhouette and crease, stronger, and
/// keep their strength at any distance.
enum class Outlines : u32 {
    Off,
    Original,
    Comic,
};

/// The temporal upscaler that replaces the game's antialiasing. With one on, the scene draws at the
/// render size over the quality's ratio and the upscaler fills the render size.
enum class Upscaler : u32 {
    Off,
    Fsr3,
    Fsr4,
    Dlss,
    Xess,
    Sgsr2,
    Bilinear,
    Fsr1,
    Nis,
    Sgsr2TwoPass,
};

/// How the game's frames keep their latency low. Each starts its frame at the vblank before the
/// game reads the pad; Reflex and Anti-Lag 2 add their drivers' sleep there, and Universal delays
/// the start by the time the last frames waited for the game's draw thread.
enum class LowLatency : u32 {
    Off,
    Reflex,
    AntiLag2,
    Universal,
};

/// The FSR 3.1 that makes frame generation's frames. FSR 3.1.6 takes derivatives in compute
/// shaders; where the device lacks them, FSR 3.1.4 runs.
enum class FrameGenerationVersion : u32 {
    Fsr314,
    Fsr316,
};

/// Whether this build offers an upscaler. The macOS and Android builds leave out FSR 4, whose
/// shaders take derivatives in compute shaders that their GPUs' drivers lack (KosmicKrisp, the
/// Retroid Pocket 6's Adreno driver), and DLSS, which needs NVIDIA's driver. The Android build
/// leaves out FSR 3.1 too, for SGSR 2.
constexpr bool Offered([[maybe_unused]] Upscaler upscaler) {
#if defined(GR2_HORIZON_NATIVE)
    return upscaler == Upscaler::Off || upscaler == Upscaler::Bilinear ||
           upscaler == Upscaler::Fsr1 || upscaler == Upscaler::Nis ||
           upscaler == Upscaler::Sgsr2 || upscaler == Upscaler::Sgsr2TwoPass ||
           upscaler == Upscaler::Fsr3;
#elif defined(__ANDROID__)
    return upscaler != Upscaler::Fsr4 && upscaler != Upscaler::Dlss && upscaler != Upscaler::Fsr3;
#elif defined(__APPLE__)
    return upscaler != Upscaler::Fsr4 && upscaler != Upscaler::Dlss;
#else
    return true;
#endif
}

/// The upscaler a setting of one this build does not offer reads as.
#if defined(GR2_HORIZON_NATIVE)
inline constexpr Upscaler OfferedFallback = Upscaler::Fsr1;
#elif defined(__ANDROID__)
inline constexpr Upscaler OfferedFallback = Upscaler::Sgsr2;
#else
inline constexpr Upscaler OfferedFallback = Upscaler::Fsr3;
#endif

/// Whether this build offers a frame generation version. The macOS build leaves out FSR 3.1.6,
/// whose shaders take derivatives in compute shaders; a setting of it reads as FSR 3.1.4 there. The
/// Android build has no frame generation.
constexpr bool Offered([[maybe_unused]] FrameGenerationVersion version) {
#if defined(GR2_HORIZON_NATIVE)
    return false;
#elif defined(__ANDROID__)
    return false;
#elif defined(__APPLE__)
    return version != FrameGenerationVersion::Fsr316;
#else
    return true;
#endif
}

/// The upscaler's ratio of output to scene size: Native 1, Quality 1.5, Balanced 1.7, Performance
/// 2, Ultra Performance 3, Scale75 4/3 (1440x810 at 1080p), Scale83 6/5 (1600x900 at 1080p).
enum class UpscaleQuality : u32 {
    Native,
    Quality,
    Balanced,
    Performance,
    UltraPerformance,
    Scale75,
    Scale83,
};

/// The scene's width and height over the output's for the quality.
constexpr float UpscaleRatio(UpscaleQuality quality) {
    constexpr float Ratios[] = {1.0f, 1.5f, 1.7f, 2.0f, 3.0f, 4.0f / 3.0f, 1.2f};
    const u32 index = static_cast<u32>(quality);
    return index < std::size(Ratios) ? Ratios[index] : 1.0f;
}

/// The choices of Graphics::near_environment_detail, character_detail and object_distance, from
/// the finest.
inline constexpr std::array<u32, 7> DetailLevels{400, 200, 150, 100, 75, 50, 25};
/// The choices of Graphics::far_environment_detail: the game's own range last, longer ones before.
inline constexpr std::array<u32, 4> FarDetailLevels{400, 200, 150, 100};
/// Four times the game's distances: from there the game's frame holds several times the items.
inline constexpr u32 FourfoldDetail = 400;
/// The choices of Graphics::shadow_distance, from the nearest.
inline constexpr std::array<u32, 6> ShadowDistanceLevels{50, 75, 100, 125, 150, 200};
/// The choices of Graphics::field_of_view, from the narrowest.
inline constexpr std::array<u32, 15> FieldOfViewLevels{80,  85,  90,  95,  100, 105, 110, 115,
                                                       120, 125, 130, 135, 140, 145, 150};
/// The choices of Graphics::upscale_sharpening, from none, UpscaleSharpeningStep apart.
inline constexpr u32 UpscaleSharpeningStep = 5;
inline constexpr std::array<u32, 21> UpscaleSharpeningLevels{
    0, 5, 10, 15, 20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100};
/// The choices of Graphics::screen_shake, from none.
inline constexpr std::array<u32, 11> ScreenShakeLevels{0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
/// The choices of Display::hdr_peak_nits and hdr_paper_white_nits.
inline constexpr std::array<u32, 7> HdrPeakLevels{400, 600, 800, 1000, 1500, 2000, 4000};
inline constexpr std::array<u32, 8> HdrPaperWhiteLevels{80, 100, 120, 150, 200, 250, 300, 400};

/// What the renderer draws and how finely. A preset sets them all; "custom" is any other mix.
struct Graphics {
#ifdef GR2_HORIZON_NATIVE
    std::string preset{"custom"};
    Quality shadows{Quality::Medium};
    u32 shadow_distance{100};
    Quality fog{Quality::Original};
    Quality ambient_occlusion{Quality::Original};
    Quality motion_blur{Quality::Original};
    bool antialiasing{false};
    bool bloom{true};
    Outlines outlines{Outlines::Original};
    bool decals{true};
    bool glass_refraction{true};
    bool fog_shadows{true};
    bool half_resolution_particles{true};
#else
    std::string preset{"ps4"};
    /// The sun's shadow maps: Max and High 4096, 4096 and 8192 texels a side, Original 2048, 2048
    /// and 4096, Medium 2048 for each, Low 1024, 1024 and 2048; Off draws no shadows. Medium keeps
    /// three quarters of the game's casting distances and Low half, so smaller and farther objects
    /// cast no shadow. Max also lets a small object cast four times as far as the others do.
    Quality shadows{Quality::Original};
    /// How far the sun's shadows reach, in percent of the game's distances for the scene, a
    /// ShadowDistanceLevels entry: every casting distance, and above 100 the far shadow map's end.
    /// Above 100 the game's frame holds more casters: GamePatches gives the game room for them,
    /// and the renderer its packets. It takes effect at the next start. The Max preset sets 200,
    /// the others 100.
    u32 shadow_distance{100};
    /// The fog's grid of cells: Original 160 x 90 x 128, Medium 120 x 68 x 96, Low 80 x 45 x 64.
    Quality fog{Quality::Original};
    /// Ambient occlusion: Original at the scene's size, Medium at half its size, or Off.
    Quality ambient_occlusion{Quality::Original};
    /// Motion blur: Original with the game's samples, Low with fewer, or Off. With an upscaler on,
    /// Original blurs as Low.
    Quality motion_blur{Quality::Original};
    bool antialiasing{true};
    bool bloom{true};
    /// The world's lines and the characters' contours, the comic look's outlines.
    Outlines outlines{Outlines::Original};
    /// The world's decals: dirt, markings and posters.
    bool decals{true};
    /// Glass bends the scene behind it; without, it draws over it unbent. Water and effects bend it
    /// either way.
    bool glass_refraction{true};
    /// The volumetric fog's shafts of light from the sun's shadow.
    bool fog_shadows{true};
    /// Particles and effects draw at half the scene's size and blend into it.
    bool half_resolution_particles{false};
#endif
    /// The smoke, steam and dust effects: chimneys, steam, fires' and machines' smoke, and the
    /// player's landings, jumps, runs, dodges and slides. Poison clouds always show. It takes
    /// effect at the next start.
    bool smoke_and_dust{true};
    /// The particles' distortion passes, which bend the scene behind them. Without, their draws are
    /// left out.
    bool distortion{true};
    /// The material textures' anisotropic filtering: 0 off, else the most samples, 2 as the game.
#ifdef GR2_HORIZON_NATIVE
    u32 anisotropic_filtering{4};
#else
    u32 anisotropic_filtering{2};
#endif
    /// How far from an island of the city the game shows its detailed models in place of its low
    /// one, in percent of the game's range, a FarDetailLevels entry. GamePatches grows the game's
    /// own margins by it.
    u32 far_environment_detail{100};
    /// How far from the eye the environment's and the characters' models keep their finer meshes,
    /// in percent of the game's distances, each a DetailLevels entry. GamePatches scales the
    /// game's own level of detail distances by them.
    u32 near_environment_detail{100};
    u32 character_detail{100};
    /// How far the game draws objects, in percent of the game's distances, a DetailLevels entry.
    /// GamePatches scales two: a model is dropped once it is farther from the eye than 120 times
    /// the radius of its box, and a prop (a bench, table, chair, box, barrel or parasol) is in the
    /// frame only within about 40 m of the player on each axis, a reach that grows only as far as
    /// far_environment_detail keeps the areas. Above 100 the game's frame holds more items:
    /// GamePatches gives the game room for them. It takes effect at the next start.
    u32 object_distance{100};
    /// The gameplay cameras' field of view in percent of the game's own angle, a
    /// FieldOfViewLevels entry. Presets leave it.
    u32 field_of_view{100};
    /// How far the cameras shake, in percent of the game's own shake, a ScreenShakeLevels entry.
    /// The pad's rumble stays. Presets leave it.
    u32 screen_shake{100};
    /// The upscaler and its quality. Presets leave them.
#ifdef GR2_HORIZON_NATIVE
    Upscaler upscaler{Upscaler::Sgsr2TwoPass};
    UpscaleQuality upscale_quality{UpscaleQuality::Quality};
    /// How strongly the upscaled picture is sharpened, in percent, an UpscaleSharpeningLevels
    /// entry. 0 leaves the upscaler's picture as it is. Presets leave it.
    u32 upscale_sharpening{20};
#else
    Upscaler upscaler{Upscaler::Off};
    UpscaleQuality upscale_quality{UpscaleQuality::Quality};
    /// How strongly the upscaled picture is sharpened, in percent, an UpscaleSharpeningLevels
    /// entry. 0 leaves the upscaler's picture as it is. Presets leave it.
    u32 upscale_sharpening{0};
#endif
    /// If frame_generation is true, the FSR 3.1 of frame_generation_version makes a frame between
    /// each two of the game's, which the window shows half a frame before the later one while it
    /// is SDR. The renderer reads them when it starts. Presets leave them.
#ifdef GR2_HORIZON_NATIVE
    bool frame_generation{false};
    FrameGenerationVersion frame_generation_version{FrameGenerationVersion::Fsr314};
#else
    bool frame_generation{false};
    FrameGenerationVersion frame_generation_version{Offered(FrameGenerationVersion::Fsr316)
                                                        ? FrameGenerationVersion::Fsr316
                                                        : FrameGenerationVersion::Fsr314};
#endif
    /// How the game keeps its latency low; Reflex and Anti-Lag 2 fall back to Universal where the
    /// GPU lacks them. Presets leave it.
    LowLatency low_latency{LowLatency::Off};
    /// Whether the game draws its gravity meter with the special meter beside it, its health bar,
    /// and its crosshair and target markers. HudParts takes them. Presets leave them.
    bool hud_gravity_meter{true};
    bool hud_health_bar{true};
    bool hud_crosshair{true};
    /// Texture streaming: the device memory GR2port keeps within, in MB; 0 takes the budget the
    /// driver gives the process, or on an integrated GPU its share of RAM. With less, textures
    /// keep fewer mip levels. The Steam Deck preset sets 4 GB, the others 0.
#ifdef GR2_HORIZON_NATIVE
    u32 texture_streaming_mb{2304};
#else
    u32 texture_streaming_mb{0};
#endif
    /// If max_gpu_clock is true, the GPU keeps its top clock while the renderer's commands run, in
    /// place of the clock its governor chooses: Android's Max GPU Clock, for an Adreno that Turnip
    /// draws on. The renderer reads it when it starts. Presets leave it.
    bool max_gpu_clock{false};
    /// If pass_times is true, the renderer times each pass on the GPU and writes a line per report
    /// in the log and a row per frame in gr2port_pass_times.csv in the log folder. The renderer
    /// reads it when it starts. Presets leave it.
    bool pass_times{false};
};

/// Whether the game's frame may hold more items than at its own settings: a level of detail
/// setting of the environment at FourfoldDetail or finer, or shadows or objects that reach farther
/// than the game's. GamePatches gives the game room for them.
constexpr bool MoreItems(const Graphics& graphics) {
    return graphics.far_environment_detail >= FourfoldDetail ||
           graphics.near_environment_detail >= FourfoldDetail || graphics.shadow_distance > 100 ||
           graphics.object_distance > 100;
}

/// An integrated GPU's share of installed RAM when texture streaming takes the budget itself: the
/// RAM beyond what the game's process (a working set of about 4.2 GB) and the system keep, and
/// at least LeastRamShare.
inline constexpr u64 RamReserve = 6_GB;
inline constexpr u64 LeastRamShare = 1_GB;
constexpr u64 RamShare(u64 installed) {
    return installed > RamReserve + LeastRamShare ? installed - RamReserve : LeastRamShare;
}

struct Preset {
    std::string_view key;
    std::string_view name;
    Quality shadows;
    Quality fog;
    Quality ambient_occlusion;
    Quality motion_blur;
    bool antialiasing;
    bool bloom;
    Outlines outlines;
    bool decals;
    bool glass_refraction;
    bool fog_shadows;
    bool half_resolution_particles;
    bool smoke_and_dust{true};
    bool distortion{true};
    u32 anisotropic_filtering;
    /// The level of detail distances, a FarDetailLevels and two DetailLevels entries.
    u32 far_environment_detail{100};
    u32 near_environment_detail{100};
    u32 character_detail{100};
    /// The aspect and render size the preset also sets, or empty to leave them.
    std::string_view aspect;
    std::string_view render_size;
    /// Also sets VSync off and the gyro fixes of a device held upright, as GR2fork's Steam Deck
    /// preset does: Swap Gyro Yaw/Roll and Invert Gyro Yaw.
    bool handheld{false};
    /// The texture streaming budget in MB, 0 for Auto.
    u32 texture_streaming_mb{0};
    /// The shadow draw distance, a ShadowDistanceLevels entry, and the object draw distance, a
    /// DetailLevels entry.
    u32 shadow_distance{100};
    u32 object_distance{100};
};

/// From the cheapest to the finest; PS4 Original is the game's own.
inline constexpr std::array Presets{
    Preset{.key = "lowest",
           .name = "Lowest",
           .shadows = Quality::Off,
           .fog = Quality::Low,
           .ambient_occlusion = Quality::Off,
           .motion_blur = Quality::Off,
           .antialiasing = false,
           .bloom = false,
           .outlines = Outlines::Off,
           .decals = false,
           .glass_refraction = false,
           .fog_shadows = false,
           .half_resolution_particles = true,
           .anisotropic_filtering = 0},
    Preset{.key = "low",
           .name = "Low",
           .shadows = Quality::Low,
           .fog = Quality::Low,
           .ambient_occlusion = Quality::Off,
           .motion_blur = Quality::Off,
           .antialiasing = false,
           .bloom = true,
           .outlines = Outlines::Original,
           .decals = true,
           .glass_refraction = false,
           .fog_shadows = false,
           .half_resolution_particles = true,
           .anisotropic_filtering = 2},
#ifdef __ANDROID__
    // In the Steam Deck preset's place on Android: settings for a Snapdragon 8 Gen 2 handheld with
    // a 1080p screen, such as the Retroid Pocket 6.
    Preset{.key = "mobile",
           .name = "Mobile",
           .shadows = Quality::Lowest,
           .fog = Quality::Low,
           .ambient_occlusion = Quality::Medium,
           .motion_blur = Quality::Off,
           .antialiasing = false,
           .bloom = true,
           .outlines = Outlines::Original,
           .decals = true,
           .glass_refraction = true,
           .fog_shadows = false,
           .half_resolution_particles = true,
           .anisotropic_filtering = 0,
           .near_environment_detail = 50,
           .character_detail = 25,
           .aspect = "16:9",
           .render_size = "1080p",
           .handheld = true,
           .texture_streaming_mb = 4096,
           .shadow_distance = 50,
           .object_distance = 50},
#else
    Preset{.key = "steamdeck",
           .name = "Steam Deck",
           .shadows = Quality::Low,
           .fog = Quality::Low,
           .ambient_occlusion = Quality::Medium,
           .motion_blur = Quality::Off,
           .antialiasing = false,
           .bloom = true,
           .outlines = Outlines::Original,
           .decals = true,
           .glass_refraction = true,
           .fog_shadows = false,
           .half_resolution_particles = true,
           .anisotropic_filtering = 2,
           .aspect = "16:10",
           .render_size = "720p",
           .handheld = true,
           .texture_streaming_mb = 4096},
#endif
    Preset{.key = "medium",
           .name = "Medium",
           .shadows = Quality::Medium,
           .fog = Quality::Medium,
           .ambient_occlusion = Quality::Medium,
           .motion_blur = Quality::Low,
           .antialiasing = false,
           .bloom = true,
           .outlines = Outlines::Original,
           .decals = true,
           .glass_refraction = true,
           .fog_shadows = true,
           .half_resolution_particles = false,
           .anisotropic_filtering = 2},
    Preset{.key = "ps4",
           .name = "PS4 Original",
           .shadows = Quality::Original,
           .fog = Quality::Original,
           .ambient_occlusion = Quality::Original,
           .motion_blur = Quality::Original,
           .antialiasing = true,
           .bloom = true,
           .outlines = Outlines::Original,
           .decals = true,
           .glass_refraction = true,
           .fog_shadows = true,
           .half_resolution_particles = false,
           .anisotropic_filtering = 2},
    // Every pass, level of detail and shadow distance at its finest, and the whole texture budget.
    Preset{.key = "max",
           .name = "Max",
           .shadows = Quality::Max,
           .fog = Quality::Original,
           .ambient_occlusion = Quality::Original,
           .motion_blur = Quality::Original,
           .antialiasing = true,
           .bloom = true,
           .outlines = Outlines::Original,
           .decals = true,
           .glass_refraction = true,
           .fog_shadows = true,
           .half_resolution_particles = false,
           .anisotropic_filtering = 16,
           .far_environment_detail = FarDetailLevels.front(),
           .near_environment_detail = DetailLevels.front(),
           .character_detail = DetailLevels.front(),
           .texture_streaming_mb = 0,
           .shadow_distance = ShadowDistanceLevels.back(),
           .object_distance = DetailLevels.front()},
};

/// The preset's passes, with its key.
Graphics FromPreset(const Preset& preset);

/// The key of the preset that game and graphics match, or "custom".
std::string_view MatchPreset(const Game& game, const Graphics& graphics);

struct Values {
    Display display;
    Game game;
    Mouse mouse;
    Graphics graphics;
    OnScreen on_screen;
};

/// Any thread: the settings, read from config.json on first use.
Values Get();

/// Any thread: stores the settings and writes them to config.json, keeping its other sections.
bool Set(const Values& values);

/// Any thread: changes the stored settings with change, under the lock that Get and Set take, and
/// writes them to config.json.
bool Update(const std::function<void(Values&)>& change);

/// The settings in use, with the keys config.json holds them under, on one line.
std::string Describe();

/// Any thread: whether this run draws with the experimental speedups, as the settings had them when
/// it first asked. A change takes effect at the next start.
bool Speedups();

} // namespace Gr2Port::Settings

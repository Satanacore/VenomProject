#include "spidey_menu.h"
#include "spidey_subtitles.h"
#include "spidey_audio_out.h"
#include "spidey_bug_logger.h"
#include "spidey_paths.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>
#include <windows.h>

#include <json/json.hpp>
#include "imgui.h"

#define HLSL_CPU
#include "common/rt64_hlslpp.h"
#include "hle/rt64_application.h"
#include "render/rt64_fsr4.h"
#include "render/rt64_vi_renderer.h"

namespace {

static const std::string kSettingsPath = spidey_path("spidey_settings.json");
static const std::string kPacksDirPath = spidey_path("textures/packs");

static SpideySettings g_settings;
static void (*g_on_set_fullscreen)(bool) = nullptr;
static void (*g_on_close_menu)() = nullptr;
static bool g_theme_applied = false;
static std::string g_status_banner;
static int g_status_frames = 0;

// Dynamic Outdoor Time-of-Day state (synced with Windows local machine clock)
static std::mutex  g_tod_mtx;
static std::string g_tod_level_name;
static std::atomic<uint32_t> g_tod_screen_id{0};
static std::atomic<bool>     g_tod_is_outdoor{false};
static std::atomic<bool>     g_cutscene_30fps_lock{false};
static std::atomic<uint32_t> g_camera_cfg_gen{1};
static std::atomic<uint32_t> g_mods_cfg_gen{1};
static std::atomic<RT64::Application*> g_last_rt64_app{nullptr};

static bool spidey_is_outdoor_level_name(const std::string& raw) {
    if (raw.empty()) return true; // Default to outdoor when entering 3D gameplay (Level 1 Bank Approach)
    std::string low = raw;
    for (char& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    // Known indoor Spider-Man (2000) N64 levels:
    // l1a3/l1a4 (Bank Interior/Vault), l2a2 (Bugle Interior/Scorpion), l5a* (Sewers/Subway/Lizard/Venom),
    // l6a* (Bugle Symbiote/Mysterio), l7a* (Waterfront Warehouse/Underwater Base), l8a* (Doc Ock/Carnage/Monster Ock)
    if (low.rfind("l1a3", 0) == 0 || low.rfind("l1a4", 0) == 0 ||
        low.rfind("l2a2", 0) == 0 ||
        low.rfind("l5a",  0) == 0 || low.rfind("l6a",  0) == 0 ||
        low.rfind("l7a",  0) == 0 || low.rfind("l8a",  0) == 0 ||
        low.rfind("lca",  0) == 0 || low.rfind("lda",  0) == 0) {
        return false;
    }
    // Outdoor NYC rooftop / sky levels: l1a1, l1a2, l2a1, l3a1..l3a5, l4a1, l9a1..l9a4, lba1..lba4, lha1, dem3
    return true;
}

// Maps Windows local clock hour (0..23) -> 1=Day (6-11), 2=Afternoon (12-16), 3=Evening (17-19), 4=Night (20-5)
static int spidey_tod_stage_from_hour(int hour) {
    if (hour >= 6 && hour < 12)  return 1; // Day
    if (hour >= 12 && hour < 17) return 2; // Afternoon
    if (hour >= 17 && hour < 20) return 3; // Evening
    return 4;                              // Night
}

static uint32_t spidey_tod_stage_to_shader_mood(int stage) {
    switch (stage) {
        case 1:  return 2u; // Day (Crisp Noon Daylight)
        case 2:  return 4u; // Afternoon (Warm Golden Afternoon)
        case 3:  return 0u; // Evening (NYC Golden Sunset / Dusk)
        default: return 1u; // Night (Moonlit Midnight NYC)
    }
}

static const char* spidey_tod_stage_name(int stage) {
    switch (stage) {
        case 1:  return "Day";
        case 2:  return "Afternoon";
        case 3:  return "Evening";
        default: return "Night";
    }
}

static int spidey_tod_get_active_stage(const SpideySettings& s, SYSTEMTIME* out_st = nullptr) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    if (out_st) *out_st = st;
    if (s.time_of_day_mode >= 1 && s.time_of_day_mode <= 4) {
        return s.time_of_day_mode;
    }
    return spidey_tod_stage_from_hour(static_cast<int>(st.wHour));
}

static void set_banner(const std::string& msg) {
    g_status_banner = msg;
    g_status_frames = 180;
}

static void apply_spidey_imgui_theme() {
    if (g_theme_applied) return;
    g_theme_applied = true;

    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 8.0f;
    st.ChildRounding = 6.0f;
    st.FrameRounding = 5.0f;
    st.PopupRounding = 6.0f;
    st.GrabRounding = 4.0f;
    st.TabRounding = 5.0f;
    st.WindowBorderSize = 1.0f;
    st.FramePadding = ImVec2(8.0f, 5.0f);
    st.ItemSpacing = ImVec2(10.0f, 7.0f);

    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg]         = ImVec4(0.06f, 0.08f, 0.13f, 0.95f);
    c[ImGuiCol_ChildBg]          = ImVec4(0.09f, 0.12f, 0.19f, 0.70f);
    c[ImGuiCol_Border]           = ImVec4(0.78f, 0.14f, 0.18f, 0.55f);
    c[ImGuiCol_TitleBg]          = ImVec4(0.45f, 0.07f, 0.10f, 1.00f);
    c[ImGuiCol_TitleBgActive]    = ImVec4(0.76f, 0.11f, 0.15f, 1.00f);
    c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.32f, 0.05f, 0.08f, 0.90f);
    c[ImGuiCol_FrameBg]          = ImVec4(0.13f, 0.18f, 0.28f, 0.90f);
    c[ImGuiCol_FrameBgHovered]   = ImVec4(0.20f, 0.29f, 0.44f, 0.95f);
    c[ImGuiCol_FrameBgActive]    = ImVec4(0.24f, 0.36f, 0.56f, 1.00f);
    c[ImGuiCol_Button]           = ImVec4(0.17f, 0.32f, 0.58f, 0.92f);
    c[ImGuiCol_ButtonHovered]    = ImVec4(0.78f, 0.15f, 0.20f, 0.95f);
    c[ImGuiCol_ButtonActive]     = ImVec4(0.92f, 0.18f, 0.22f, 1.00f);
    c[ImGuiCol_Header]           = ImVec4(0.17f, 0.32f, 0.58f, 0.75f);
    c[ImGuiCol_HeaderHovered]    = ImVec4(0.78f, 0.15f, 0.20f, 0.85f);
    c[ImGuiCol_HeaderActive]     = ImVec4(0.88f, 0.18f, 0.22f, 1.00f);
    c[ImGuiCol_Tab]              = ImVec4(0.12f, 0.21f, 0.38f, 0.90f);
    c[ImGuiCol_TabHovered]       = ImVec4(0.78f, 0.14f, 0.18f, 0.92f);
    c[ImGuiCol_TabActive]        = ImVec4(0.72f, 0.12f, 0.16f, 1.00f);
    c[ImGuiCol_SliderGrab]       = ImVec4(0.86f, 0.16f, 0.20f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(1.00f, 0.28f, 0.30f, 1.00f);
    c[ImGuiCol_CheckMark]        = ImVec4(0.98f, 0.24f, 0.26f, 1.00f);
    c[ImGuiCol_TableHeaderBg]    = ImVec4(0.13f, 0.21f, 0.36f, 0.95f);
    c[ImGuiCol_TableRowBg]       = ImVec4(0.08f, 0.10f, 0.16f, 0.50f);
    c[ImGuiCol_TableRowBgAlt]    = ImVec4(0.11f, 0.14f, 0.22f, 0.55f);
}

static void push_post_process(const SpideySettings& s) {
    RT64::PostProcessParams& pp = RT64::GetPostProcessParams();
    pp.upscaleMode = static_cast<uint32_t>(std::clamp(s.screen_upscaler, 0, 4));
    pp.sharpness = std::clamp(s.sharpness, 0.0f, 1.0f);
    pp.bloomStrength = s.bloom_enabled ? std::clamp(s.bloom_strength, 0.0f, 0.60f) : 0.0f;
    pp.saturation = s.color_enhance ? std::clamp(s.saturation, 0.50f, 1.80f) : 1.0f;
    pp.contrast = s.color_enhance ? std::clamp(s.contrast, 0.75f, 1.40f) : 1.0f;
    pp.brightness = s.color_enhance ? std::clamp(s.brightness, -0.20f, 0.20f) : 0.0f;
    pp.acesToneMap = s.aces_tonemap ? 1u : 0u;
    pp.topOverscanCrop = s.overscan_mask ? std::clamp(s.top_overscan_crop, 0.0f, 0.030f) : 0.0f;
    pp.dynamicLighting = s.dynamic_lighting ? std::clamp(s.dyn_light_strength, 0.0f, 1.0f) : 0.0f;
    pp.rayTracing = s.ray_tracing ? std::clamp(s.rt_strength, 0.0f, 1.0f) : 0.0f;
    pp.lightingMood = static_cast<uint32_t>(std::clamp(s.lighting_mood, 0, 4));
    pp.noirFilter = s.noir_filter ? 1u : 0u;
    pp.spiderVerseFilter = s.spiderverse_filter ? 1u : 0u;
    pp.spiderVerseChoppyAnim = s.spiderverse_choppy_anim ? 1u : 0u;

    // When Time-of-Day Mode is ON and player is in an outdoor 3D level (CurID == 15),
    // automatically drive the outdoor lighting & sky palette from the PC machine clock (or selected ToD override)!
    if (s.time_of_day_enabled && g_tod_screen_id.load() == 15u && g_tod_is_outdoor.load()) {
        int stage = spidey_tod_get_active_stage(s);
        pp.lightingMood = spidey_tod_stage_to_shader_mood(stage);
        pp.dynamicLighting = std::max(pp.dynamicLighting, 0.72f);
    }
    spidey_audio_set_volume(s.master_volume);
    spidey_audio_set_muted(s.audio_muted);
}

static void sync_rt64_structs(
    const SpideySettings& s,
    RT64::UserConfiguration& userConfig,
    RT64::EnhancementConfiguration& enhancementConfig
) {
    // Aspect ratio
    userConfig.aspectRatio = (s.aspect_mode == 0)
        ? RT64::UserConfiguration::AspectRatio::Original
        : RT64::UserConfiguration::AspectRatio::Expand;
    userConfig.extAspectRatio = userConfig.aspectRatio;

    // Internal resolution (1x..16x relative to N64 240p native; Spider-Man uses 640x480 Hi-Res base so 16x = true 8K 5120x3840 / 6826x3840 Wide!)
    // At 12x-16x, enable 2x box downsampling + auto-cap MSAA to stay VRAM-safe while feeding crisp supersampled detail into AMD FSR 1.0.
    int eff_msaa = s.msaa_mode;
    if (s.res_scale <= 0) {
        if (s.screen_upscaler == 4) {
            // Pair Auto scale with AMD FSR 4.1.2 ML: render crisp 2x native (640x480 in 3D levels, 1280x960 in menus)
            // and let FSR 4.1.2 ML-upscale + anti-alias to display resolution without redundant 180Hz MSAA resolves!
            userConfig.resolution = RT64::UserConfiguration::Resolution::Manual;
            userConfig.resolutionMultiplier = 2.0;
            userConfig.downsampleMultiplier = 1;
            eff_msaa = 0;
        } else {
            userConfig.resolution = RT64::UserConfiguration::Resolution::WindowIntegerScale;
            userConfig.resolutionMultiplier = 2.0;
            userConfig.downsampleMultiplier = 1;
        }
    } else {
        int clamped_scale = std::clamp(s.res_scale, 1, 16);
        userConfig.resolution = RT64::UserConfiguration::Resolution::Manual;
        // Spider-Man's 640x480 menus are 2x of 320x240 3D levels; res_scale * 0.5 yields up to 8.0x native (8K 16x Ultra).
        // Use downsampleMultiplier = 1 so VideoInterfacePS performs continuous 4-tap RGSS supersampling directly
        // without redundant 8K BoxFilterCS UAV allocations or 2D HUD tile seams!
        userConfig.resolutionMultiplier = std::max(1.0, static_cast<double>(clamped_scale) * 0.5);
        userConfig.downsampleMultiplier = 1;
        if (clamped_scale >= 8) {
            eff_msaa = 0; // 4K-8K RGSS supersampling already provides ultra-clean AA without VRAM spikes or 180Hz MSAA resolves!
        } else if (clamped_scale >= 6 && eff_msaa > 1) {
            eff_msaa = 1; // Cap to 2x MSAA at 1440p+ for smooth high-FPS pacing
        }
    }

    // MSAA
    switch (eff_msaa) {
        case 0:  userConfig.antialiasing = RT64::UserConfiguration::Antialiasing::None;   break;
        case 1:  userConfig.antialiasing = RT64::UserConfiguration::Antialiasing::MSAA2X; break;
        case 3:  userConfig.antialiasing = RT64::UserConfiguration::Antialiasing::MSAA8X; break;
        default: userConfig.antialiasing = RT64::UserConfiguration::Antialiasing::MSAA4X; break;
    }

    userConfig.displayBuffering = s.triple_buffering
        ? RT64::UserConfiguration::DisplayBuffering::Triple
        : RT64::UserConfiguration::DisplayBuffering::Double;

    userConfig.filtering = (s.screen_upscaler == 3)
        ? RT64::UserConfiguration::Filtering::Nearest
        : RT64::UserConfiguration::Filtering::Linear;

    userConfig.upscale2D = RT64::UserConfiguration::Upscale2D::ScaledOnly;
    userConfig.threePointFiltering = false;
    userConfig.internalColorFormat = RT64::UserConfiguration::InternalColorFormat::Standard;

    // RT64 Native 3D High-Framerate Frame Generation (30Hz Logic -> 60/120/180/240+ FPS Interpolation)
    // Temporarily clamp to stock N64 30 FPS during cutscenes / scripted CPlayer movement.
    const int effective_fg = g_cutscene_30fps_lock.load(std::memory_order_relaxed) ? 0 : s.frame_gen_mode;
    switch (effective_fg) {
        case 0: // Off (Native 30 FPS)
            userConfig.refreshRate = RT64::UserConfiguration::RefreshRate::Original;
            userConfig.refreshRateTarget = 30;
            enhancementConfig.presentation.mode = RT64::EnhancementConfiguration::Presentation::Mode::Console;
            break;
        case 1: // 60 FPS (2x Interpolation)
            userConfig.refreshRate = RT64::UserConfiguration::RefreshRate::Manual;
            userConfig.refreshRateTarget = 60;
            enhancementConfig.presentation.mode = RT64::EnhancementConfiguration::Presentation::Mode::SkipBuffering;
            break;
        case 2: // 120 FPS (4x Interpolation)
            userConfig.refreshRate = RT64::UserConfiguration::RefreshRate::Manual;
            userConfig.refreshRateTarget = 120;
            enhancementConfig.presentation.mode = RT64::EnhancementConfiguration::Presentation::Mode::SkipBuffering;
            break;
        case 3: // 180 FPS (6x Interpolation)
            userConfig.refreshRate = RT64::UserConfiguration::RefreshRate::Manual;
            userConfig.refreshRateTarget = 180;
            enhancementConfig.presentation.mode = RT64::EnhancementConfiguration::Presentation::Mode::SkipBuffering;
            break;
        case 4: // 240 FPS (8x Interpolation)
            userConfig.refreshRate = RT64::UserConfiguration::RefreshRate::Manual;
            userConfig.refreshRateTarget = 240;
            enhancementConfig.presentation.mode = RT64::EnhancementConfiguration::Presentation::Mode::SkipBuffering;
            break;
        default: // 5: Auto Monitor Refresh Rate
            userConfig.refreshRate = RT64::UserConfiguration::RefreshRate::Display;
            userConfig.refreshRateTarget = 120;
            enhancementConfig.presentation.mode = RT64::EnhancementConfiguration::Presentation::Mode::SkipBuffering;
            break;
    }

    enhancementConfig.presentation.removeBlackBorders = s.remove_black_borders;
    enhancementConfig.textureLOD.scale = true;
}

static size_t reload_hd_texture_packs(RT64::Application* app) {
    if (!app || !app->textureCache) return 0;
    std::filesystem::path packsDir(kPacksDirPath);
    std::vector<RT64::ReplacementDirectory> dirs;
    if (std::filesystem::exists(packsDir) && std::filesystem::is_directory(packsDir)) {
        for (const auto& entry : std::filesystem::directory_iterator(packsDir)) {
            auto ext = entry.path().extension().string();
            if (entry.is_directory() || ext == ".rtz" || ext == ".zip") {
                dirs.emplace_back(entry.path());
            }
        }
    }
    if (!dirs.empty()) {
        app->textureCache->loadReplacementDirectories(dirs);
    }
    return dirs.size();
}

} // namespace

SpideySettings& spidey_settings_get() {
    return g_settings;
}

void spidey_settings_reset_graphics(SpideySettings& s) {
    s.aspect_mode = 1;
    s.draw_distance_mult = 1.0f;
    s.res_scale = 0;
    s.msaa_mode = 1;
    s.triple_buffering = true;
    s.remove_black_borders = true;
    s.frame_gen_mode = 5;
    s.screen_upscaler = 4;
    s.ai_4x_textures = true;
    s.sharpness = 0.60f;
    s.aces_tonemap = true;
    s.bloom_enabled = true;
    s.bloom_strength = 0.18f;
    s.color_enhance = true;
    s.saturation = 1.22f;
    s.contrast = 1.05f;
    s.brightness = 0.01f;
    s.overscan_mask = true;
    s.top_overscan_crop = 0.014f;
    s.ray_tracing = true;
    s.rt_strength = 0.55f;
    s.dynamic_lighting = true;
    s.dyn_light_strength = 0.65f;
    s.lighting_mood = 0;
    s.time_of_day_enabled = false;
    s.time_of_day_mode = 0;
}

bool spidey_settings_load() {
    std::ifstream in(kSettingsPath);
    if (!in.is_open()) {
        push_post_process(g_settings);
        spidey_input_set_config(g_settings.controller);
        return false;
    }

    try {
        nlohmann::json j;
        in >> j;

        g_settings.fullscreen          = j.value("fullscreen", g_settings.fullscreen);
        g_settings.aspect_mode         = std::clamp(j.value("aspect_mode", g_settings.aspect_mode), 0, 1);
        g_settings.draw_distance_mult  = std::clamp(j.value("draw_distance_mult", g_settings.draw_distance_mult), 1.0f, 2.5f);
        g_settings.res_scale           = std::clamp(j.value("res_scale", g_settings.res_scale), 0, 16);
        g_settings.msaa_mode           = std::clamp(j.value("msaa_mode", g_settings.msaa_mode), 0, 3);
        g_settings.triple_buffering    = j.value("triple_buffering", g_settings.triple_buffering);
        g_settings.remove_black_borders= j.value("remove_black_borders", g_settings.remove_black_borders);

        g_settings.frame_gen_mode      = std::clamp(j.value("frame_gen_mode", g_settings.frame_gen_mode), 0, 5);
        g_settings.screen_upscaler     = std::clamp(j.value("screen_upscaler", g_settings.screen_upscaler), 0, 4);
        g_settings.ai_4x_textures      = j.value("ai_4x_textures", g_settings.ai_4x_textures);
        g_settings.sharpness           = std::clamp(j.value("sharpness", g_settings.sharpness), 0.0f, 1.0f);

        g_settings.aces_tonemap        = j.value("aces_tonemap", g_settings.aces_tonemap);
        g_settings.bloom_enabled       = j.value("bloom_enabled", g_settings.bloom_enabled);
        g_settings.bloom_strength      = std::clamp(j.value("bloom_strength", g_settings.bloom_strength), 0.0f, 0.60f);
        g_settings.color_enhance       = j.value("color_enhance", g_settings.color_enhance);
        g_settings.saturation          = std::clamp(j.value("saturation", g_settings.saturation), 0.50f, 1.80f);
        g_settings.contrast            = std::clamp(j.value("contrast", g_settings.contrast), 0.75f, 1.40f);
        g_settings.brightness          = std::clamp(j.value("brightness", g_settings.brightness), -0.20f, 0.20f);
        g_settings.overscan_mask       = j.value("overscan_mask", g_settings.overscan_mask);
        g_settings.top_overscan_crop   = std::clamp(j.value("top_overscan_crop", g_settings.top_overscan_crop), 0.0f, 0.030f);
        g_settings.ray_tracing         = j.value("ray_tracing", g_settings.ray_tracing);
        g_settings.rt_strength         = std::clamp(j.value("rt_strength", g_settings.rt_strength), 0.0f, 1.0f);
        g_settings.dynamic_lighting    = j.value("dynamic_lighting", g_settings.dynamic_lighting);
        g_settings.dyn_light_strength  = std::clamp(j.value("dyn_light_strength", g_settings.dyn_light_strength), 0.0f, 1.0f);
        g_settings.lighting_mood       = std::clamp(j.value("lighting_mood", g_settings.lighting_mood), 0, 4);
        g_settings.time_of_day_enabled = j.value("time_of_day_enabled", g_settings.time_of_day_enabled);
        g_settings.time_of_day_mode    = std::clamp(j.value("time_of_day_mode", g_settings.time_of_day_mode), 0, 4);
        g_settings.master_volume       = std::clamp(j.value("master_volume", g_settings.master_volume), 0.0f, 1.0f);
        g_settings.audio_muted         = j.value("audio_muted", g_settings.audio_muted);
        g_settings.black_venom             = j.value("black_venom", g_settings.black_venom);
        g_settings.subtitles_enabled       = j.value("subtitles_enabled", g_settings.subtitles_enabled);
        g_settings.noir_filter             = j.value("noir_filter", g_settings.noir_filter);
        g_settings.spiderverse_filter      = j.value("spiderverse_filter", g_settings.spiderverse_filter);
        g_settings.spiderverse_choppy_anim = j.value("spiderverse_choppy_anim", g_settings.spiderverse_choppy_anim);

        if (j.contains("controller") && j["controller"].is_object()) {
            const auto& jc = j["controller"];
            g_settings.controller.left_deadzone         = std::clamp(jc.value("left_deadzone", g_settings.controller.left_deadzone), 0.05f, 0.45f);
            g_settings.controller.invert_y              = jc.value("invert_y", g_settings.controller.invert_y);
            g_settings.controller.right_stick_c_buttons = jc.value("right_stick_c_buttons", g_settings.controller.right_stick_c_buttons);
            g_settings.controller.rumble_enabled        = jc.value("rumble_enabled", g_settings.controller.rumble_enabled);
            g_settings.controller.rumble_strength       = std::clamp(jc.value("rumble_strength", g_settings.controller.rumble_strength), 0.0f, 1.0f);

            if (jc.contains("primary") && jc["primary"].is_array() && jc["primary"].size() == SPIDEY_ACT_COUNT) {
                for (int i = 0; i < SPIDEY_ACT_COUNT; ++i) {
                    int v = jc["primary"][i].get<int>();
                    if (v >= PAD_NONE && v < PAD_INPUT_COUNT) g_settings.controller.primary[i] = v;
                }
            }
            if (jc.contains("secondary") && jc["secondary"].is_array() && jc["secondary"].size() == SPIDEY_ACT_COUNT) {
                for (int i = 0; i < SPIDEY_ACT_COUNT; ++i) {
                    int v = jc["secondary"][i].get<int>();
                    if (v >= PAD_NONE && v < PAD_INPUT_COUNT) g_settings.controller.secondary[i] = v;
                }
            }
        }
    } catch (...) {
        // Fall back to defaults on malformed JSON
    }

    push_post_process(g_settings);
    spidey_input_set_config(g_settings.controller);
    spidey_camera_bump_config_gen();
    spidey_mods_bump_config_gen();
    printf("[SpideySettings] Loaded settings from %s\n", kSettingsPath.c_str());
    fflush(stdout);
    return true;
}

bool spidey_settings_save() {
    g_settings.controller = spidey_input_get_config();

    nlohmann::json j;
    j["fullscreen"]           = g_settings.fullscreen;
    j["aspect_mode"]          = g_settings.aspect_mode;
    j["draw_distance_mult"]   = g_settings.draw_distance_mult;
    j["res_scale"]            = g_settings.res_scale;
    j["msaa_mode"]            = g_settings.msaa_mode;
    j["triple_buffering"]     = g_settings.triple_buffering;
    j["remove_black_borders"] = g_settings.remove_black_borders;

    j["frame_gen_mode"]       = g_settings.frame_gen_mode;
    j["screen_upscaler"]      = g_settings.screen_upscaler;
    j["ai_4x_textures"]       = g_settings.ai_4x_textures;
    j["sharpness"]            = g_settings.sharpness;

    j["aces_tonemap"]         = g_settings.aces_tonemap;
    j["bloom_enabled"]        = g_settings.bloom_enabled;
    j["bloom_strength"]       = g_settings.bloom_strength;
    j["color_enhance"]        = g_settings.color_enhance;
    j["saturation"]           = g_settings.saturation;
    j["contrast"]             = g_settings.contrast;
    j["brightness"]           = g_settings.brightness;
    j["overscan_mask"]        = g_settings.overscan_mask;
    j["top_overscan_crop"]    = g_settings.top_overscan_crop;
    j["ray_tracing"]          = g_settings.ray_tracing;
    j["rt_strength"]          = g_settings.rt_strength;
    j["dynamic_lighting"]     = g_settings.dynamic_lighting;
    j["dyn_light_strength"]   = g_settings.dyn_light_strength;
    j["lighting_mood"]        = g_settings.lighting_mood;
    j["time_of_day_enabled"]  = g_settings.time_of_day_enabled;
    j["time_of_day_mode"]     = g_settings.time_of_day_mode;
    j["master_volume"]        = g_settings.master_volume;
    j["audio_muted"]          = g_settings.audio_muted;
    j["black_venom"]             = g_settings.black_venom;
    j["subtitles_enabled"]       = g_settings.subtitles_enabled;
    j["noir_filter"]             = g_settings.noir_filter;
    j["spiderverse_filter"]      = g_settings.spiderverse_filter;
    j["spiderverse_choppy_anim"] = g_settings.spiderverse_choppy_anim;

    nlohmann::json jc;
    jc["left_deadzone"]         = g_settings.controller.left_deadzone;
    jc["invert_y"]              = g_settings.controller.invert_y;
    jc["right_stick_c_buttons"] = g_settings.controller.right_stick_c_buttons;
    jc["rumble_enabled"]        = g_settings.controller.rumble_enabled;
    jc["rumble_strength"]       = g_settings.controller.rumble_strength;

    nlohmann::json jp = nlohmann::json::array();
    nlohmann::json js = nlohmann::json::array();
    for (int i = 0; i < SPIDEY_ACT_COUNT; ++i) {
        jp.push_back(g_settings.controller.primary[i]);
        js.push_back(g_settings.controller.secondary[i]);
    }
    jc["primary"]   = jp;
    jc["secondary"] = js;
    j["controller"] = jc;

    std::ofstream out(kSettingsPath);
    if (!out.is_open()) {
        spidey_buglog_write(SPIDEY_LOG_ERROR, "MENU", "Failed to save spidey_settings.json!");
        return false;
    }
    out << j.dump(2) << std::endl;
    spidey_buglog_write(SPIDEY_LOG_INFO, "MENU",
        "Saved settings: Fullscreen=%d Aspect=%d DrawDist=%.2fx ResScale=%dx Upscaler=%d MSAA=%d FG=%d RT=%d(%.2f) DynLight=%d(%.2f) Mood=%d 4xAI=%d BlackVenom=%d",
        (int)g_settings.fullscreen, g_settings.aspect_mode, g_settings.draw_distance_mult,
        g_settings.res_scale, g_settings.screen_upscaler, g_settings.msaa_mode,
        g_settings.frame_gen_mode, (int)g_settings.ray_tracing, g_settings.rt_strength,
        (int)g_settings.dynamic_lighting, g_settings.dyn_light_strength, g_settings.lighting_mood,
        (int)g_settings.ai_4x_textures, (int)g_settings.black_venom);
    return true;
}

void spidey_tod_set_level_name(const char* name) {
    if (!name || !name[0]) return;
    bool outdoor = spidey_is_outdoor_level_name(name);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(g_tod_mtx);
        if (g_tod_level_name != name) {
            g_tod_level_name = name;
            changed = true;
        }
    }
    g_tod_is_outdoor.store(outdoor);
    if (changed) {
        spidey_buglog_write(SPIDEY_LOG_INFO, "TOD", "Level loaded: '%s' -> %s", name, outdoor ? "OUTDOOR" : "INDOOR");
    }
    if (g_settings.time_of_day_enabled) {
        push_post_process(g_settings);
    }
}

void spidey_tod_update(uint32_t cur_screen_id) {
    uint32_t prev_scr = g_tod_screen_id.exchange(cur_screen_id);
    if (cur_screen_id == 15u && prev_scr != 15u) {
        // Ensure outdoor flag is initialized cleanly on entering 3D gameplay
        std::lock_guard<std::mutex> lk(g_tod_mtx);
        g_tod_is_outdoor.store(spidey_is_outdoor_level_name(g_tod_level_name));
    }
    static int s_tod_tick = 0;
    if (prev_scr != cur_screen_id || (++s_tod_tick >= 30)) {
        s_tod_tick = 0;
        if (g_settings.time_of_day_enabled) {
            push_post_process(g_settings);
        }
    }
}

uint32_t spidey_get_current_screen_id() {
    return g_tod_screen_id.load(std::memory_order_relaxed);
}

uint32_t spidey_camera_get_config_gen() {
    return g_camera_cfg_gen.load(std::memory_order_acquire);
}

void spidey_camera_bump_config_gen() {
    g_camera_cfg_gen.fetch_add(1u, std::memory_order_acq_rel);
}

uint32_t spidey_mods_get_config_gen() {
    return g_mods_cfg_gen.load(std::memory_order_acquire);
}

void spidey_mods_bump_config_gen() {
    g_mods_cfg_gen.fetch_add(1u, std::memory_order_acq_rel);
}

void spidey_settings_apply_to_rt64(RT64::Application* app, bool apply_rt64_update) {
    push_post_process(g_settings);
    spidey_input_set_config(g_settings.controller);
    if (!app) return;
    g_last_rt64_app.store(app, std::memory_order_release);

    sync_rt64_structs(g_settings, app->userConfig, app->enhancementConfig);
    if (app->textureCache) {
        app->textureCache->textureMap.replacementMapEnabled = g_settings.ai_4x_textures;
    }
    if (apply_rt64_update) {
        app->updateUserConfig(true);
        app->updateEnhancementConfig();
        app->setHudOverlayEnabled(g_settings.subtitles_enabled);
    }
}

void spidey_set_cutscene_30fps_lock(bool active) {
    // Keep simulation at authentic 30Hz without mutating RT64's live UserConfiguration
    // from the N64 CPU thread (prevents cross-thread BufferUploader crashes on cutscene triggers
    // and eliminates 30 FPS / 50ms opening-cutscene stuttering).
    g_cutscene_30fps_lock.store(false, std::memory_order_release);
    (void)active;
}

bool spidey_get_cutscene_30fps_lock() {
    return g_cutscene_30fps_lock.load(std::memory_order_relaxed);
}

void spidey_menu_set_fullscreen_callback(void (*cb)(bool)) {
    g_on_set_fullscreen = cb;
}

void spidey_menu_set_close_callback(void (*cb)()) {
    g_on_close_menu = cb;
}

void spidey_menu_draw(
    RT64::Application* app,
    RT64::UserConfiguration& userConfig,
    RT64::EnhancementConfiguration& enhancementConfig,
    bool& genConfigChanged,
    bool& resConfigChanged,
    bool& enhanceConfigChanged
) {
    apply_spidey_imgui_theme();

    bool dirty = false;
    if (spidey_input_consume_remap_completed()) {
        g_settings.controller = spidey_input_get_config();
        spidey_settings_save();
        set_banner("Controller mapping updated and saved!");
    }

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (spidey_input_is_remapping()) {
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
    } else {
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    }
    ImVec2 center(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
    ImGui::SetNextWindowPos(center, ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(760.0f, 560.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(620.0f, 440.0f), ImVec2(1140.0f, 860.0f));

    bool keep_open = true;
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse;
    if (!ImGui::Begin("Spider-Man (2000) HD  |  Graphics, Upscaling & Controls  [F2]", &keep_open, flags)) {
        ImGui::End();
        if (!keep_open && g_on_close_menu) g_on_close_menu();
        return;
    }

    // Header telemetry bar (reads RT64's true interpolated present frame rate!)
    double live_fps = io.Framerate;
    if (app && app->presentQueue) {
        double avg_ms = app->presentQueue->presentProfiler.average();
        if (avg_ms > 0.1) live_fps = 1000.0 / avg_ms;
    }
    const char* upscaler_short[] = { "AMD FSR 1.0", "Lanczos-2 + CAS", "Linear + CAS", "Crisp Pixel", "AMD FSR 4.1.2 ML" };
    const char* fg_short[]       = { "Off (30 FPS)", "60 FPS (2x)", "120 FPS (4x)", "180 FPS (6x)", "240 FPS (8x)", "Auto Refresh" };
    ImGui::TextColored(
        ImVec4(0.95f, 0.80f, 0.30f, 1.0f),
        "Live Output: %.1f FPS   |   Upscaler: %s   |   Frame Gen: %s   |   4x AI Tex: %s",
        live_fps,
        upscaler_short[std::clamp(g_settings.screen_upscaler, 0, 4)],
        fg_short[std::clamp(g_settings.frame_gen_mode, 0, 5)],
        g_settings.ai_4x_textures ? "ON" : "OFF"
    );
    ImGui::TextDisabled("F2 / Home / Back+Start: Menu  |  F11 / Alt+Enter: Fullscreen  |  F6: 4x AI Tex  |  F1: RT64 Dev");
    ImGui::Separator();

    if (ImGui::BeginTabBar("##SpideySettingsTabs")) {
        // =====================================================================
        // TAB 0: QUICK GRAPHICS TOGGLES (EVERY ENHANCEMENT ON / OFF IN 1 CLICK!)
        // =====================================================================
        if (ImGui::BeginTabItem("  Graphics Toggles  ")) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "Master A/B Comparison  (Switch All HD Enhancements Live!)");

            if (ImGui::Button("Enable All HD Remaster Enhancements", ImVec2(275.0f, 30.0f))) {
                spidey_settings_reset_graphics(g_settings);
                sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                push_post_process(g_settings);
                if (app && app->textureCache) app->textureCache->textureMap.replacementMapEnabled = g_settings.ai_4x_textures;
                if (app && app->sharedQueueResources) app->sharedQueueResources->screenTransitionClearFrames.store(6);
                spidey_camera_bump_config_gen();
                genConfigChanged = true; resConfigChanged = true; enhanceConfigChanged = true; dirty = true;
                set_banner("All HD Remaster enhancements enabled!");
            }
            ImGui::SameLine();
            if (ImGui::Button("Disable All (Pure Original N64 Look)", ImVec2(275.0f, 30.0f))) {
                g_settings.aspect_mode = 0;
                g_settings.draw_distance_mult = 1.0f;
                g_settings.res_scale = 2;
                g_settings.msaa_mode = 0;
                g_settings.frame_gen_mode = 0;
                g_settings.screen_upscaler = 3;
                g_settings.sharpness = 0.0f;
                g_settings.ai_4x_textures = false;
                g_settings.aces_tonemap = false;
                g_settings.bloom_enabled = false;
                g_settings.color_enhance = false;
                g_settings.overscan_mask = false;
                g_settings.remove_black_borders = false;
                g_settings.ray_tracing = false;
                g_settings.dynamic_lighting = false;
                sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                push_post_process(g_settings);
                if (app && app->textureCache) app->textureCache->textureMap.replacementMapEnabled = false;
                if (app && app->sharedQueueResources) app->sharedQueueResources->screenTransitionClearFrames.store(6);
                spidey_camera_bump_config_gen();
                genConfigChanged = true; resConfigChanged = true; enhanceConfigChanged = true; dirty = true;
                set_banner("Switched to Pure Original N64 visuals (all HD enhancements OFF).");
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Two-column grid of every graphics feature ON/OFF toggle
            if (ImGui::BeginTable("##SpideyToggleGrid", 2, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.55f, 1.0f), "Rendering & Upscaling");

                bool fsr4_on = (g_settings.screen_upscaler == 4);
                if (ImGui::Checkbox("AMD FSR 4.1.2 ML Upscaler (SDK v2.4)", &fsr4_on)) {
                    g_settings.screen_upscaler = fsr4_on ? 4 : 0;
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    push_post_process(g_settings);
                    genConfigChanged = true; dirty = true;
                }

                bool fsr_on = (g_settings.screen_upscaler == 0 || g_settings.screen_upscaler == 4);
                if (ImGui::Checkbox("AMD FSR 1.0 Spatial Fallback (EASU+RCAS)", &fsr_on)) {
                    g_settings.screen_upscaler = fsr_on ? 0 : 2;
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    push_post_process(g_settings);
                    genConfigChanged = true; dirty = true;
                }

                bool fg_on = (g_settings.frame_gen_mode != 0);
                if (ImGui::Checkbox("High-FPS 3D Frame Generation (60-240Hz)", &fg_on)) {
                    g_settings.frame_gen_mode = fg_on ? 5 : 0;
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    genConfigChanged = true; enhanceConfigChanged = true; dirty = true;
                }

                if (ImGui::Checkbox("4x GPU AI Neural Textures  [F6]", &g_settings.ai_4x_textures)) {
                    if (app && app->textureCache) app->textureCache->textureMap.replacementMapEnabled = g_settings.ai_4x_textures;
                    dirty = true;
                }

                bool wide_on = (g_settings.aspect_mode == 1);
                if (ImGui::Checkbox("16:9 Widescreen Mode (True Expand)", &wide_on)) {
                    g_settings.aspect_mode = wide_on ? 1 : 0;
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    if (app && app->sharedQueueResources) {
                        app->sharedQueueResources->screenTransitionClearFrames.store(6);
                    }
                    spidey_camera_bump_config_gen();
                    genConfigChanged = true; resConfigChanged = true; enhanceConfigChanged = true; dirty = true;
                    set_banner(wide_on ? "16:9 Widescreen Mode ON (Live Expand)" : "4:3 Original N64 Mode ON (Live)");
                }

                bool msaa_on = (g_settings.msaa_mode > 0);
                if (ImGui::Checkbox("MSAA Anti-Aliasing (2x)", &msaa_on)) {
                    auto prevAA = userConfig.antialiasing;
                    g_settings.msaa_mode = msaa_on ? 1 : 0;
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    if (userConfig.antialiasing != prevAA) resConfigChanged = true;
                    dirty = true;
                }

                bool fs = g_settings.fullscreen;
                if (ImGui::Checkbox("Borderless Fullscreen  [F11]", &fs)) {
                    g_settings.fullscreen = fs;
                    if (g_on_set_fullscreen) g_on_set_fullscreen(fs);
                    dirty = true;
                }

                ImGui::TableSetColumnIndex(1);
                ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.55f, 1.0f), "Ray-Tracing, Dynamic Lighting & Post-FX");

                if (ImGui::Checkbox("Ray-Traced Reflections & RTGI Bounce", &g_settings.ray_tracing)) {
                    push_post_process(g_settings); dirty = true;
                }
                if (ImGui::Checkbox("Dynamic 3D Lighting, Specular & Rim", &g_settings.dynamic_lighting)) {
                    push_post_process(g_settings); dirty = true;
                }
                if (ImGui::Checkbox("ACES Filmic Tone Mapping", &g_settings.aces_tonemap)) {
                    push_post_process(g_settings); dirty = true;
                }
                if (ImGui::Checkbox("Atmospheric Highlight Bloom", &g_settings.bloom_enabled)) {
                    push_post_process(g_settings); dirty = true;
                }
                if (ImGui::Checkbox("Enhanced Vibrance & Contrast Grading", &g_settings.color_enhance)) {
                    push_post_process(g_settings); dirty = true;
                }
                if (ImGui::Checkbox("Top Overscan Scanline Artifact Mask", &g_settings.overscan_mask)) {
                    push_post_process(g_settings); dirty = true;
                }
                if (ImGui::Checkbox("Remove Black VI Borders", &g_settings.remove_black_borders)) {
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    enhanceConfigChanged = true; dirty = true;
                }
                if (ImGui::Checkbox("Triple Buffering (Smooth Frame Pacing)", &g_settings.triple_buffering)) {
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    genConfigChanged = true; dirty = true;
                }

                ImGui::EndTable();
            }

            ImGui::Spacing();
            {
                SYSTEMTIME st{};
                int active_stage = spidey_tod_get_active_stage(g_settings, &st);
                bool in_outdoor = (g_tod_screen_id.load() == 15u && g_tod_is_outdoor.load());
                int hr12 = st.wHour % 12; if (hr12 == 0) hr12 = 12;
                const char* ampm = (st.wHour >= 12) ? "PM" : "AM";

                if (g_settings.time_of_day_enabled) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.56f, 0.28f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.68f, 0.36f, 1.0f));
                }
                char tod_btn[96];
                snprintf(tod_btn, sizeof(tod_btn), "Time of Day Mode (Outdoor Levels): %s##tod_q",
                    g_settings.time_of_day_enabled ? "ON" : "OFF");
                if (ImGui::Button(tod_btn, ImVec2(315.0f, 28.0f))) {
                    g_settings.time_of_day_enabled = !g_settings.time_of_day_enabled;
                    push_post_process(g_settings); dirty = true;
                    set_banner(g_settings.time_of_day_enabled
                        ? (std::string("Time of Day Mode ON -> ") + spidey_tod_stage_name(active_stage) + " (Outdoor Levels)")
                        : "Time of Day Mode OFF (using manual Lighting Mood).");
                }
                if (g_settings.time_of_day_enabled) ImGui::PopStyleColor(2);

                ImGui::SameLine();
                const char* tod_items[] = { "Auto (PC Clock)", "Day (6AM-12PM)", "Afternoon (12PM-5PM)", "Evening (5PM-8PM)", "Night (8PM-6AM)" };
                ImGui::SetNextItemWidth(205.0f);
                ImGui::BeginDisabled(!g_settings.time_of_day_enabled);
                if (ImGui::Combo("##tod_mode_q", &g_settings.time_of_day_mode, tod_items, 5)) {
                    push_post_process(g_settings); dirty = true;
                }
                ImGui::EndDisabled();

                ImGui::TextColored(
                    g_settings.time_of_day_enabled ? ImVec4(0.45f, 0.95f, 0.62f, 1.0f) : ImVec4(0.65f, 0.70f, 0.78f, 1.0f),
                    "PC Clock: %d:%02d %s  ->  %s   |   Status: %s",
                    hr12, (int)st.wMinute, ampm,
                    spidey_tod_stage_name(active_stage),
                    !g_settings.time_of_day_enabled ? "Off (Manual Mood)"
                        : (in_outdoor ? "ACTIVE (Outdoor NYC Level)" : "Standby (Menu / Indoor Level)")
                );
            }

            ImGui::Spacing();
            const char* mood_items_q[] = { "Evening / NYC Golden Sunset", "Night / Midnight Venom", "Day / Crisp Noon", "Cyber Neon Night", "Warm Golden Afternoon" };
            ImGui::SetNextItemWidth(260.0f);
            ImGui::BeginDisabled(g_settings.time_of_day_enabled && g_tod_screen_id.load() == 15u && g_tod_is_outdoor.load());
            if (ImGui::Combo("Manual Lighting Mood", &g_settings.lighting_mood, mood_items_q, 5)) {
                push_post_process(g_settings); dirty = true;
            }
            ImGui::EndDisabled();

            ImGui::Spacing();
            {
                SpideyAudioStats ast = spidey_audio_get_stats();
                int vol_pct = static_cast<int>(g_settings.master_volume * 100.0f + 0.5f);
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::SliderInt("Master Audio Volume", &vol_pct, 0, 100, "%d%%")) {
                    g_settings.master_volume = vol_pct * 0.01f;
                    push_post_process(g_settings); dirty = true;
                }
                ImGui::SameLine();
                if (ImGui::Checkbox("Mute Audio", &g_settings.audio_muted)) {
                    push_post_process(g_settings); dirty = true;
                }
                ImGui::SameLine();
                ImGui::TextColored(
                    ast.device_active ? ImVec4(0.42f, 0.94f, 0.58f, 1.0f) : ImVec4(1.0f, 0.65f, 0.30f, 1.0f),
                    "(%s @ %uHz)", ast.backend, ast.out_freq);
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::TextDisabled("Quick 1x-16x + AMD FSR Scale:");
            const int q_scales[] = { 0, 2, 4, 8, 12, 16 };
            const char* q_lbls[] = { "Auto", "2x", "4x (1080p)", "8x (4K)", "12x (6K)", "16x (8K Ultra)" };
            for (int qi = 0; qi < 6; ++qi) {
                ImGui::SameLine();
                bool active = (g_settings.res_scale == q_scales[qi]);
                if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.84f, 0.14f, 0.18f, 1.0f));
                if (ImGui::SmallButton((std::string(q_lbls[qi]) + "##tg").c_str())) {
                    g_settings.res_scale = q_scales[qi];
                    if (q_scales[qi] >= 8) g_settings.msaa_mode = 0;
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    push_post_process(g_settings);
                    resConfigChanged = true; dirty = true;
                }
                if (active) ImGui::PopStyleColor();
            }

            ImGui::EndTabItem();
        }

        // =====================================================================
        // TAB 1: DISPLAY
        // =====================================================================
        if (ImGui::BeginTabItem("  Display  ")) {
            ImGui::Spacing();

            bool fs = g_settings.fullscreen;
            if (ImGui::Checkbox("Borderless Fullscreen Mode  (F11 / Alt+Enter)", &fs)) {
                g_settings.fullscreen = fs;
                if (g_on_set_fullscreen) g_on_set_fullscreen(fs);
                dirty = true;
                set_banner(fs ? "Switched to Borderless Fullscreen" : "Switched to Windowed Mode");
            }

            ImGui::Spacing();
            {
                bool wide_on = (g_settings.aspect_mode == 1);
                if (ImGui::Checkbox("16:9 Widescreen Mode (True Expand)", &wide_on)) {
                    g_settings.aspect_mode = wide_on ? 1 : 0;
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    if (app && app->sharedQueueResources) {
                        app->sharedQueueResources->screenTransitionClearFrames.store(6);
                    }
                    spidey_camera_bump_config_gen();
                    genConfigChanged = true;
                    resConfigChanged = true;
                    enhanceConfigChanged = true;
                    dirty = true;
                    set_banner(wide_on ? "16:9 Widescreen Mode ON (Live Expand)" : "4:3 Original N64 Mode ON (Live)");
                }
                ImGui::SameLine();
                ImGui::TextColored(
                    wide_on ? ImVec4(0.42f, 0.94f, 0.58f, 1.0f) : ImVec4(0.75f, 0.78f, 0.86f, 1.0f),
                    "(%s - Live)", wide_on ? "16:9 Widescreen" : "4:3 Original N64");
            }

            // Draw Distance & Atmospheric Fog Scaling
            {
                const float dd_vals[] = { 1.0f, 1.5f, 2.0f, 2.5f };
                const char* dd_items[] = {
                    "1.0x  (Vanilla N64 Fog & Clip Distance)",
                    "1.5x  (Extended Rooftop Horizon + Smooth Fog)",
                    "2.0x  (Far NYC Skyline + Smooth Fog)",
                    "2.5x  (Max Horizon + Smooth Fog)"
                };
                int dd_idx = 0;
                float best_diff = 99.0f;
                for (int di = 0; di < 4; ++di) {
                    float d = std::abs(g_settings.draw_distance_mult - dd_vals[di]);
                    if (d < best_diff) { best_diff = d; dd_idx = di; }
                }
                if (ImGui::Combo("Draw Distance & Fog Range", &dd_idx, dd_items, 4)) {
                    g_settings.draw_distance_mult = dd_vals[dd_idx];
                    spidey_camera_bump_config_gen();
                    dirty = true;
                    char bmsg[96];
                    snprintf(bmsg, sizeof(bmsg), "Draw Distance & Fog scaled to %.1fx", g_settings.draw_distance_mult);
                    set_banner(bmsg);
                }
            }
            ImGui::TextDisabled("Pushes far clip & atmospheric fog outward proportionally so rooftops fade smoothly.");
            ImGui::Spacing();

            // 1x..16x Internal Resolution Upscaler (with Auto + quick buttons up to 16x 8K + AMD FSR 1.0)
            char scale_lbl[96];
            if (g_settings.res_scale <= 0) {
                snprintf(scale_lbl, sizeof(scale_lbl), "Auto (Window Integer Scale - Recommended)");
            } else {
                int out_h = std::max(480, g_settings.res_scale * 240);
                int out_w = (g_settings.aspect_mode == 1) ? ((out_h * 16) / 9) : ((out_h * 4) / 3);
                snprintf(scale_lbl, sizeof(scale_lbl), "%dx  (%dx%d%s)", g_settings.res_scale, out_w, out_h,
                    g_settings.res_scale >= 12 ? " - SSAA + AMD FSR" : "");
            }
            if (ImGui::SliderInt("Internal 3D Scale (0=Auto, 1x-16x)", &g_settings.res_scale, 0, 16, scale_lbl)) {
                sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                resConfigChanged = true;
                dirty = true;
            }
            ImGui::TextDisabled("Quick Scale:");
            const int quick_scales[] = { 0, 2, 4, 8, 12, 16 };
            const char* quick_names[] = { "Auto", "2x", "4x (1080p)", "8x (4K)", "12x (6K)", "16x (8K Ultra)" };
            for (int qi = 0; qi < 6; ++qi) {
                ImGui::SameLine();
                bool active = (g_settings.res_scale == quick_scales[qi]);
                if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.84f, 0.14f, 0.18f, 1.0f));
                if (ImGui::SmallButton(quick_names[qi])) {
                    g_settings.res_scale = quick_scales[qi];
                    if (quick_scales[qi] >= 8) g_settings.msaa_mode = 0;
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    push_post_process(g_settings);
                    resConfigChanged = true;
                    dirty = true;
                }
                if (active) ImGui::PopStyleColor();
            }

            const char* msaa_items[] = { "Off", "2x MSAA (Recommended)", "4x MSAA (High)", "8x MSAA (Ultra)" };
            if (ImGui::Combo("Anti-Aliasing (MSAA)", &g_settings.msaa_mode, msaa_items, 4)) {
                auto prevAA = userConfig.antialiasing;
                sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                if (userConfig.antialiasing != prevAA) resConfigChanged = true;
                dirty = true;
            }

            if (ImGui::Checkbox("Triple Buffering (Smoother High-FPS Frame Pacing)", &g_settings.triple_buffering)) {
                sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                genConfigChanged = true;
                dirty = true;
            }

            if (ImGui::Checkbox("Remove Black VI Borders", &g_settings.remove_black_borders)) {
                sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                enhanceConfigChanged = true;
                dirty = true;
            }

            float crop_pct = g_settings.top_overscan_crop * 100.0f;
            if (ImGui::SliderFloat("Top Overscan Scanline Mask", &crop_pct, 0.0f, 3.0f, "%.2f%%")) {
                g_settings.top_overscan_crop = crop_pct * 0.01f;
                push_post_process(g_settings);
                dirty = true;
            }
            ImGui::TextDisabled("Masks the N64 VI top 2-pixel framebuffer edge artifact cleanly.");

            ImGui::EndTabItem();
        }

        // =====================================================================
        // TAB 2: UPSCALING & FRAME GENERATION
        // =====================================================================
        if (ImGui::BeginTabItem("  Upscaling & Frame Gen  ")) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "RT64 3D Frame Generation (Motion-Interpolated High Framerate)");

            const char* fg_items[] = {
                "Off  -  Native 30 FPS (1x Authentic Logic Rate)",
                "60 FPS Smooth  -  2x RT64 Matrix/Vertex Interpolation",
                "120 FPS Ultra  -  4x RT64 Matrix/Vertex Interpolation",
                "180 FPS Extreme  -  6x RT64 Matrix/Vertex Interpolation",
                "240 FPS Max  -  8x RT64 Matrix/Vertex Interpolation",
                "Auto  -  Match Monitor Refresh Rate (Recommended)"
            };
            if (ImGui::Combo("Target Framerate (30Hz Logic)", &g_settings.frame_gen_mode, fg_items, 6)) {
                sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                genConfigChanged = true;
                enhanceConfigChanged = true;
                dirty = true;
            }
            ImGui::TextDisabled("Generates true 3D intermediate camera & geometry frames with zero HUD ghosting.");

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "Modern Spatial Upscaling Pipeline");

            const char* up_items[] = {
                "AMD FSR 1.0  (EASU 12-Tap Edge-Adaptive + RCAS Sharpening)",
                "Lanczos-2 Sinc  +  FidelityFX CAS Sharpening",
                "Smooth Bilinear  +  FidelityFX CAS Sharpening",
                "Crisp Pixel-Accurate (Nearest + Subtle CAS)",
                "AMD FSR 4.1.2  (ML Super Resolution - FidelityFX SDK v2.4)"
            };
            if (ImGui::Combo("Screen Upscaler", &g_settings.screen_upscaler, up_items, 5)) {
                sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                push_post_process(g_settings);
                genConfigChanged = true;
                dirty = true;
            }

            if (g_settings.screen_upscaler == 4) {
                RT64::FSR4Status fst = RT64::GetFSR4Status();
                if (fst.initialized) {
                    ImGui::TextColored(ImVec4(0.32f, 0.96f, 0.56f, 1.0f),
                        "ACTIVE: AMD FidelityFX Upscaler v%s (%s)  |  %ux%u -> %ux%u",
                        fst.providerVersion.c_str(), fst.backend.c_str(),
                        fst.renderWidth, fst.renderHeight, fst.upscaleWidth, fst.upscaleHeight);
                } else if (!fst.lastError.empty()) {
                    ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.30f, 1.0f),
                        "FSR 4.1.2 Fallback -> FSR 1.0 (%s)", fst.lastError.c_str());
                } else {
                    ImGui::TextDisabled("Initializing AMD FSR 4.1.2 ML runtime...");
                }
            }

            if (ImGui::SliderFloat("RCAS / CAS Sharpness", &g_settings.sharpness, 0.0f, 1.0f, "%.2f")) {
                push_post_process(g_settings);
                dirty = true;
            }
            ImGui::TextDisabled("AMD FSR 4.1.2 + Scale Presets:");
            struct FsrPreset { const char* name; int scale; float sharp; };
            const FsrPreset fsr_presets[] = {
                { "Auto + FSR 4.1.2", 0, 0.60f },
                { "2x -> FSR 4.1.2",  2, 0.65f },
                { "4x + FSR 4.1.2",   4, 0.65f },
                { "8x 4K + FSR 4",    8, 0.68f },
                { "16x 8K + FSR 1",  16, 0.75f }
            };
            for (int pi = 0; pi < 5; ++pi) {
                ImGui::SameLine();
                int target_up = (fsr_presets[pi].scale >= 12) ? 0 : 4;
                bool active = (g_settings.screen_upscaler == target_up && g_settings.res_scale == fsr_presets[pi].scale);
                if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.84f, 0.14f, 0.18f, 1.0f));
                if (ImGui::SmallButton(fsr_presets[pi].name)) {
                    g_settings.screen_upscaler = target_up;
                    g_settings.res_scale = fsr_presets[pi].scale;
                    g_settings.sharpness = fsr_presets[pi].sharp;
                    sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                    push_post_process(g_settings);
                    resConfigChanged = true;
                    genConfigChanged = true;
                    dirty = true;
                    set_banner(std::string("Applied ") + fsr_presets[pi].name);
                }
                if (active) ImGui::PopStyleColor();
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "AI Texture Super-Resolution & External HD Packs");

            if (ImGui::Checkbox("Real-Time GPU 4x AI Neural Texture Upscaling  (F6)", &g_settings.ai_4x_textures)) {
                if (app && app->textureCache) {
                    app->textureCache->textureMap.replacementMapEnabled = g_settings.ai_4x_textures;
                }
                dirty = true;
            }
            ImGui::TextDisabled("Runs edge-directed 4x neural super-resolution on every N64 texture in real time.");

            ImGui::Spacing();
            ImGui::TextWrapped("External HD Texture Packs folder: %s", kPacksDirPath.c_str());
            if (ImGui::Button("Reload External HD Texture Packs")) {
                size_t loaded = reload_hd_texture_packs(app);
                set_banner(loaded > 0
                    ? ("Reloaded " + std::to_string(loaded) + " external HD texture pack(s)!")
                    : "No external packs found in textures/packs (using real-time 4x AI textures).");
            }

            ImGui::EndTabItem();
        }

        // =====================================================================
        // TAB 3: GRAPHICS & POST-FX
        // =====================================================================
        if (ImGui::BeginTabItem("  Graphics & Post-FX  ")) {
            ImGui::Spacing();
            ImGui::Text("Quick Visual Presets:");
            ImGui::SameLine();
            if (ImGui::Button("Cinematic HD")) {
                g_settings.screen_upscaler = 0;
                g_settings.sharpness = 0.60f;
                g_settings.aces_tonemap = true;
                g_settings.bloom_strength = 0.18f;
                g_settings.saturation = 1.22f;
                g_settings.contrast = 1.05f;
                g_settings.brightness = 0.01f;
                push_post_process(g_settings);
                dirty = true;
                set_banner("Applied preset: Cinematic HD (FSR 1.0 + ACES + Bloom)");
            }
            ImGui::SameLine();
            if (ImGui::Button("Ultra Sharp Remaster")) {
                g_settings.screen_upscaler = 0;
                g_settings.sharpness = 0.85f;
                g_settings.aces_tonemap = true;
                g_settings.bloom_strength = 0.10f;
                g_settings.saturation = 1.28f;
                g_settings.contrast = 1.10f;
                g_settings.brightness = 0.01f;
                push_post_process(g_settings);
                dirty = true;
                set_banner("Applied preset: Ultra Sharp Remaster");
            }
            ImGui::SameLine();
            if (ImGui::Button("Clean Authentic N64")) {
                g_settings.screen_upscaler = 2;
                g_settings.sharpness = 0.25f;
                g_settings.aces_tonemap = false;
                g_settings.bloom_strength = 0.0f;
                g_settings.saturation = 1.05f;
                g_settings.contrast = 1.00f;
                g_settings.brightness = 0.0f;
                push_post_process(g_settings);
                dirty = true;
                set_banner("Applied preset: Clean Authentic N64");
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "Ray-Tracing & Dynamic 3D Lighting");
            if (ImGui::Checkbox("Enable Ray-Traced Reflections & RTGI Bounce", &g_settings.ray_tracing)) {
                push_post_process(g_settings); dirty = true;
            }
            ImGui::BeginDisabled(!g_settings.ray_tracing);
            if (ImGui::SliderFloat("Ray-Tracing Intensity", &g_settings.rt_strength, 0.0f, 1.0f, "%.2f")) {
                push_post_process(g_settings); dirty = true;
            }
            ImGui::EndDisabled();

            if (ImGui::Checkbox("Enable Dynamic 3D Lighting (Sun, Sky, Specular & Rim)", &g_settings.dynamic_lighting)) {
                push_post_process(g_settings); dirty = true;
            }
            ImGui::BeginDisabled(!g_settings.dynamic_lighting);
            if (ImGui::SliderFloat("Dynamic Lighting Intensity", &g_settings.dyn_light_strength, 0.0f, 1.0f, "%.2f")) {
                push_post_process(g_settings); dirty = true;
            }
            ImGui::EndDisabled();

            const char* mood_items[] = { "Evening / NYC Golden Sunset", "Night / Midnight Venom", "Day / Crisp Noon", "Cyber Neon Night", "Warm Golden Afternoon" };
            ImGui::BeginDisabled(g_settings.time_of_day_enabled && g_tod_screen_id.load() == 15u && g_tod_is_outdoor.load());
            if (ImGui::Combo("3D Lighting Mood", &g_settings.lighting_mood, mood_items, 5)) {
                push_post_process(g_settings); dirty = true;
            }
            ImGui::EndDisabled();

            ImGui::Spacing();
            {
                SYSTEMTIME st{};
                int active_stage = spidey_tod_get_active_stage(g_settings, &st);
                bool in_outdoor = (g_tod_screen_id.load() == 15u && g_tod_is_outdoor.load());
                int hr12 = st.wHour % 12; if (hr12 == 0) hr12 = 12;
                const char* ampm = (st.wHour >= 12) ? "PM" : "AM";
                if (ImGui::Checkbox("Time of Day Mode (Sync Outdoor Levels to Machine Time)", &g_settings.time_of_day_enabled)) {
                    push_post_process(g_settings); dirty = true;
                }
                ImGui::BeginDisabled(!g_settings.time_of_day_enabled);
                const char* tod_items[] = { "Auto (Machine Clock)", "Day (Morning / Noon)", "Afternoon (Warm Sun)", "Evening (Golden Sunset)", "Night (Moonlit NYC)" };
                if (ImGui::Combo("Time of Day Schedule", &g_settings.time_of_day_mode, tod_items, 5)) {
                    push_post_process(g_settings); dirty = true;
                }
                ImGui::EndDisabled();
                ImGui::TextDisabled("Machine Time: %d:%02d %s -> %s  (%s)",
                    hr12, (int)st.wMinute, ampm, spidey_tod_stage_name(active_stage),
                    in_outdoor ? "Outdoor Level Active" : "Applies automatically on Outdoor Levels");
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            if (ImGui::Checkbox("ACES Filmic Tone Mapping (Rich Highlights & Comic Color Depth)", &g_settings.aces_tonemap)) {
                push_post_process(g_settings);
                dirty = true;
            }
            if (ImGui::Checkbox("Enable Atmospheric Bloom", &g_settings.bloom_enabled)) {
                push_post_process(g_settings);
                dirty = true;
            }
            ImGui::BeginDisabled(!g_settings.bloom_enabled);
            if (ImGui::SliderFloat("Atmospheric Bloom Strength", &g_settings.bloom_strength, 0.0f, 0.60f, "%.2f")) {
                push_post_process(g_settings);
                dirty = true;
            }
            ImGui::EndDisabled();

            if (ImGui::Checkbox("Enable Enhanced Color Grading (Saturation / Contrast / Brightness)", &g_settings.color_enhance)) {
                push_post_process(g_settings);
                dirty = true;
            }
            ImGui::BeginDisabled(!g_settings.color_enhance);
            if (ImGui::SliderFloat("Color Saturation / Vibrance", &g_settings.saturation, 0.50f, 1.80f, "%.2f")) {
                push_post_process(g_settings);
                dirty = true;
            }
            if (ImGui::SliderFloat("Contrast", &g_settings.contrast, 0.75f, 1.40f, "%.2f")) {
                push_post_process(g_settings);
                dirty = true;
            }
            if (ImGui::SliderFloat("Brightness", &g_settings.brightness, -0.20f, 0.20f, "%+.2f")) {
                push_post_process(g_settings);
                dirty = true;
            }
            ImGui::EndDisabled();

            if (ImGui::Checkbox("Enable Top Overscan Scanline Mask", &g_settings.overscan_mask)) {
                push_post_process(g_settings);
                dirty = true;
            }

            ImGui::Spacing();
            if (ImGui::Button("Reset Graphics & Post-FX Defaults")) {
                spidey_settings_reset_graphics(g_settings);
                sync_rt64_structs(g_settings, userConfig, enhancementConfig);
                push_post_process(g_settings);
                if (app && app->textureCache) app->textureCache->textureMap.replacementMapEnabled = g_settings.ai_4x_textures;
                if (app && app->sharedQueueResources) app->sharedQueueResources->screenTransitionClearFrames.store(6);
                spidey_camera_bump_config_gen();
                genConfigChanged = true;
                resConfigChanged = true;
                enhanceConfigChanged = true;
                dirty = true;
                set_banner("Graphics settings reset to recommended HD defaults.");
            }

            ImGui::EndTabItem();
        }

        // =====================================================================
        // TAB 4: CONTROLLER REMAPPING
        // =====================================================================
        if (ImGui::BeginTabItem("  Controller Remap  ")) {
            SpideyControllerStatus st = spidey_input_get_status();
            SpideyControllerConfig ccfg = spidey_input_get_config();
            bool ctrl_dirty = false;

            ImGui::Spacing();
            if (st.connected) {
                ImGui::TextColored(
                    ImVec4(0.35f, 0.95f, 0.45f, 1.0f),
                    "Connected: %s  (Rumble: %s)",
                    st.name.c_str(),
                    st.has_rumble ? "Yes" : "No"
                );
                ImGui::TextDisabled(
                    "Live Telemetry: L-Stick (%.2f, %.2f) | R-Stick (%.2f, %.2f) | LT %.2f | RT %.2f",
                    st.raw_lx, st.raw_ly, st.raw_rx, st.raw_ry, st.raw_lt, st.raw_rt
                );
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.30f, 1.0f), "No USB/Bluetooth controller detected (plug in anytime - hot-plug supported!)");
            }

            int remap_act = -1;
            bool remap_sec = false;
            bool is_remapping = spidey_input_is_remapping(&remap_act, &remap_sec);
            if (is_remapping) {
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.55f, 0.12f, 0.15f, 0.90f));
                ImGui::BeginChild("##RemapPrompt", ImVec2(0.0f, 44.0f), true);
                ImGui::TextColored(
                    ImVec4(1.0f, 0.96f, 0.55f, 1.0f),
                    "PRESS ANY CONTROLLER BUTTON, D-PAD, TRIGGER, OR RIGHT STICK FOR [%s - %s]...",
                    spidey_action_name(remap_act),
                    remap_sec ? "Secondary" : "Primary"
                );
                ImGui::SameLine();
                if (ImGui::SmallButton("Cancel (Esc)")) {
                    spidey_input_cancel_remap();
                }
                ImGui::EndChild();
                ImGui::PopStyleColor();
            }

            ImGui::Spacing();
            ImGuiTableFlags tflags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
            if (ImGui::BeginTable("##SpideyRemapTable", 4, tflags, ImVec2(0.0f, 250.0f))) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("N64 Button", ImGuiTableColumnFlags_WidthFixed, 105.0f);
                ImGui::TableSetupColumn("Spider-Man Action", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("Primary Binding", ImGuiTableColumnFlags_WidthFixed, 190.0f);
                ImGui::TableSetupColumn("Secondary Binding", ImGuiTableColumnFlags_WidthFixed, 190.0f);
                ImGui::TableHeadersRow();

                for (int i = 0; i < SPIDEY_ACT_COUNT; ++i) {
                    ImGui::TableNextRow();
                    ImGui::PushID(i);

                    ImGui::TableSetColumnIndex(0);
                    bool pressed = (st.active_n64_buttons & spidey_action_bit(i)) != 0;
                    if (pressed) ImGui::TextColored(ImVec4(0.35f, 1.0f, 0.45f, 1.0f), "%s", spidey_action_name(i));
                    else         ImGui::TextUnformatted(spidey_action_name(i));

                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextDisabled("%s", spidey_action_desc(i));

                    // Primary binding slot
                    ImGui::TableSetColumnIndex(2);
                    bool wait_p = is_remapping && remap_act == i && !remap_sec;
                    std::string p_lbl = wait_p ? "Listening..." : spidey_pad_input_name(ccfg.primary[i]);
                    if (ImGui::Button((p_lbl + "##P").c_str(), ImVec2(128.0f, 0.0f))) {
                        spidey_input_begin_remap(i, false);
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("X##CP")) {
                        ccfg.primary[i] = PAD_NONE;
                        ctrl_dirty = true;
                    }

                    // Secondary binding slot
                    ImGui::TableSetColumnIndex(3);
                    bool wait_s = is_remapping && remap_act == i && remap_sec;
                    std::string s_lbl = wait_s ? "Listening..." : spidey_pad_input_name(ccfg.secondary[i]);
                    if (ImGui::Button((s_lbl + "##S").c_str(), ImVec2(128.0f, 0.0f))) {
                        spidey_input_begin_remap(i, true);
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("X##CS")) {
                        ccfg.secondary[i] = PAD_NONE;
                        ctrl_dirty = true;
                    }

                    ImGui::PopID();
                }
                ImGui::EndTable();
            }

            ImGui::Spacing();
            if (ImGui::SliderFloat("Left Stick Deadzone", &ccfg.left_deadzone, 0.05f, 0.40f, "%.2f")) ctrl_dirty = true;
            if (ImGui::Checkbox("Invert Left Stick Y-Axis", &ccfg.invert_y)) ctrl_dirty = true;
            ImGui::SameLine();
            if (ImGui::Checkbox("Right Stick Controls C-Buttons", &ccfg.right_stick_c_buttons)) ctrl_dirty = true;

            if (ImGui::Checkbox("Rumble Pak Vibration", &ccfg.rumble_enabled)) ctrl_dirty = true;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(180.0f);
            float rpct = ccfg.rumble_strength * 100.0f;
            if (ImGui::SliderFloat("Strength", &rpct, 10.0f, 100.0f, "%.0f%%")) {
                ccfg.rumble_strength = rpct * 0.01f;
                ctrl_dirty = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Test Rumble")) {
                spidey_input_set_config(ccfg);
                spidey_input_set_rumble(0, true);
                set_banner("Sent test vibration pulse to controller!");
            }

            ImGui::Spacing();
            if (ImGui::Button("Reset Controller Defaults")) {
                spidey_input_cancel_remap();
                spidey_input_reset_defaults(ccfg);
                ctrl_dirty = true;
                set_banner("Controller bindings reset to Spider-Man HD defaults.");
            }

            if (ctrl_dirty) {
                g_settings.controller = ccfg;
                spidey_input_set_config(ccfg);
                dirty = true;
            }

            ImGui::EndTabItem();
        }

        // =====================================================================
        // TAB 5: MODS (LIVE CHARACTER & VISUAL MOD TOGGLES)
        // =====================================================================
        if (ImGui::BeginTabItem("  Mods  ")) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "Character & Visual Mods  (Applied Live Without Reloading!)");
            ImGui::Separator();
            ImGui::Spacing();

            if (ImGui::Checkbox("Black Suit Venom", &g_settings.black_venom)) {
                spidey_mods_bump_config_gen();
                dirty = true;
                set_banner(g_settings.black_venom
                    ? "Black Suit Venom ON — comic-accurate vibrant black restored live!"
                    : "Black Suit Venom OFF — classic N64 dark blue Venom restored.");
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Changes Venom's suit color from classic N64 blue to comic-accurate black.");
            }

            ImGui::Indent(24.0f);
            ImGui::TextColored(ImVec4(0.95f, 0.84f, 0.42f, 1.0f), "Restore Venom's vibrant black");
            ImGui::TextWrapped(
                "Changes Venom's suit color from classic N64 blue to comic-accurate black. "
                "Remaps Venom's gameplay, cutscene, and boss HUD palettes to deep glossy obsidian black "
                "with cool comic-book muscle highlights while preserving his stark white spider emblem, eyes, teeth, and mouth.");
            ImGui::Spacing();
            ImGui::TextColored(
                g_settings.black_venom ? ImVec4(0.45f, 0.95f, 0.62f, 1.0f) : ImVec4(0.55f, 0.78f, 1.0f, 1.0f),
                "Current Appearance: %s",
                g_settings.black_venom ? "Comic-Accurate Black Venom (Mod Active)" : "Classic N64 Dark Blue Venom (Default)");
            ImGui::Unindent(24.0f);

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            if (ImGui::Checkbox("In-Game Subtitles", &g_settings.subtitles_enabled)) {
                if (app) {
                    app->setHudOverlayEnabled(g_settings.subtitles_enabled);
                }
                if (!g_settings.subtitles_enabled) {
                    spidey_subtitles_clear();
                }
                dirty = true;
                set_banner(g_settings.subtitles_enabled
                    ? "In-Game Subtitles ON — spoken dialogue captions with speaker labels enabled!"
                    : "In-Game Subtitles OFF — subtitle overlay hidden.");
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Displays live dialogue subtitles with color-coded speaker name labels during gameplay and cutscenes.");
            }

            ImGui::Indent(24.0f);
            ImGui::TextColored(ImVec4(0.95f, 0.84f, 0.42f, 1.0f), "Dialogue Subtitles + Speaker Labels");
            ImGui::TextWrapped(
                "Shows live closed captions at the bottom of the screen with a color-coded speaker badge "
                "(Spider-Man, Stan Lee, Venom, Black Cat, Doc Ock, Scorpion, Rhino, Mysterio, Carnage, and more) "
                "whenever a character speaks during gameplay, boss fights, tips, or comic cutscenes.");
            ImGui::Spacing();
            ImGui::TextColored(
                g_settings.subtitles_enabled ? ImVec4(0.45f, 0.95f, 0.62f, 1.0f) : ImVec4(0.75f, 0.78f, 0.85f, 1.0f),
                "Current Status: %s",
                g_settings.subtitles_enabled ? "Subtitles Active (ON)" : "Subtitles Hidden (OFF)");
            ImGui::Unindent(24.0f);

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            if (ImGui::Checkbox("Spider-Noir Filter (Black & White)", &g_settings.noir_filter)) {
                push_post_process(g_settings);
                dirty = true;
                set_banner(g_settings.noir_filter
                    ? "Spider-Noir Filter ON — cinematic 1930s black & white film look active!"
                    : "Spider-Noir Filter OFF — full color restored.");
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Applies a cinematic Spider-Noir black & white silver-halide film filter to all in-game visuals and cutscenes.");
            }

            ImGui::Indent(24.0f);
            ImGui::TextColored(ImVec4(0.95f, 0.84f, 0.42f, 1.0f), "Spider-Noir Cinematic Monochrome");
            ImGui::TextWrapped(
                "Transforms all in-game textures, 3D lighting, and cutscenes into a high-contrast 1930s film noir "
                "aesthetic with panchromatic monochrome tones, deep chiaroscuro shadows, silver highlights, soft cinema "
                "vignette, and subtle 35mm film grain.");
            ImGui::Spacing();
            ImGui::TextColored(
                g_settings.noir_filter ? ImVec4(0.88f, 0.90f, 0.96f, 1.0f) : ImVec4(0.55f, 0.78f, 1.0f, 1.0f),
                "Current Mode: %s",
                g_settings.noir_filter ? "Spider-Noir B&W Active (ON)" : "Full Color (Default)");
            ImGui::Unindent(24.0f);

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            if (ImGui::Checkbox("Spider-Verse Filter", &g_settings.spiderverse_filter)) {
                push_post_process(g_settings);
                dirty = true;
                set_banner(g_settings.spiderverse_filter
                    ? "Spider-Verse Filter ON — comic-book cel-shading, Ben-Day halftones & ink outlines active!"
                    : "Spider-Verse Filter OFF — standard 3D rendering restored.");
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Applies an Into the Spider-Verse comic-book shader (Ben-Day halftone dots, cross-hatching, cel posterization, edge chromatic aberration, and crisp ink outlines) to 3D scenes while keeping 2D HUD, menus, and subtitles razor-sharp.");
            }

            ImGui::Indent(24.0f);
            if (ImGui::Checkbox("12 FPS Stepped Character Animation (On Twos)", &g_settings.spiderverse_choppy_anim)) {
                push_post_process(g_settings);
                dirty = true;
                set_banner(g_settings.spiderverse_choppy_anim
                    ? "12 FPS Character Animation ON — characters animate on twos while camera stays silky smooth!"
                    : "12 FPS Character Animation OFF — full high-FPS character interpolation restored.");
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Quantizes 3D character skeletal animation to 12 FPS (\"on twos\") while keeping camera motion, static NYC buildings, and 2D HUD at full interpolated high FPS.");
            }
            ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.62f, 1.0f), "Into the Spider-Verse Comic-Book Aesthetic");
            ImGui::TextWrapped(
                "Transforms 3D scenes with bold depth/Sobel ink outlines, cel-shaded color bands, vibrant saturation, "
                "shadow Ben-Day halftone dots, mid-tone cross-hatching, and subtle edge red/cyan print fringing. "
                "2D HUD, menus, fonts, and subtitles render after this pass so text stays sharp.");
            ImGui::Spacing();
            ImGui::TextColored(
                g_settings.spiderverse_filter ? ImVec4(1.0f, 0.48f, 0.72f, 1.0f) : ImVec4(0.55f, 0.78f, 1.0f, 1.0f),
                "Current Mode: %s   |   Character Anim: %s",
                g_settings.spiderverse_filter ? "Spider-Verse Active (ON)" : "Standard 3D (OFF)",
                g_settings.spiderverse_choppy_anim ? "12 FPS Stepped (On Twos)" : "Smooth Interpolated");
            ImGui::Unindent(24.0f);

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::TextDisabled("All mod toggles synchronize automatically with SpideyLauncher via spidey_settings.json.");

            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::Spacing();
    ImGui::Separator();

    if (g_status_frames > 0) {
        --g_status_frames;
        ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.55f, 1.0f), "%s", g_status_banner.c_str());
    } else {
        ImGui::TextDisabled("All settings auto-save to spidey_settings.json");
    }

    ImGui::SameLine(ImGui::GetWindowWidth() - 165.0f);
    if (ImGui::Button("Close Menu  (F2)", ImVec2(148.0f, 0.0f))) {
        keep_open = false;
    }

    ImGui::End();

    if (dirty) {
        spidey_settings_save();
    }
    if (!keep_open && g_on_close_menu) {
        g_on_close_menu();
    }
}

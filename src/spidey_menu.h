#pragma once

#include "spidey_input.h"

namespace RT64 {
    struct Application;
    struct UserConfiguration;
    struct EnhancementConfiguration;
}

struct SpideySettings {
    // Display
    bool fullscreen = false;
    int  aspect_mode = 1;            // 0 = 4:3 Original, 1 = 16:9 Widescreen Expand
    float draw_distance_mult = 1.0f; // 1.0 .. 2.5 Draw Distance & Fog Push-Back Multiplier (1.0 = Vanilla)
    int  res_scale = 0;              // 0 = Auto Window Scale (Recommended), 1..16 = 1x..16x N64 Scale (up to 8K SSAA + AMD FSR)
    int  msaa_mode = 1;              // 0 = Off, 1 = 2x (Recommended), 2 = 4x, 3 = 8x
    bool triple_buffering = true;
    bool remove_black_borders = true;

    // Upscaling & Frame Generation (Decoupled 30Hz Logic -> High-FPS RT64 Interpolation)
    int   frame_gen_mode = 5;        // 0=Off (Native 30 FPS), 1=60 FPS (2x), 2=120 FPS (4x), 3=180 FPS (6x), 4=240 FPS (8x), 5=Auto Monitor Refresh
    int   screen_upscaler = 4;       // 0 = AMD FSR 1.0 (EASU + RCAS), 1 = Lanczos-2 + CAS, 2 = Smooth Linear + CAS, 3 = Crisp Pixel, 4 = AMD FSR 4.1.2 (ML)
    bool  ai_4x_textures = true;     // Real-time GPU 4x AI Neural Texture Super-Resolution
    float sharpness = 0.60f;         // 0.0 .. 1.0 (RCAS / CAS sharpening)

    // Ray-Tracing & Dynamic 3D Lighting (live toggleable in-game [F2] & Launcher!)
    bool  ray_tracing = true;        // Ray-Traced Reflections, GI Bounce & Cavity Shading ON/OFF
    float rt_strength = 0.55f;       // 0.0 .. 1.0 Ray-Tracing Intensity
    bool  dynamic_lighting = true;   // Per-pixel 3D Dynamic Sun/Sky/Specular/Rim Lighting ON/OFF
    float dyn_light_strength = 0.65f;// 0.0 .. 1.0 Dynamic Lighting Intensity
    int   lighting_mood = 0;         // 0=Evening/Sunset, 1=Night/Midnight, 2=Day/Noon, 3=Cyber Neon, 4=Afternoon
    bool  time_of_day_enabled = false;// Dynamic Outdoor Time-of-Day via Machine Clock (Day/Afternoon/Evening/Night)
    int   time_of_day_mode = 0;      // 0=Auto (Machine Clock), 1=Day, 2=Afternoon, 3=Evening, 4=Night

    // Graphics & Post-FX (every enhancement has an explicit ON/OFF toggle in-game [F2] & Launcher!)
    bool  aces_tonemap = true;       // ACES Filmic Tone Mapping
    bool  bloom_enabled = true;      // Atmospheric Bloom ON/OFF
    float bloom_strength = 0.18f;    // 0.0 .. 0.60 Atmospheric Bloom
    bool  color_enhance = true;      // Enhanced Saturation/Contrast/Brightness ON/OFF
    float saturation = 1.22f;        // 0.5 .. 1.80 Vibrance / Saturation
    float contrast = 1.05f;          // 0.75 .. 1.40
    float brightness = 0.01f;        // -0.20 .. +0.20
    bool  overscan_mask = true;      // Top Overscan Scanline Mask ON/OFF
    float top_overscan_crop = 0.014f;// 0.0 .. 0.030 (masks 2px N64 VI top scanline garbage)

    // Audio (Native Windows WASAPI / WinMM)
    float master_volume = 1.0f;      // 0.0 .. 1.0
    bool  audio_muted = false;

    // Mods (live toggleable in-game [F2] & Launcher, synced via spidey_settings.json)
    bool  black_venom = false;            // false = Classic N64 Dark Blue Venom, true = Comic-Accurate Black Venom
    bool  subtitles_enabled = true;       // true = Show in-game dialogue subtitles with speaker name badge
    bool  noir_filter = false;            // true = Spider-Noir cinematic black & white film filter on all in-game visuals
    bool  spiderverse_filter = false;     // true = Into the Spider-Verse 3D comic-book cel/halftone/ink filter (HUD excluded)
    bool  spiderverse_choppy_anim = false;// true = Optional 12 FPS ("on twos") stepped character animation with smooth camera

    // Controller Remapping & Preferences
    SpideyControllerConfig controller;

    SpideySettings() {
        spidey_input_reset_defaults(controller);
    }
};

SpideySettings& spidey_settings_get();
void spidey_settings_reset_graphics(SpideySettings& s);

bool spidey_settings_load();
bool spidey_settings_save();

// Push all settings into RT64's userConfig, enhancementConfig, PostProcessParams, textureCache, and spidey_input
void spidey_settings_apply_to_rt64(RT64::Application* app, bool apply_rt64_update = true);

// Dynamic Outdoor Time-of-Day tracking (synced with Windows local machine clock)
void spidey_tod_set_level_name(const char* name);
void spidey_tod_update(uint32_t cur_screen_id);
uint32_t spidey_get_current_screen_id();

// Camera projection / frustum live-config generation counter (bumped on aspect / draw distance change)
uint32_t spidey_camera_get_config_gen();
void spidey_camera_bump_config_gen();

// Mods live-config generation counter (bumped on Black Suit Venom toggle for instant RDRAM palette swap)
uint32_t spidey_mods_get_config_gen();
void spidey_mods_bump_config_gen();

// Conditional stock N64 30 FPS lock while a cutscene or CPlayer scripted-control sequence is active
void spidey_set_cutscene_30fps_lock(bool active);
bool spidey_get_cutscene_30fps_lock();

// Thread-safe UI action callbacks (invoked from RT64's render thread; main.cpp executes SDL ops on window thread)
void spidey_menu_set_fullscreen_callback(void (*cb)(bool));
void spidey_menu_set_close_callback(void (*cb)());

// Renders the Spider-Man HD Settings & Controller Remapping ImGui window inside RT64::State::inspect()
void spidey_menu_draw(
    RT64::Application* app,
    RT64::UserConfiguration& userConfig,
    RT64::EnhancementConfiguration& enhancementConfig,
    bool& genConfigChanged,
    bool& resConfigChanged,
    bool& enhanceConfigChanged
);

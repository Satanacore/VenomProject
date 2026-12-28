#pragma once

#include <cstdint>
#include <string>

union SDL_Event;
struct SDL_Window;

enum SpideyN64Action : int {
    SPIDEY_ACT_A = 0,       // Jump / Confirm (0x8000)
    SPIDEY_ACT_B,           // Punch / Back   (0x4000)
    SPIDEY_ACT_Z,           // Web Zip / Lock (0x2000)
    SPIDEY_ACT_START,       // Pause          (0x1000)
    SPIDEY_ACT_L,           // Center Camera  (0x0020)
    SPIDEY_ACT_R,           // Web Swing      (0x0010)
    SPIDEY_ACT_C_UP,        // First-Person   (0x0008)
    SPIDEY_ACT_C_DOWN,      // Kick           (0x0004)
    SPIDEY_ACT_C_LEFT,      // Web Shoot      (0x0002)
    SPIDEY_ACT_C_RIGHT,     // Grab / Throw   (0x0001)
    SPIDEY_ACT_D_UP,        // D-Pad Up       (0x0800)
    SPIDEY_ACT_D_DOWN,      // D-Pad Down     (0x0400)
    SPIDEY_ACT_D_LEFT,      // D-Pad Left     (0x0200)
    SPIDEY_ACT_D_RIGHT,     // D-Pad Right    (0x0100)
    SPIDEY_ACT_COUNT
};

enum SpideyPadInput : int {
    PAD_NONE = -1,
    PAD_BTN_A = 0,
    PAD_BTN_B,
    PAD_BTN_X,
    PAD_BTN_Y,
    PAD_BTN_BACK,
    PAD_BTN_START,
    PAD_BTN_L3,
    PAD_BTN_R3,
    PAD_BTN_LB,
    PAD_BTN_RB,
    PAD_DPAD_UP,
    PAD_DPAD_DOWN,
    PAD_DPAD_LEFT,
    PAD_DPAD_RIGHT,
    PAD_TRIGGER_LEFT,
    PAD_TRIGGER_RIGHT,
    PAD_RSTICK_UP,
    PAD_RSTICK_DOWN,
    PAD_RSTICK_LEFT,
    PAD_RSTICK_RIGHT,
    PAD_INPUT_COUNT
};

struct SpideyControllerConfig {
    int   primary[SPIDEY_ACT_COUNT];
    int   secondary[SPIDEY_ACT_COUNT];
    float left_deadzone = 0.15f;
    bool  invert_y = false;
    bool  right_stick_c_buttons = true;
    bool  rumble_enabled = true;
    float rumble_strength = 0.85f;
};

struct SpideyPadSnapshot {
    uint16_t buttons = 0;      // N64 OSContPad button bitmask
    float    stick_x = 0.0f;   // [-1.0f, +1.0f]
    float    stick_y = 0.0f;   // [-1.0f, +1.0f] (up = +1.0f)
    int8_t   raw_x   = 0;      // [-80, +80]
    int8_t   raw_y   = 0;      // [-80, +80]
    bool     has_gamepad = false;
};

struct SpideyControllerStatus {
    bool        connected = false;
    bool        has_rumble = false;
    std::string name;
    float       raw_lx = 0.0f, raw_ly = 0.0f;
    float       raw_rx = 0.0f, raw_ry = 0.0f;
    float       raw_lt = 0.0f, raw_rt = 0.0f;
    uint16_t    active_n64_buttons = 0;
};

const char* spidey_action_name(int action);
const char* spidey_action_desc(int action);
uint16_t    spidey_action_bit(int action);
const char* spidey_pad_input_name(int pad_input);

void spidey_input_reset_defaults(SpideyControllerConfig& cfg);
SpideyControllerConfig spidey_input_get_config();
void spidey_input_set_config(const SpideyControllerConfig& cfg);
SpideyControllerStatus spidey_input_get_status();

// Interactive click-to-remap API
void spidey_input_begin_remap(int action, bool secondary_slot = false);
void spidey_input_cancel_remap();
bool spidey_input_is_remapping(int* out_action = nullptr, bool* out_secondary = nullptr);
// Returns true once when a remap just completed (so UI can auto-save)
bool spidey_input_consume_remap_completed();

// When Settings Menu is open, suppress sending inputs to the game while keeping remap capture alive
void spidey_input_set_menu_capture(bool captured);

// Register the active SDL window so keyboard, controller, and hotkey inputs are
// strictly ignored whenever the window loses focus (e.g. Alt+Tab / backgrounded in windowed mode)
void spidey_input_set_window(SDL_Window* window);
bool spidey_input_has_focus();

// Lifecycle
void spidey_input_init();
void spidey_input_poll();
void spidey_input_shutdown();

SpideyPadSnapshot spidey_input_get_snapshot(int controller_num);
// Consumes the snapshot once per 30Hz logic tick, including any quick button taps latched between ticks
SpideyPadSnapshot spidey_input_consume_snapshot(int controller_num);
bool spidey_input_get_n64(int controller_num, uint16_t* buttons, float* x, float* y);
void spidey_input_set_rumble(int controller_num, bool rumble);

using SpideyHotkeyCallback = void(*)();
using SpideySdlEventForwarder = bool(*)(SDL_Event* ev);

void spidey_input_set_callbacks(
    SpideyHotkeyCallback on_quit,
    SpideyHotkeyCallback on_toggle_inspector,
    SpideyHotkeyCallback on_toggle_ai_hd,
    SpideyHotkeyCallback on_toggle_fullscreen,
    SpideyHotkeyCallback on_toggle_settings_menu,
    SpideySdlEventForwarder on_sdl_event
);

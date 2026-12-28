#include "spidey_input.h"

#include <SDL.h>
#ifdef _WIN32
#include <SDL_syswm.h>
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace {

constexpr int   kMaxPorts = 4;
constexpr float kRightStickThreshold = 0.45f;
constexpr float kTriggerThreshold = 0.30f;

std::mutex g_input_mtx;
SDL_GameController*    g_pads[kMaxPorts] = { nullptr, nullptr, nullptr, nullptr };
SDL_JoystickID         g_pad_ids[kMaxPorts] = { -1, -1, -1, -1 };
SpideyPadSnapshot      g_snapshots[kMaxPorts]{};
uint16_t               g_latched_buttons[kMaxPorts] = { 0, 0, 0, 0 };
SpideyControllerStatus g_status0{};
bool                   g_rumble_state[kMaxPorts] = { false, false, false, false };

SDL_Window*            g_input_window = nullptr;
#ifdef _WIN32
HWND                   g_input_hwnd = nullptr;
#endif
std::atomic<bool>      g_window_focused{ true };

static bool query_window_focused_unlocked() {
    if (g_input_window != nullptr) {
        const Uint32 flags = SDL_GetWindowFlags(g_input_window);
        if ((flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0) {
            return false;
        }
        if ((flags & SDL_WINDOW_INPUT_FOCUS) == 0) {
            return false;
        }
#ifdef _WIN32
        HWND fg = GetForegroundWindow();
        if (!fg) return false;
        if (g_input_hwnd != nullptr) {
            if (fg != g_input_hwnd) return false;
        } else {
            DWORD fg_pid = 0;
            GetWindowThreadProcessId(fg, &fg_pid);
            if (fg_pid != GetCurrentProcessId()) return false;
        }
#endif
        return true;
    }

#ifdef _WIN32
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    return fg_pid == GetCurrentProcessId();
#else
    return SDL_GetKeyboardFocus() != nullptr;
#endif
}

SpideyControllerConfig g_cfg{};
bool                   g_cfg_initialized = false;

int                    g_remap_action = -1;
bool                   g_remap_secondary = false;
bool                   g_remap_wait_release = false;
std::atomic<bool>      g_remap_just_completed{ false };
std::atomic<bool>      g_menu_capture{ false };

SpideyHotkeyCallback    g_on_quit = nullptr;
SpideyHotkeyCallback    g_on_toggle_inspector = nullptr;
SpideyHotkeyCallback    g_on_toggle_ai_hd = nullptr;
SpideyHotkeyCallback    g_on_toggle_fullscreen = nullptr;
SpideyHotkeyCallback    g_on_toggle_settings_menu = nullptr;
SpideySdlEventForwarder g_on_sdl_event = nullptr;

static float norm_axis(int16_t v) {
    return (v < 0) ? (float(v) / 32768.0f) : (float(v) / 32767.0f);
}

static void apply_radial_deadzone(float raw_x, float raw_y, float deadzone, float& out_x, float& out_y) {
    float mag = std::sqrt(raw_x * raw_x + raw_y * raw_y);
    if (mag <= deadzone) {
        out_x = 0.0f;
        out_y = 0.0f;
        return;
    }
    float scaled = std::min((mag - deadzone) / (1.0f - deadzone), 1.0f);
    out_x = (raw_x / mag) * scaled;
    out_y = (raw_y / mag) * scaled;
}

static bool is_pad_input_active(SDL_GameController* pad, int pad_input, float rx, float ry, float lt, float rt, float thresh = 0.45f) {
    if (!pad || pad_input < 0 || pad_input >= PAD_INPUT_COUNT) return false;
    switch (pad_input) {
        case PAD_BTN_A:        return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A) != 0;
        case PAD_BTN_B:        return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B) != 0;
        case PAD_BTN_X:        return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_X) != 0;
        case PAD_BTN_Y:        return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_Y) != 0;
        case PAD_BTN_BACK:     return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK) != 0;
        case PAD_BTN_START:    return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START) != 0;
        case PAD_BTN_L3:       return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSTICK) != 0;
        case PAD_BTN_R3:       return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK) != 0;
        case PAD_BTN_LB:       return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER) != 0;
        case PAD_BTN_RB:       return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) != 0;
        case PAD_DPAD_UP:      return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP) != 0;
        case PAD_DPAD_DOWN:    return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN) != 0;
        case PAD_DPAD_LEFT:    return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT) != 0;
        case PAD_DPAD_RIGHT:   return SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) != 0;
        case PAD_TRIGGER_LEFT:  return lt > kTriggerThreshold;
        case PAD_TRIGGER_RIGHT: return rt > kTriggerThreshold;
        case PAD_RSTICK_UP:     return ry >  thresh;
        case PAD_RSTICK_DOWN:   return ry < -thresh;
        case PAD_RSTICK_LEFT:   return rx < -thresh;
        case PAD_RSTICK_RIGHT:  return rx >  thresh;
        default: return false;
    }
}

static int detect_any_pad_input(SDL_GameController* pad, float rx, float ry, float lt, float rt) {
    if (!pad) return PAD_NONE;
    for (int i = 0; i < PAD_INPUT_COUNT; ++i) {
        if (i == PAD_TRIGGER_LEFT) { if (lt > 0.55f) return i; continue; }
        if (i == PAD_TRIGGER_RIGHT) { if (rt > 0.55f) return i; continue; }
        if (i >= PAD_RSTICK_UP && i <= PAD_RSTICK_RIGHT) {
            if (is_pad_input_active(pad, i, rx, ry, lt, rt, 0.65f)) return i;
            continue;
        }
        if (is_pad_input_active(pad, i, rx, ry, lt, rt, 0.55f)) return i;
    }
    return PAD_NONE;
}

static void try_open_controller(int device_index) {
    if (!SDL_IsGameController(device_index)) return;
    SDL_JoystickID jid = SDL_JoystickGetDeviceInstanceID(device_index);
    for (int i = 0; i < kMaxPorts; ++i) {
        if (g_pads[i] && g_pad_ids[i] == jid) return;
    }
    for (int i = 0; i < kMaxPorts; ++i) {
        if (!g_pads[i]) {
            SDL_GameController* pad = SDL_GameControllerOpen(device_index);
            if (pad) {
                g_pads[i] = pad;
                g_pad_ids[i] = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad));
                const char* name = SDL_GameControllerName(pad);
                printf("[SpideyInput] Controller %d connected: %s (Rumble=%s)\n",
                    i + 1, name ? name : "Unknown Gamepad",
                    SDL_GameControllerHasRumble(pad) ? "Yes" : "No");
                fflush(stdout);
            }
            return;
        }
    }
}

static void close_controller_by_id(SDL_JoystickID jid) {
    for (int i = 0; i < kMaxPorts; ++i) {
        if (g_pads[i] && g_pad_ids[i] == jid) {
            const char* name = SDL_GameControllerName(g_pads[i]);
            printf("[SpideyInput] Controller %d disconnected: %s\n", i + 1, name ? name : "Gamepad");
            fflush(stdout);
            SDL_GameControllerClose(g_pads[i]);
            g_pads[i] = nullptr;
            g_pad_ids[i] = -1;
            g_rumble_state[i] = false;
            return;
        }
    }
}

static void read_keyboard_port0(uint16_t& btns, float& sx, float& sy) {
#ifdef _WIN32
    auto down = [](int vk) -> bool { return (GetAsyncKeyState(vk) & 0x8000) != 0; };

    float kx = 0.0f, ky = 0.0f;
    if (down('W') || down(VK_UP))    { ky += 1.0f; btns |= 0x0800u; }
    if (down('S') || down(VK_DOWN))  { ky -= 1.0f; btns |= 0x0400u; }
    if (down('A') || down(VK_LEFT))  { kx -= 1.0f; btns |= 0x0200u; }
    if (down('D') || down(VK_RIGHT)) { kx += 1.0f; btns |= 0x0100u; }
    if (kx != 0.0f && ky != 0.0f) {
        kx *= 0.70710678f;
        ky *= 0.70710678f;
    }
    if (std::fabs(kx) > std::fabs(sx)) sx = kx;
    if (std::fabs(ky) > std::fabs(sy)) sy = ky;

    if (down(VK_RETURN))              btns |= 0x1000u;
    if (down(VK_SPACE) || down('Z'))  btns |= 0x8000u;
    if (down('X') || down('J'))       btns |= 0x4000u;
    if (down(VK_LSHIFT))              btns |= 0x2000u;
    if (down('R'))                    btns |= 0x0010u;
    if (down('Q'))                    btns |= 0x0020u;
    if (down('U'))                    btns |= 0x0008u;
    if (down('K'))                    btns |= 0x0004u;
    if (down('L') || down('E'))       btns |= 0x0002u;
    if (down('I'))                    btns |= 0x0001u;
#else
    int num_keys = 0;
    const Uint8* ks = SDL_GetKeyboardState(&num_keys);
    auto down = [&](SDL_Scancode sc) -> bool {
        return ks != nullptr && static_cast<int>(sc) < num_keys && ks[sc] != 0;
    };

    float kx = 0.0f, ky = 0.0f;
    if (down(SDL_SCANCODE_W) || down(SDL_SCANCODE_UP))    { ky += 1.0f; btns |= 0x0800u; }
    if (down(SDL_SCANCODE_S) || down(SDL_SCANCODE_DOWN))  { ky -= 1.0f; btns |= 0x0400u; }
    if (down(SDL_SCANCODE_A) || down(SDL_SCANCODE_LEFT))  { kx -= 1.0f; btns |= 0x0200u; }
    if (down(SDL_SCANCODE_D) || down(SDL_SCANCODE_RIGHT)) { kx += 1.0f; btns |= 0x0100u; }
    if (kx != 0.0f && ky != 0.0f) {
        kx *= 0.70710678f;
        ky *= 0.70710678f;
    }
    if (std::fabs(kx) > std::fabs(sx)) sx = kx;
    if (std::fabs(ky) > std::fabs(sy)) sy = ky;

    if (down(SDL_SCANCODE_RETURN))                          btns |= 0x1000u;
    if (down(SDL_SCANCODE_SPACE) || down(SDL_SCANCODE_Z))   btns |= 0x8000u;
    if (down(SDL_SCANCODE_X)     || down(SDL_SCANCODE_J))   btns |= 0x4000u;
    if (down(SDL_SCANCODE_LSHIFT))                          btns |= 0x2000u;
    if (down(SDL_SCANCODE_R))                               btns |= 0x0010u;
    if (down(SDL_SCANCODE_Q))                               btns |= 0x0020u;
    if (down(SDL_SCANCODE_U))                               btns |= 0x0008u;
    if (down(SDL_SCANCODE_K))                               btns |= 0x0004u;
    if (down(SDL_SCANCODE_L)     || down(SDL_SCANCODE_E))   btns |= 0x0002u;
    if (down(SDL_SCANCODE_I))                               btns |= 0x0001u;
#endif
}

} // namespace

const char* spidey_action_name(int action) {
    static const char* kNames[SPIDEY_ACT_COUNT] = {
        "N64 A", "N64 B", "N64 Z", "N64 START", "N64 L", "N64 R",
        "C-Up", "C-Down", "C-Left", "C-Right",
        "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right"
    };
    return (action >= 0 && action < SPIDEY_ACT_COUNT) ? kNames[action] : "Unknown";
}

const char* spidey_action_desc(int action) {
    static const char* kDesc[SPIDEY_ACT_COUNT] = {
        "Jump / Confirm", "Punch / Back", "Web Zip / Lock-On", "Pause Menu",
        "Center Camera", "Web Swing",
        "First-Person Look", "Kick", "Shoot Web", "Grab / Web Yank",
        "Menu / Move Up", "Menu / Move Down", "Menu / Move Left", "Menu / Move Right"
    };
    return (action >= 0 && action < SPIDEY_ACT_COUNT) ? kDesc[action] : "";
}

uint16_t spidey_action_bit(int action) {
    static const uint16_t kBits[SPIDEY_ACT_COUNT] = {
        0x8000u, 0x4000u, 0x2000u, 0x1000u, 0x0020u, 0x0010u,
        0x0008u, 0x0004u, 0x0002u, 0x0001u,
        0x0800u, 0x0400u, 0x0200u, 0x0100u
    };
    return (action >= 0 && action < SPIDEY_ACT_COUNT) ? kBits[action] : 0u;
}

const char* spidey_pad_input_name(int pad_input) {
    static const char* kNames[PAD_INPUT_COUNT] = {
        "A / Cross", "B / Circle", "X / Square", "Y / Triangle",
        "Back / Select", "Start / Menu", "L3 (Left Stick)", "R3 (Right Stick)",
        "LB / L1", "RB / R1",
        "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right",
        "LT / L2", "RT / R2",
        "Right Stick Up", "Right Stick Down", "Right Stick Left", "Right Stick Right"
    };
    if (pad_input == PAD_NONE) return "Unbound";
    return (pad_input >= 0 && pad_input < PAD_INPUT_COUNT) ? kNames[pad_input] : "Unknown";
}

void spidey_input_reset_defaults(SpideyControllerConfig& cfg) {
    for (int i = 0; i < SPIDEY_ACT_COUNT; ++i) {
        cfg.primary[i] = PAD_NONE;
        cfg.secondary[i] = PAD_NONE;
    }
    cfg.primary[SPIDEY_ACT_A]       = PAD_BTN_A;
    cfg.primary[SPIDEY_ACT_B]       = PAD_BTN_X;
    cfg.secondary[SPIDEY_ACT_B]     = PAD_BTN_BACK;
    cfg.primary[SPIDEY_ACT_Z]       = PAD_TRIGGER_LEFT;
    cfg.primary[SPIDEY_ACT_START]   = PAD_BTN_START;
    cfg.primary[SPIDEY_ACT_L]       = PAD_BTN_LB;
    cfg.primary[SPIDEY_ACT_R]       = PAD_TRIGGER_RIGHT;
    cfg.secondary[SPIDEY_ACT_R]     = PAD_BTN_RB;
    cfg.primary[SPIDEY_ACT_C_UP]    = PAD_BTN_R3;
    cfg.secondary[SPIDEY_ACT_C_UP]  = PAD_RSTICK_UP;
    cfg.primary[SPIDEY_ACT_C_DOWN]  = PAD_BTN_Y;
    cfg.secondary[SPIDEY_ACT_C_DOWN]= PAD_RSTICK_DOWN;
    cfg.primary[SPIDEY_ACT_C_LEFT]  = PAD_BTN_B;
    cfg.secondary[SPIDEY_ACT_C_LEFT]= PAD_RSTICK_LEFT;
    cfg.primary[SPIDEY_ACT_C_RIGHT] = PAD_BTN_L3;
    cfg.secondary[SPIDEY_ACT_C_RIGHT]= PAD_RSTICK_RIGHT;
    cfg.primary[SPIDEY_ACT_D_UP]    = PAD_DPAD_UP;
    cfg.primary[SPIDEY_ACT_D_DOWN]  = PAD_DPAD_DOWN;
    cfg.primary[SPIDEY_ACT_D_LEFT]  = PAD_DPAD_LEFT;
    cfg.primary[SPIDEY_ACT_D_RIGHT] = PAD_DPAD_RIGHT;

    cfg.left_deadzone = 0.15f;
    cfg.invert_y = false;
    cfg.right_stick_c_buttons = true;
    cfg.rumble_enabled = true;
    cfg.rumble_strength = 0.85f;
}

SpideyControllerConfig spidey_input_get_config() {
    std::lock_guard<std::mutex> lk(g_input_mtx);
    if (!g_cfg_initialized) {
        spidey_input_reset_defaults(g_cfg);
        g_cfg_initialized = true;
    }
    return g_cfg;
}

void spidey_input_set_config(const SpideyControllerConfig& cfg) {
    std::lock_guard<std::mutex> lk(g_input_mtx);
    g_cfg = cfg;
    g_cfg_initialized = true;
}

SpideyControllerStatus spidey_input_get_status() {
    std::lock_guard<std::mutex> lk(g_input_mtx);
    return g_status0;
}

void spidey_input_begin_remap(int action, bool secondary_slot) {
    if (action < 0 || action >= SPIDEY_ACT_COUNT) return;
    std::lock_guard<std::mutex> lk(g_input_mtx);
    g_remap_action = action;
    g_remap_secondary = secondary_slot;
    g_remap_wait_release = true;
}

void spidey_input_cancel_remap() {
    std::lock_guard<std::mutex> lk(g_input_mtx);
    g_remap_action = -1;
    g_remap_wait_release = false;
}

bool spidey_input_is_remapping(int* out_action, bool* out_secondary) {
    std::lock_guard<std::mutex> lk(g_input_mtx);
    if (out_action) *out_action = g_remap_action;
    if (out_secondary) *out_secondary = g_remap_secondary;
    return g_remap_action >= 0;
}

bool spidey_input_consume_remap_completed() {
    return g_remap_just_completed.exchange(false);
}

void spidey_input_set_menu_capture(bool captured) {
    g_menu_capture.store(captured);
}

void spidey_input_set_window(SDL_Window* window) {
    std::lock_guard<std::mutex> lk(g_input_mtx);
    g_input_window = window;
#ifdef _WIN32
    g_input_hwnd = nullptr;
    if (window) {
        SDL_SysWMinfo wmInfo{};
        SDL_VERSION(&wmInfo.version);
        if (SDL_GetWindowWMInfo(window, &wmInfo)) {
            g_input_hwnd = wmInfo.info.win.window;
        }
    }
#endif
    g_window_focused.store(query_window_focused_unlocked());
}

bool spidey_input_has_focus() {
    return g_window_focused.load();
}

void spidey_input_set_callbacks(
    SpideyHotkeyCallback on_quit,
    SpideyHotkeyCallback on_toggle_inspector,
    SpideyHotkeyCallback on_toggle_ai_hd,
    SpideyHotkeyCallback on_toggle_fullscreen,
    SpideyHotkeyCallback on_toggle_settings_menu,
    SpideySdlEventForwarder on_sdl_event) {
    g_on_quit = on_quit;
    g_on_toggle_inspector = on_toggle_inspector;
    g_on_toggle_ai_hd = on_toggle_ai_hd;
    g_on_toggle_fullscreen = on_toggle_fullscreen;
    g_on_toggle_settings_menu = on_toggle_settings_menu;
    g_on_sdl_event = on_sdl_event;
}

void spidey_input_init() {
    SDL_GameControllerEventState(SDL_ENABLE);
    std::lock_guard<std::mutex> lk(g_input_mtx);
    if (!g_cfg_initialized) {
        spidey_input_reset_defaults(g_cfg);
        g_cfg_initialized = true;
    }
    int n = SDL_NumJoysticks();
    for (int i = 0; i < n; ++i) {
        try_open_controller(i);
    }
    printf("[SpideyInput] Hotkeys: F2/Home=HD Settings & Remap | F11/Alt+Enter=Fullscreen | F6=4x AI Textures | F1=RT64 Inspector\n");
    fflush(stdout);
}

void spidey_input_shutdown() {
    std::lock_guard<std::mutex> lk(g_input_mtx);
    for (int i = 0; i < kMaxPorts; ++i) {
        if (g_pads[i]) {
            SDL_GameControllerClose(g_pads[i]);
            g_pads[i] = nullptr;
            g_pad_ids[i] = -1;
        }
    }
}

void spidey_input_poll() {
    bool trigger_settings = false;
    bool trigger_fullscreen = false;
    bool trigger_ai_hd = false;
    bool trigger_inspector = false;

    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT ||
            (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE)) {
            if (g_on_quit) g_on_quit();
            return;
        }
        if (ev.type == SDL_WINDOWEVENT) {
            if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
                ev.window.event == SDL_WINDOWEVENT_MINIMIZED ||
                ev.window.event == SDL_WINDOWEVENT_HIDDEN) {
                g_window_focused.store(false);
            } else if (ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED ||
                       ev.window.event == SDL_WINDOWEVENT_RESTORED ||
                       ev.window.event == SDL_WINDOWEVENT_SHOWN) {
                std::lock_guard<std::mutex> lk(g_input_mtx);
                g_window_focused.store(query_window_focused_unlocked());
            }
        }
        if (ev.type == SDL_CONTROLLERDEVICEADDED) {
            std::lock_guard<std::mutex> lk(g_input_mtx);
            try_open_controller(ev.cdevice.which);
            continue;
        }
        if (ev.type == SDL_CONTROLLERDEVICEREMOVED) {
            std::lock_guard<std::mutex> lk(g_input_mtx);
            close_controller_by_id(ev.cdevice.which);
            continue;
        }

        // Handle global hotkeys before forwarding to ImGui (only when window has focus)
        if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
            bool focused_now = true;
            {
                std::lock_guard<std::mutex> lk(g_input_mtx);
                focused_now = query_window_focused_unlocked();
            }
            if (!focused_now) {
                continue;
            }
            SDL_Keycode sym = ev.key.keysym.sym;
            Uint16 mod = ev.key.keysym.mod;
            if (sym == SDLK_F4 && (mod & KMOD_ALT)) {
                if (g_on_quit) g_on_quit();
                return;
            }
            if (sym == SDLK_ESCAPE && spidey_input_is_remapping()) {
                spidey_input_cancel_remap();
                continue;
            }
            if (sym == SDLK_F11 || (sym == SDLK_RETURN && (mod & KMOD_ALT))) {
                trigger_fullscreen = true;
                continue;
            }
            if (sym == SDLK_F2 || sym == SDLK_HOME) {
                trigger_settings = true;
                continue;
            }
            if (sym == SDLK_F6) {
                trigger_ai_hd = true;
                continue;
            }
            if (sym == SDLK_F1) {
                trigger_inspector = true;
                continue;
            }
        }

        // Forward mouse/keyboard/window events to RT64 ImGui overlay
        if (g_on_sdl_event) {
            g_on_sdl_event(&ev);
        }
    }

    SDL_GameControllerUpdate();

    // Also allow Back + Start chord on controller to toggle the Settings Menu!
    static bool s_chord_prev = false;
    {
        std::lock_guard<std::mutex> lk(g_input_mtx);
        if (!g_cfg_initialized) {
            spidey_input_reset_defaults(g_cfg);
            g_cfg_initialized = true;
        }

        const bool window_focused = query_window_focused_unlocked();
        g_window_focused.store(window_focused);

        // When the window is unfocused (Alt+Tab, minimized, or typing in another app while
        // in windowed mode), completely ignore all keyboard, gamepad, chord, and remap inputs
        // and clear all latched buttons & rumble so background tasks can never control the game.
        if (!window_focused) {
            s_chord_prev = false;
            for (int i = 0; i < kMaxPorts; ++i) {
                SDL_GameController* pad = (g_pads[i] && SDL_GameControllerGetAttached(g_pads[i])) ? g_pads[i] : nullptr;
                SpideyPadSnapshot empty_snap{};
                empty_snap.has_gamepad = (pad != nullptr);
                g_snapshots[i] = empty_snap;
                g_latched_buttons[i] = 0;
                if (pad && g_rumble_state[i]) {
                    SDL_GameControllerRumble(pad, 0, 0, 0);
                    g_rumble_state[i] = false;
                }
                if (i == 0) {
                    g_status0.connected = (pad != nullptr);
                    g_status0.has_rumble = (pad != nullptr && SDL_GameControllerHasRumble(pad));
                    g_status0.name = pad ? (SDL_GameControllerName(pad) ? SDL_GameControllerName(pad) : "Gamepad") : "No Controller Detected";
                    g_status0.raw_lx = 0.0f; g_status0.raw_ly = 0.0f;
                    g_status0.raw_rx = 0.0f; g_status0.raw_ry = 0.0f;
                    g_status0.raw_lt = 0.0f; g_status0.raw_rt = 0.0f;
                    g_status0.active_n64_buttons = 0;
                }
            }
            return;
        }

        SDL_GameController* pad0 = (g_pads[0] && SDL_GameControllerGetAttached(g_pads[0])) ? g_pads[0] : nullptr;
        if (pad0) {
            bool chord_now = SDL_GameControllerGetButton(pad0, SDL_CONTROLLER_BUTTON_BACK)
                          && SDL_GameControllerGetButton(pad0, SDL_CONTROLLER_BUTTON_START);
            if (chord_now && !s_chord_prev && g_remap_action < 0) {
                trigger_settings = true;
            }
            s_chord_prev = chord_now;
        } else {
            s_chord_prev = false;
        }

        for (int i = 0; i < kMaxPorts; ++i) {
            uint16_t btns = 0;
            float sx = 0.0f, sy = 0.0f;
            SDL_GameController* pad = (g_pads[i] && SDL_GameControllerGetAttached(g_pads[i])) ? g_pads[i] : nullptr;

            float lx = 0.0f, ly = 0.0f, rx = 0.0f, ry = 0.0f, lt = 0.0f, rt = 0.0f;
            if (pad) {
                lx = norm_axis(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX));
                ly = -norm_axis(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY));
                if (g_cfg.invert_y) ly = -ly;
                rx = norm_axis(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX));
                ry = -norm_axis(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY));
                lt = norm_axis(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT));
                rt = norm_axis(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT));

                // Interactive remap capture on Port 0
                if (i == 0 && g_remap_action >= 0) {
                    int hit = detect_any_pad_input(pad, rx, ry, lt, rt);
                    if (g_remap_wait_release) {
                        if (hit == PAD_NONE) g_remap_wait_release = false;
                    } else if (hit != PAD_NONE) {
                        if (g_remap_secondary) g_cfg.secondary[g_remap_action] = hit;
                        else                   g_cfg.primary[g_remap_action] = hit;
                        printf("[SpideyInput] Remapped %s (%s) -> %s\n",
                            spidey_action_name(g_remap_action),
                            g_remap_secondary ? "Alt" : "Primary",
                            spidey_pad_input_name(hit));
                        fflush(stdout);
                        g_remap_action = -1;
                        g_remap_just_completed.store(true);
                    }
                } else {
                    float gx = 0.0f, gy = 0.0f;
                    apply_radial_deadzone(lx, ly, g_cfg.left_deadzone, gx, gy);
                    sx = gx;
                    sy = gy;

                    for (int a = 0; a < SPIDEY_ACT_COUNT; ++a) {
                        int p_in = g_cfg.primary[a];
                        int s_in = g_cfg.secondary[a];
                        bool p_is_rstick = (p_in >= PAD_RSTICK_UP && p_in <= PAD_RSTICK_RIGHT);
                        bool s_is_rstick = (s_in >= PAD_RSTICK_UP && s_in <= PAD_RSTICK_RIGHT);
                        bool hit = false;
                        if (p_in != PAD_NONE && (!p_is_rstick || g_cfg.right_stick_c_buttons)) {
                            hit = hit || is_pad_input_active(pad, p_in, rx, ry, lt, rt, kRightStickThreshold);
                        }
                        if (s_in != PAD_NONE && (!s_is_rstick || g_cfg.right_stick_c_buttons)) {
                            hit = hit || is_pad_input_active(pad, s_in, rx, ry, lt, rt, kRightStickThreshold);
                        }
                        if (hit) btns |= spidey_action_bit(a);
                    }
                }
            }

            if (i == 0) {
                g_status0.connected = (pad != nullptr);
                g_status0.has_rumble = (pad != nullptr && SDL_GameControllerHasRumble(pad));
                g_status0.name = pad ? (SDL_GameControllerName(pad) ? SDL_GameControllerName(pad) : "Gamepad") : "No Controller Detected";
                g_status0.raw_lx = lx; g_status0.raw_ly = ly;
                g_status0.raw_rx = rx; g_status0.raw_ry = ry;
                g_status0.raw_lt = lt; g_status0.raw_rt = rt;
                g_status0.active_n64_buttons = btns;
            }

            if (i == 0 && !g_menu_capture.load()) {
                read_keyboard_port0(btns, sx, sy);
            }

            // While the Settings Overlay is open, suppress inputs going into the game
            if (g_menu_capture.load()) {
                btns = 0;
                sx = 0.0f;
                sy = 0.0f;
            }

            sx = std::clamp(sx, -1.0f, 1.0f);
            sy = std::clamp(sy, -1.0f, 1.0f);

            SpideyPadSnapshot snap{};
            snap.buttons = btns;
            snap.stick_x = sx;
            snap.stick_y = sy;
            snap.raw_x = static_cast<int8_t>(std::lround(sx * 80.0f));
            snap.raw_y = static_cast<int8_t>(std::lround(sy * 80.0f));
            snap.has_gamepad = (pad != nullptr);
            g_snapshots[i] = snap;
            // Latch button presses polled at 60+Hz so quick taps between 30Hz logic ticks are never dropped
            if (!g_menu_capture.load()) {
                g_latched_buttons[i] |= btns;
            } else {
                g_latched_buttons[i] = 0;
            }
        }
    }

    // Invoke hotkey callbacks outside lock
    if (trigger_fullscreen && g_on_toggle_fullscreen) g_on_toggle_fullscreen();
    if (trigger_settings && g_on_toggle_settings_menu) g_on_toggle_settings_menu();
    if (trigger_ai_hd && g_on_toggle_ai_hd) g_on_toggle_ai_hd();
    if (trigger_inspector && g_on_toggle_inspector) g_on_toggle_inspector();
}

SpideyPadSnapshot spidey_input_get_snapshot(int controller_num) {
    if (controller_num < 0 || controller_num >= kMaxPorts) return SpideyPadSnapshot{};
    std::lock_guard<std::mutex> lk(g_input_mtx);
    if (!g_window_focused.load()) {
        SpideyPadSnapshot empty{};
        empty.has_gamepad = g_snapshots[controller_num].has_gamepad;
        return empty;
    }
    return g_snapshots[controller_num];
}

SpideyPadSnapshot spidey_input_consume_snapshot(int controller_num) {
    if (controller_num < 0 || controller_num >= kMaxPorts) return SpideyPadSnapshot{};
    std::lock_guard<std::mutex> lk(g_input_mtx);
    if (!g_window_focused.load()) {
        g_latched_buttons[controller_num] = 0;
        SpideyPadSnapshot empty{};
        empty.has_gamepad = g_snapshots[controller_num].has_gamepad;
        return empty;
    }
    SpideyPadSnapshot snap = g_snapshots[controller_num];
    snap.buttons |= g_latched_buttons[controller_num];
    g_latched_buttons[controller_num] = 0;
    return snap;
}

bool spidey_input_get_n64(int controller_num, uint16_t* buttons, float* x, float* y) {
    if (controller_num < 0 || controller_num >= kMaxPorts || !buttons || !x || !y) return false;
    SpideyPadSnapshot snap = spidey_input_get_snapshot(controller_num);
    *buttons = snap.buttons;
    *x = snap.stick_x;
    *y = snap.stick_y;
    return (controller_num == 0) || snap.has_gamepad;
}

void spidey_input_set_rumble(int controller_num, bool rumble) {
    if (controller_num < 0 || controller_num >= kMaxPorts) return;
    std::lock_guard<std::mutex> lk(g_input_mtx);
    if (!g_pads[controller_num] || !SDL_GameControllerGetAttached(g_pads[controller_num])) return;
    if (!g_cfg.rumble_enabled || !g_window_focused.load()) rumble = false;
    if (g_rumble_state[controller_num] == rumble && !rumble) return;
    g_rumble_state[controller_num] = rumble;
    if (rumble) {
        float s = std::clamp(g_cfg.rumble_strength, 0.0f, 1.0f);
        uint16_t lo = static_cast<uint16_t>(0xB000 * s);
        uint16_t hi = static_cast<uint16_t>(0xE000 * s);
        SDL_GameControllerRumble(g_pads[controller_num], lo, hi, 250);
    } else {
        SDL_GameControllerRumble(g_pads[controller_num], 0, 0, 0);
    }
}

#pragma once

#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

// Called from N64 libmus hooks whenever MusStartEffect starts a sound effect / voice line
// and whenever MusHandleStop stops a playing audio handle.
void spidey_subtitles_on_sound_start_begin(uint32_t sound_id);
void spidey_subtitles_on_sound_start_end(uint32_t handle);
void spidey_subtitles_on_handle_stop(uint32_t handle);
void spidey_subtitles_clear();

#ifdef __cplusplus
}

// Updates pause state (from CGame/main loop) and renders the active subtitle overlay inside RT64's ImGui HUD pass.
void spidey_subtitles_set_paused(bool paused);
void spidey_subtitles_draw();

#endif

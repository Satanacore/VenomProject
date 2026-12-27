#pragma once

#include <cstdint>

namespace RT64 {
    struct GBI;
    struct State;
    struct Application;
}

struct SpideyInterpStats {
    uint32_t tagged_projs = 0;
    uint32_t tagged_world = 0;
    uint32_t matched_projs = 0;
    uint32_t total_projs = 0;
    uint32_t matched_world = 0;
    uint32_t total_world = 0;
};

// Wraps F3DEX2 G_MTX / G_DL / G_ENDDL on the RT64 GBI table to tag every camera,
// Spider-Man limb/bone, enemy, and dynamic world object with consistent RT64 TransformGroup IDs.
void spidey_interp_hook_gbi(RT64::GBI* gbi);

// Resets per-frame DL stack / transform counters and tells RT64 the native 30Hz logic tick rate.
void spidey_interp_begin_frame(RT64::State* state);

// Reads live RT64 GameFrame interpolation match statistics for diagnostics / menu telemetry.
SpideyInterpStats spidey_interp_get_stats(RT64::Application* app);

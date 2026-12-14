// The Neo RR project's C++ Ray Reconstruction module (rr-project/PROGRESS.md, Phase 2).
//
// Written from larp-rr's findings (rr-project/AUDIT.md): the guides DLSS-RR needs come from the title's
// G-buffer pass (six colour targets and depth), its specular hit distance from the reflections' spatial
// filter, its camera from the viewport record. Only the Rust layer sees the title's draws, so it calls
// hooks set here (patches/rust/rr/0312 rrbridge.rs); everything else is done here.
//
// Step A (this): watch. The G-buffer hook keeps the last G-buffer bound and the upscale dispatch is
// compared with it; every 5 s an `rr-inputs` line says what was seen: how often, its size and formats,
// whether its motion-vector target and depth are the very resources the dispatch hands DLSS, and any
// other six-target sets. Nothing is changed. `LARP_NEO_RR=0` leaves the hook unset.
//
// Step B: the reflections' specular hit distance. The title reads it in its reflections' temporal resolve
// (CS_TemporalResolve2_Opaque_FrameStatistics, 71883e40620a567a, table 1 dword 16) and reuses its memory
// later in the frame, so right after that dispatch (patches/rust/rr/0313 rrbridge.rs) a compute pass of
// ours (rr_gpu.h) copies it into a texture of ours, kept for the run, which the debug view shows (F11,
// "hit distance"). `rr-hit` lines every 5 s; the first says the formats and sizes of the views asked of the
// program. `LARP_NEO_RR_HIT=0` only watches.
#pragma once

#include <cstdint>

namespace larp::app::rr_cpp {

// Whether the module runs (`LARP_NEO_RR`, on unless 0 or off).
bool enabled();

// Sets the Rust layer's hooks. Called once, when the upscaler's imports are bound (dlss_cpp).
void start();

// An upscale dispatch of the title (dlss_cpp): its colour, depth and motion vectors (the title's
// resources, as the description names them) and its render size.
void dispatch_seen(uintptr_t colour, uintptr_t depth, uintptr_t vectors, uint32_t render_width,
                   uint32_t render_height);

}  // namespace larp::app::rr_cpp

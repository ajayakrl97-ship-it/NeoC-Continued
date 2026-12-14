// The Neo RR project's C++ DLSS module (rr-project/AUDIT.md).
//
// Step 1: an audit in front of the Rust layer's FidelityFX dispatch. Every upscale dispatch the
// title makes passes through here first: what it hands its upscaler (jitter, motion-vector scale,
// exposure, the reactive and transparency masks, the camera's planes and field of view, resets,
// flags) is summed and written to the log every 5 s as `dlss-audit` lines, then the dispatch goes
// on to the Rust layer. `LARP_NEO_DLSS_AUDIT=0` turns the audit lines off.
//
// Step 2: a camera-cut detector. The audit found the title sets its reset about once in three
// minutes, too few for the camera cuts of cutscenes. The title's camera of each dispatch (the
// viewport record frame generation reads) is compared with the one before: a jump in position,
// a turn or a change of field of view no camera makes in one frame sets the dispatch's reset, so
// DLSS (and frame generation, which reads the same description) drops its history instead of
// ghosting the previous shot. Each cut is logged as a `dlss-cut` line, with whether the title
// reset there too. `LARP_NEO_DLSS_CUTS=0` turns it off, `=log` logs cuts without resetting.
// Thresholds: `LARP_NEO_DLSS_CUT_METRES` (default 12), `LARP_NEO_DLSS_CUT_DEGREES` (default 50).
//
// The wrapper stays out of the way (the Rust function bound directly) when both are off.
#pragma once

#include <cstdint>

namespace larp::app::layer {
struct Camera;
}

namespace larp::app::dlss_cpp {

// The function to bind to the title's `ffxDispatch` import in place of `rust_dispatch`: the
// wrapper, which calls `rust_dispatch` itself, or `rust_dispatch` when audit and cuts are off.
uintptr_t wrap_dispatch(uintptr_t rust_dispatch);

// Sets what reads the title's camera on the thread that records its upscale dispatch (the
// source frame generation gets, title_hooks::camera_source). Without it no cut is detected.
void set_camera_source(bool (*source)(layer::Camera* out));

// The title's camera of the frame the calling thread records (the source set above); false without one.
bool read_camera(layer::Camera* out);

}  // namespace larp::app::dlss_cpp

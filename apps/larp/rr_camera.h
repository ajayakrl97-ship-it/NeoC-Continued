// The Neo RR project's camera for Ray Reconstruction (port step 4, rr-project/PORT-MAP.md): world-to-view and
// view-to-clip as DLSS-RR wants them (row-major, row vectors, left-handed, unjittered), from the title's CPU
// camera (title_hooks::camera, the viewport record frame generation reads) and, where the reflections'
// shaders gave one, the GPU camera rr_cpp decodes from their ray buffer and constants; and the matrix from
// a point relative to this frame's camera to the previous frame's clip space, which the specular motion
// vectors need.
//
// Ported from larp-rr (rickestrickster/larp 92d655d, GPL-3.0): crates/larp-gpu/src/dlssfg.rs
// current_view_frame, ViewFrame::with_gpu_camera_origin, ViewFrame::cam_rel_to_prev_clip, and the GPU
// origin's tracking in dlssrr.rs unpack. Pure functions: unit-tested on Linux.
#pragma once

#include <array>
#include <cstdint>

namespace larp::app::rr_camera {

using M4 = std::array<std::array<double, 4>, 4>;
using M4f = std::array<std::array<float, 4>, 4>;

struct Frame {
  M4 from_world{};  // world to view (left-handed: the view's z axis flipped)
  M4 to_clip{};     // view to clip, unjittered
  double pos[3] = {};
  float right[3] = {}, up[3] = {}, back[3] = {};  // the camera's axes in the world (right-handed, as the title's)
  float inv_sx = 0, inv_sy = 0;                  // 1 / to_clip[0][0], 1 / to_clip[1][1]
  float near_p = 0, far_p = 0;                   // near < far
  bool inverted = false;
};

// The frame from the title's CPU camera (matrix rows right, up, back, position; near, far, vertical field
// of view in degrees), if it is a camera and the one the dispatch was made from: its planes (either way
// round) and its vertical field of view (radians) match the dispatch's. `width` x `height`: render size.
bool from_cpu(const float matrix[4][4], float cam_near, float cam_far, float cam_fov_degrees, const float planes[2],
              float fov, bool inverted, uint32_t width, uint32_t height, Frame* out);

// The frame with the GPU camera's axes and inverse scales, placed at `origin`; *align: the smallest dot
// product of the GPU axes with the CPU ones (1: the same).
Frame with_gpu(const Frame& cpu, const double right[3], const double up[3], const double back[3], double inv_sx,
               double inv_sy, const double origin[3], double* align);

// The origin to place the GPU camera at: the last origin moved by the GPU's per-frame move, unless that is
// more than 15 m from the CPU camera (or there is no last origin, or no move): the CPU camera's position.
void next_origin(const double* last, const double* move, const double cpu[3], double out[3]);

// From a point relative to `now`'s camera position (world axes) to `prev`'s clip space.
M4 rel_to_prev_clip(const Frame& now, const Frame& prev);

M4 mul(const M4& a, const M4& b);
M4f single(const M4& m);

}  // namespace larp::app::rr_camera

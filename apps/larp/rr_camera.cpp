// The Neo RR project's camera for Ray Reconstruction (rr_camera.h).
#include "rr_camera.h"

#include <algorithm>
#include <cmath>

namespace larp::app::rr_camera {
namespace {

double dot(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// View to clip, left-handed (larp-rr's default; its LARP_DLSS_RR_RH is not carried): with the depth
// inverted near maps to 1 and far to 0.
M4 projection(double sx, double sy, double near_p, double far_p, bool inverted) {
  const double a = inverted ? -near_p / (far_p - near_p) : far_p / (far_p - near_p);
  const double b = inverted ? near_p * far_p / (far_p - near_p) : -near_p * far_p / (far_p - near_p);
  return M4{{{sx, 0, 0, 0}, {0, sy, 0, 0}, {0, 0, a, 1}, {0, 0, b, 0}}};
}

// World to view for axes `right`, `up`, `back` at `at`, the view's z axis flipped (left-handed).
M4 world_to_view(const double right[3], const double up[3], const double back[3], const double at[3]) {
  M4 m{{{right[0], up[0], back[0], 0},
        {right[1], up[1], back[1], 0},
        {right[2], up[2], back[2], 0},
        {-dot(at, right), -dot(at, up), -dot(at, back), 1}}};
  for (auto& row : m) row[2] = -row[2];
  return m;
}

}  // namespace

M4 mul(const M4& a, const M4& b) {
  M4 out{};
  for (int i = 0; i < 4; ++i)
    for (int j = 0; j < 4; ++j) {
      double v = 0;
      for (int k = 0; k < 4; ++k) v += a[i][k] * b[k][j];
      out[i][j] = v;
    }
  return out;
}

M4f single(const M4& m) {
  M4f out{};
  for (int i = 0; i < 4; ++i)
    for (int j = 0; j < 4; ++j) out[i][j] = static_cast<float>(m[i][j]);
  return out;
}

bool from_cpu(const float matrix[4][4], float cam_near, float cam_far, float cam_fov_degrees, const float planes[2],
              float fov, bool inverted, uint32_t width, uint32_t height, Frame* out) {
  double axis[4][3];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 3; ++c) {
      axis[r][c] = matrix[r][c];
      if (!std::isfinite(axis[r][c])) return false;
    }
  const auto unit = [&](int r) { return std::fabs(dot(axis[r], axis[r]) - 1.0) < 0.02; };
  const auto square = [&](int a, int b) { return std::fabs(dot(axis[a], axis[b])) < 0.02; };
  if (!(unit(0) && unit(1) && unit(2) && square(0, 1) && square(1, 2) && square(2, 0))) return false;
  const double near_p = std::min(cam_near, cam_far), far_p = std::max(cam_near, cam_far);
  const double fov_rad = cam_fov_degrees * (3.14159265358979323846 / 180.0);
  if (!(near_p > 0 && far_p > near_p && std::isfinite(far_p) && fov_rad > 0.01 && fov_rad < 3.1)) return false;
  // The record the dispatch's planes and field of view come from.
  const double least = std::min(planes[0], planes[1]), most = std::max(planes[0], planes[1]);
  const auto close = [](double a, double b) { return std::fabs(a - b) <= 1e-3 * std::max(std::fabs(a), std::fabs(b)); };
  if (!(close(near_p, least) && close(far_p, most) && close(fov_rad, fov))) return false;
  if (width == 0 || height == 0) return false;
  const double aspect = static_cast<double>(width) / height;
  const double sy = 1.0 / std::tan(fov_rad * 0.5), sx = sy / aspect;
  Frame f;
  f.from_world = world_to_view(axis[0], axis[1], axis[2], axis[3]);
  f.to_clip = projection(sx, sy, near_p, far_p, inverted);
  for (int i = 0; i < 3; ++i) {
    f.pos[i] = axis[3][i];
    f.right[i] = static_cast<float>(axis[0][i]);
    f.up[i] = static_cast<float>(axis[1][i]);
    f.back[i] = static_cast<float>(axis[2][i]);
  }
  f.inv_sx = static_cast<float>(1.0 / sx);
  f.inv_sy = static_cast<float>(1.0 / sy);
  f.near_p = static_cast<float>(near_p);
  f.far_p = static_cast<float>(far_p);
  f.inverted = inverted;
  *out = f;
  return true;
}

Frame with_gpu(const Frame& cpu, const double right[3], const double up[3], const double back[3], double inv_sx,
               double inv_sy, const double origin[3], double* align) {
  const double cr[3] = {cpu.right[0], cpu.right[1], cpu.right[2]};
  const double cu[3] = {cpu.up[0], cpu.up[1], cpu.up[2]};
  const double cb[3] = {cpu.back[0], cpu.back[1], cpu.back[2]};
  *align = std::min({dot(right, cr), dot(up, cu), dot(back, cb)});
  Frame f = cpu;
  f.from_world = world_to_view(right, up, back, origin);
  f.to_clip = projection(1.0 / inv_sx, 1.0 / inv_sy, cpu.near_p, cpu.far_p, cpu.inverted);
  for (int i = 0; i < 3; ++i) {
    f.pos[i] = origin[i];
    f.right[i] = static_cast<float>(right[i]);
    f.up[i] = static_cast<float>(up[i]);
    f.back[i] = static_cast<float>(back[i]);
  }
  f.inv_sx = static_cast<float>(inv_sx);
  f.inv_sy = static_cast<float>(inv_sy);
  return f;
}

void next_origin(const double* last, const double* move, const double cpu[3], double out[3]) {
  for (int i = 0; i < 3; ++i) out[i] = cpu[i];
  if (last == nullptr || move == nullptr) return;
  double cand[3], d2 = 0;
  for (int i = 0; i < 3; ++i) {
    cand[i] = last[i] + move[i];
    d2 += (cand[i] - cpu[i]) * (cand[i] - cpu[i]);
  }
  if (d2 <= 225.0)
    for (int i = 0; i < 3; ++i) out[i] = cand[i];
}

M4 rel_to_prev_clip(const Frame& now, const Frame& prev) {
  const double d[3] = {now.pos[0] - prev.pos[0], now.pos[1] - prev.pos[1], now.pos[2] - prev.pos[2]};
  const M4& pf = prev.from_world;
  const M4 rel{{{pf[0][0], pf[0][1], pf[0][2], 0},
                {pf[1][0], pf[1][1], pf[1][2], 0},
                {pf[2][0], pf[2][1], pf[2][2], 0},
                {d[0] * pf[0][0] + d[1] * pf[1][0] + d[2] * pf[2][0],
                 d[0] * pf[0][1] + d[1] * pf[1][1] + d[2] * pf[2][1],
                 d[0] * pf[0][2] + d[1] * pf[1][2] + d[2] * pf[2][2], 1}}};
  return mul(rel, prev.to_clip);
}

}  // namespace larp::app::rr_camera

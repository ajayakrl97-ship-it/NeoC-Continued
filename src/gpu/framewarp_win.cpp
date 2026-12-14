// NVIDIA Reflex 2 Frame Warp ("Latewarp", NGX feature 15) for NeoC.
#include "larp/gpu/framewarp.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "larp/core/log.h"
#include "larp/gpu/dlss.h"
#include "larp/gpu/dlss_ngx.h"
#include "larp/gpu/dlssfg.h"

namespace larp::gpu::framewarp {

namespace {

constexpr std::string_view kModule = "larp_gpu::framewarp";
constexpr i32 kNgxFeatureLatewarp = 15;
constexpr f64 kPi = 3.14159265358979323846;

bool parse_env_bool(const char* name) {
  char buf[64]{};
  const DWORD n = GetEnvironmentVariableA(name, buf, sizeof(buf));
  if (n == 0 || n >= sizeof(buf)) return false;
  std::string s(buf, n);
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s == "1" || s == "on" || s == "true" || s == "yes";
}

f32 parse_env_reach_deg() {
  char buf[64]{};
  const DWORD n = GetEnvironmentVariableA("LARP_FRAME_WARP_REACH", buf, sizeof(buf));
  if (n == 0 || n >= sizeof(buf)) return 1.9f;
  char* end = nullptr;
  const f32 v = std::strtof(buf, &end);
  if (end == buf || !std::isfinite(v)) return 1.9f;
  return std::clamp(v, 0.5f, 4.0f);
}

void barrier_one(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES before,
                 D3D12_RESOURCE_STATES after) {
  if (before == after) return;
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition.pResource = r;
  b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore = before;
  b.Transition.StateAfter = after;
  list->ResourceBarrier(1, &b);
}

ID3D12Resource* make_tex(ID3D12Device* device, u32 width, u32 height, DXGI_FORMAT fmt, D3D12_RESOURCE_FLAGS flags,
                         D3D12_RESOURCE_STATES initial) {
  D3D12_HEAP_PROPERTIES hp{};
  hp.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  desc.Width = width;
  desc.Height = height;
  desc.DepthOrArraySize = 1;
  desc.MipLevels = 1;
  desc.Format = fmt;
  desc.SampleDesc = {1, 0};
  desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  desc.Flags = flags;
  ID3D12Resource* res = nullptr;
  const HRESULT hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, initial, nullptr,
                                                     __uuidof(ID3D12Resource), reinterpret_cast<void**>(&res));
  if (FAILED(hr)) return nullptr;
  return res;
}

struct State {
  std::mutex lock;
  void* handle = nullptr;
  dlss::Params* params = nullptr;
  ID3D12Resource* src_copy = nullptr;
  ID3D12Resource* dst_uav = nullptr;
  u32 width = 0;
  u32 height = 0;
  i32 format = 0;
  u32 frame_id = 0;
  u64 warped_frames = 0;
  u64 skipped_frames = 0;
  u32 consecutive_failures = 0;
  bool disabled = false;
  bool first_ok_logged = false;
  bool first_skip_logged = false;
  // Keep previous frame's inputs alive for one frame so the GPU finishes reading depth/vectors.
  std::shared_ptr<dlssfg::InputCopies> held_copies;

  void release_all() {
    if (handle != nullptr || params != nullptr) {
      if (const dlss::Ngx* n = dlss::ngx()) {
        auto guard = dlss::lock();
        if (handle != nullptr && n->release != nullptr) (void)n->release(handle);
        if (params != nullptr && n->destroy != nullptr) (void)n->destroy(params);
      }
      handle = nullptr;
      params = nullptr;
    }
    if (src_copy != nullptr) {
      src_copy->Release();
      src_copy = nullptr;
    }
    if (dst_uav != nullptr) {
      dst_uav->Release();
      dst_uav = nullptr;
    }
    held_copies.reset();
    width = 0;
    height = 0;
    format = 0;
  }
};

State& state() {
  static State s;
  return s;
}

bool ensure_ready(State& s, ID3D12Device* device, ID3D12GraphicsCommandList* list, u32 width, u32 height, i32 format) {
  if (s.handle != nullptr && s.width == width && s.height == height && s.format == format) return true;
  if (s.handle != nullptr) s.release_all();

  const dlss::Ngx* n = dlss::ngx();
  if (n == nullptr || n->allocate == nullptr || n->create == nullptr || n->evaluate == nullptr) {
    log_text(Level::Warn, kModule, "frame warp (Reflex 2): NGX is not ready; disabling for this run");
    s.disabled = true;
    return false;
  }

  const DXGI_FORMAT dxgi_fmt = static_cast<DXGI_FORMAT>(format);
  s.src_copy = make_tex(device, width, height, dxgi_fmt, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
  s.dst_uav =
      make_tex(device, width, height, dxgi_fmt, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
  if (s.src_copy == nullptr || s.dst_uav == nullptr) {
    log_text(Level::Warn, kModule,
             std::format("frame warp (Reflex 2): failed to create {}x{} format={} scratch textures; disabling", width,
                         height, format));
    s.release_all();
    s.disabled = true;
    return false;
  }

  dlss::Params* p = nullptr;
  void* h = nullptr;
  u32 res = 0;
  {
    auto guard = dlss::lock();
    res = n->allocate(&p);
    if (dlss::succeeded(res) && p != nullptr) {
      const dlss::Map map{p, n->layout};
      map.set_u32("Latewarp.Output.Width", width);
      map.set_u32("Latewarp.Output.Height", height);
      res = n->create(list, kNgxFeatureLatewarp, p, &h);
    }
  }
  if (!dlss::succeeded(res) || h == nullptr) {
    if (p != nullptr && n->destroy != nullptr) {
      auto guard = dlss::lock();
      (void)n->destroy(p);
    }
    log_text(Level::Warn, kModule,
             std::format("frame warp (Reflex 2): NGX feature 15 (Latewarp) CreateFeature failed result={:#010x} "
                         "(ensure nvngx_latewarp.dll is in bin\\dlss\\); disabling",
                         res));
    s.release_all();
    s.disabled = true;
    return false;
  }

  s.params = p;
  s.handle = h;
  s.width = width;
  s.height = height;
  s.format = format;
  log_text(Level::Info, kModule,
           std::format("frame warp (Reflex 2): NGX feature 15 created {}x{} format={} reach={:.1f} deg", width, height,
                       format, parse_env_reach_deg()));
  return true;
}

// Builds a PURE-ROTATION target view pinned to `rendered`'s exact camera position.
// Never warps translation (translational depth reprojection creates disocclusion cuts around
// the 3rd-person character). Returns false on cuts/teleports or when camera isn't rotating.
bool compute_target_view(const dlssfg::View& rendered, const dlssfg::View& fresh, f32 max_reach_deg,
                         dlssfg::View& out_target) {
  // Position jump check (skip on camera cuts / teleports > 5 m).
  const f64 dx = fresh.to_world[3][0] - rendered.to_world[3][0];
  const f64 dy = fresh.to_world[3][1] - rendered.to_world[3][1];
  const f64 dz = fresh.to_world[3][2] - rendered.to_world[3][2];
  const f64 dist2 = dx * dx + dy * dy + dz * dz;
  if (!std::isfinite(dist2) || dist2 > 25.0) return false;

  const auto dot3 = [](const std::array<f64, 3>& a, const std::array<f64, 3>& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  };
  const auto cross3 = [](const std::array<f64, 3>& a, const std::array<f64, 3>& b) {
    return std::array<f64, 3>{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
  };
  const auto norm3 = [&](const std::array<f64, 3>& a) -> std::optional<std::array<f64, 3>> {
    const f64 len = std::sqrt(dot3(a, a));
    if (!std::isfinite(len) || len < 1e-6) return std::nullopt;
    return std::array<f64, 3>{a[0] / len, a[1] / len, a[2] / len};
  };

  const std::array<f64, 3> rr{rendered.to_world[0][0], rendered.to_world[0][1], rendered.to_world[0][2]};
  const std::array<f64, 3> ru{rendered.to_world[1][0], rendered.to_world[1][1], rendered.to_world[1][2]};
  const std::array<f64, 3> rb{rendered.to_world[2][0], rendered.to_world[2][1], rendered.to_world[2][2]};
  const std::array<f64, 3> at{rendered.to_world[3][0], rendered.to_world[3][1], rendered.to_world[3][2]};

  const std::array<f64, 3> fr{fresh.to_world[0][0], fresh.to_world[0][1], fresh.to_world[0][2]};
  const std::array<f64, 3> fu{fresh.to_world[1][0], fresh.to_world[1][1], fresh.to_world[1][2]};
  const std::array<f64, 3> fb{fresh.to_world[2][0], fresh.to_world[2][1], fresh.to_world[2][2]};

  // Rotation angle between rendered and fresh look axes.
  const f64 d_back = std::clamp(dot3(rb, fb), -1.0, 1.0);
  const f64 d_right = std::clamp(dot3(rr, fr), -1.0, 1.0);
  const f64 angle_deg = std::max(std::acos(d_back), std::acos(d_right)) * (180.0 / kPi);
  if (!std::isfinite(angle_deg) || angle_deg > 25.0) return false;
  // Skip warp when camera is not rotating (e.g. straight walking) — zero distortion, zero cost.
  if (angle_deg < 0.02) return false;

  std::array<f64, 3> nr = fr;
  std::array<f64, 3> nu = fu;
  std::array<f64, 3> nb = fb;
  if (angle_deg > static_cast<f64>(max_reach_deg)) {
    // Clamp rotation to max_reach_deg and Gram-Schmidt orthonormalize cleanly.
    const f64 t = static_cast<f64>(max_reach_deg) / angle_deg;
    const std::array<f64, 3> lb{rb[0] + t * (fb[0] - rb[0]), rb[1] + t * (fb[1] - rb[1]), rb[2] + t * (fb[2] - rb[2])};
    const std::array<f64, 3> lu{ru[0] + t * (fu[0] - ru[0]), ru[1] + t * (fu[1] - ru[1]), ru[2] + t * (fu[2] - ru[2])};
    const auto b_unit = norm3(lb);
    if (!b_unit) return false;
    nb = *b_unit;
    const auto r_unit = norm3(cross3(lu, nb));
    if (!r_unit) return false;
    nr = *r_unit;
    nu = cross3(nb, nr);
  }

  // Rebuild `from_world` with pure rotation (nr, nu, nb) at `rendered`'s EXACT position `at`.
  out_target = rendered;
  out_target.to_world = dlssfg::M4{{{nr[0], nr[1], nr[2], 0.0},
                                    {nu[0], nu[1], nu[2], 0.0},
                                    {nb[0], nb[1], nb[2], 0.0},
                                    {at[0], at[1], at[2], 1.0}}};
  out_target.from_world = dlssfg::M4{{{nr[0], nu[0], nb[0], 0.0},
                                      {nr[1], nu[1], nb[1], 0.0},
                                      {nr[2], nu[2], nb[2], 0.0},
                                      {-dot3(at, nr), -dot3(at, nu), -dot3(at, nb), 1.0}}};
  return true;
}

}  // namespace

bool wanted() noexcept {
  static const bool on = parse_env_bool("LARP_FRAME_WARP");
  return on;
}

void before_resize() noexcept {
  if (!wanted()) return;
  State& s = state();
  const std::lock_guard guard(s.lock);
  s.release_all();
}

ID3D12Resource* record(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* source, u32 width,
                       u32 height, i32 format) {
  if (!wanted()) return nullptr;
  if (device == nullptr || list == nullptr || source == nullptr || width == 0 || height == 0) return nullptr;

  State& s = state();
  const std::lock_guard guard(s.lock);
  if (s.disabled) return nullptr;

  // Grab the latest submitted upscaler inputs (depth, motion vectors, rendered camera).
  std::optional<dlssfg::Inputs> submitted;
  {
    dlssfg::detail::InputState& in = dlssfg::detail::inputs_state();
    std::lock_guard held(in.submitted_lock);
    submitted = std::exchange(in.submitted, std::nullopt);
  }
  if (!submitted || !submitted->camera || !submitted->copies || submitted->copies->depth == nullptr) {
    ++s.skipped_frames;
    return nullptr;
  }

  const std::optional<dlssfg::View> rendered = dlssfg::View::of(*submitted->camera, submitted->view_inputs());
  if (!rendered) {
    ++s.skipped_frames;
    return nullptr;
  }

  // Read the freshest game-thread camera right before Present.
  dlssfg::View target = *rendered;
  if (const dlssfg::CameraSource cam_src = dlssfg::camera_source()) {
    if (const std::optional<dlssfg::Camera> fresh_cam = cam_src()) {
      if (const std::optional<dlssfg::View> fresh_view = dlssfg::View::of(*fresh_cam, submitted->view_inputs())) {
        static const f32 reach = parse_env_reach_deg();
        if (!compute_target_view(*rendered, *fresh_view, reach, target)) {
          ++s.skipped_frames;
          return nullptr;
        }
      }
    }
  }

  if (!ensure_ready(s, device, list, width, height, format)) return nullptr;

  const dlss::Ngx* n = dlss::ngx();
  if (n == nullptr || n->evaluate == nullptr) return nullptr;

  // Keep depth/vectors alive until next frame.
  s.held_copies = submitted->copies;

  // Copy presented colour into our NON_PIXEL_SHADER_RESOURCE scratch texture (`source` is in COPY_SOURCE).
  list->CopyResource(s.src_copy, source);
  barrier_one(list, s.src_copy, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
  barrier_one(list, s.dst_uav, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

  const dlssfg::F4 rendered_w2v = dlssfg::single(rendered->from_world);
  const dlssfg::F4 rendered_v2c = dlssfg::single(rendered->to_clip);
  const dlssfg::F4 target_w2v = dlssfg::single(target.from_world);
  const dlssfg::F4 target_v2c = dlssfg::single(target.to_clip);
  const u32 fid = ++s.frame_id;

  u32 res = 0;
  {
    auto ngx_guard = dlss::lock();
    const dlss::Map map{s.params, n->layout};
    map.set_resource("Latewarp.HudlessColor", s.src_copy);
    map.set_resource("Depth", submitted->copies->depth);
    map.set_resource("Output", s.dst_uav);
    map.set_resource("Latewarp.Backbuffer", nullptr);
    map.set_resource("Latewarp.UIColorAlpha", nullptr);
    map.set_resource("MotionVectors", submitted->copies->vectors);
    map.set_resource("Latewarp.NoWarpMask", nullptr);
    map.set_resource("Latewarp.MatrixBuffer", nullptr);

    map.set_pointer("Latewarp.WorldToViewMatrix", &target_w2v[0][0]);
    map.set_pointer("Latewarp.ViewToClipMatrix", &target_v2c[0][0]);
    map.set_pointer("Latewarp.PrevRenderedWorldToViewMatrix", &rendered_w2v[0][0]);
    map.set_pointer("Latewarp.PrevRenderedViewToClipMatrix", &rendered_v2c[0][0]);

    map.set_u32("Latewarp.HudlessColor.Subrect.Base.X", 0);
    map.set_u32("Latewarp.HudlessColor.Subrect.Base.Y", 0);
    map.set_u32("Latewarp.HudlessColor.Subrect.Width", width);
    map.set_u32("Latewarp.HudlessColor.Subrect.Height", height);
    map.set_u32("Latewarp.Output.Subrect.Base.X", 0);
    map.set_u32("Latewarp.Output.Subrect.Base.Y", 0);
    map.set_u32("Latewarp.Output.Subrect.Width", width);
    map.set_u32("Latewarp.Output.Subrect.Height", height);
    map.set_u32("Latewarp.Depth.Subrect.Base.X", 0);
    map.set_u32("Latewarp.Depth.Subrect.Base.Y", 0);
    map.set_u32("Latewarp.Depth.Subrect.Width", submitted->render[0]);
    map.set_u32("Latewarp.Depth.Subrect.Height", submitted->render[1]);

    map.set_i32("Latewarp.DepthInverted", submitted->depth_inverted ? 1 : 0);
    map.set_i32("Latewarp.IsRenderedFrame", 0);
    map.set_u32("Latewarp.EvalFlags", 0);
    map.set_u32("Latewarp.UsePremultiplyUIAlpha", 0);
    map.set_u32("Latewarp.FrameID", fid);

    res = n->evaluate(list, s.handle, s.params, nullptr);
  }

  // Restore scratch textures to their resting states for the next frame.
  barrier_one(list, s.src_copy, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
  barrier_one(list, s.dst_uav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);

  if (!dlss::succeeded(res)) {
    ++s.consecutive_failures;
    if (s.consecutive_failures == 1 || s.consecutive_failures >= 8) {
      log_text(Level::Warn, kModule,
               std::format("frame warp (Reflex 2): EvaluateFeature failed result={:#010x} (failures={})", res,
                           s.consecutive_failures));
    }
    if (s.consecutive_failures >= 8) {
      log_text(Level::Warn, kModule, "frame warp (Reflex 2): too many failures; disabling for this run");
      s.disabled = true;
    }
    return nullptr;
  }

  s.consecutive_failures = 0;
  ++s.warped_frames;
  if (!s.first_ok_logged) {
    s.first_ok_logged = true;
    log_text(Level::Info, kModule,
             std::format("frame warp (Reflex 2): active and warping frames ({}x{}, depth={}x{}, inverted={})", width,
                         height, submitted->render[0], submitted->render[1], submitted->depth_inverted ? 1 : 0));
  }
  return s.dst_uav;
}

}  // namespace larp::gpu::framewarp

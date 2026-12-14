// The Neo RR project's C++ Ray Reconstruction module: step A watching the inputs, step B the hit distance,
// port step 2 (rr-project/PORT-MAP.md) the RT normals, the GPU camera and the scene colour before
// transparency (rr_cpp.h). Port step 2 follows larp-rr (rickestrickster/larp 92d655d, dlssrr.rs:
// snapshot_hit_distance, decode_gpu_camera_buffers, snapshot_before_transparency; GPL-3.0).
#include "rr_cpp.h"

#include "layer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <mutex>
#include <string>

#if defined(_WIN32)
#include <d3d12.h>

#include "rr_gpu.h"
#endif
#include "dlss_cpp.h"
#include "rr_camera.h"
#include "rr_unpack_hlsl.h"

namespace larp::app::rr_cpp {
namespace {

// DXGI formats of the title's G-buffer views (AUDIT.md, larp-rr's findings).
constexpr uint32_t kRgba8Typeless = 27;
constexpr uint32_t kRgba8 = 28;
constexpr uint32_t kRgba8Srgb = 29;
constexpr uint32_t kRg16Float = 34;
constexpr uint32_t kTargets = 6;
constexpr uint32_t kMotionSlot = 4;

void say(const std::string& line) {
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fputc('\n', stdout);
  std::fflush(stdout);
}

std::string formats_text(const uint32_t* f, uint32_t n) {
  std::string s = "[";
  for (uint32_t i = 0; i < n; ++i) s += std::format("{}{}", i == 0 ? "" : " ", f[i]);
  return s + "]";
}

// RGBA8 (any view of it) in slots 0 to 3 and 5, RG16F in slot 4: the shape larp-rr found.
bool is_gbuffer(uint32_t count, const uint32_t* f) {
  if (count != kTargets) return false;
  for (uint32_t s = 0; s < kTargets; ++s) {
    const bool rgba8 = f[s] == kRgba8 || f[s] == kRgba8Srgb || f[s] == kRgba8Typeless;
    if (s == kMotionSlot ? f[s] != kRg16Float : !rgba8) return false;
  }
  return true;
}

// Step B: CS_TemporalResolve2_Opaque_FrameStatistics (larp-rr's findings, AUDIT.md) and the views asked of it:
// the hit distance (table 1, dword 16), the motion vectors (table 0, 528), the depth (table 0, 448), the RT
// normal and roughness after clearcoat, wetness and decals (table 1, 88), the reflections' ray buffer (table
// 1, 8) and the camera constants (table 1, 152).
constexpr uint64_t kResolveHash = 0x71883e40620a567aull;
[[maybe_unused]] constexpr uint32_t kHitView = 0, kVectorsView = 1, kDepthView = 2, kRtNormalView = 3, kRayView = 4,
                   kCameraView = 5, kResolveViews = 6;
const char* const kViewNames[kResolveViews] = {"hit distance", "motion vectors", "depth",
                                               "RT normal+roughness", "ray buffer", "camera constants"};

// Glass guides (Neo RR 12-13, ported from Darner v2026.12.12.03 crates/darner-gpu/src/dlss/rr/glass.rs,
// GPL-3.0-or-later): the title draws its glass after the G-buffer, so at a window RR otherwise gets the room
// behind the pane. The alpha reflection temporal resolve (1069ceb574bc92ca) reads the glass layer the alpha
// ray pre-pass traced from: table 0 dword 936 (R32G32_UINT, render size: word 0 = 12:12 octahedral normal in
// its low 24 bits + perceptual roughness n/31 in bits 24..28, word 1 = the glass depth) and the glass ray's
// distance at table 1 dword 16 (R16G16_FLOAT, half size; x below 0: the ray left the scene). Where the glass
// is in front of the upscale's depth, the glass pass after the decode writes the pane's normal, roughness,
// specular albedo (F0 0.04) and the ray's distance into the guides. LARP_NEO_RR_GLASS=0: the G-buffer's.
// Not taken from Darner: its reflector depth for the specular motion vectors (glass pixels keep the motion
// vectors the decode made from the surface behind).
constexpr uint64_t kGlassHash = 0x1069ceb574bc92caull;
constexpr uint32_t kGlassLayerView = 0, kGlassDistanceView = 1, kGlassViews = 2;

bool glass_on() {
  static const bool on = [] {
    const char* v = std::getenv("LARP_NEO_RR_GLASS");
    return !(v != nullptr && (v[0] == '0' || std::string(v) == "off"));
  }();
  return on;
}
// DXGI_FORMAT_R16G16B16A16_FLOAT: the scene colour's target.
constexpr uint32_t kRgba16Float = 10;
// Legacy resource state the module's textures rest in (D3D12_RESOURCE_STATE_UNORDERED_ACCESS).
[[maybe_unused]] constexpr uint32_t kRestState = 0x8;

// The camera of the reflections' shaders, rebuilt from their ray buffer and camera constants (larp-rr's
// decode_gpu_camera_buffers, proven there against SpatialFilter_Std and the temporal resolve's code):
// world-space axes, inverse projection scales, and the camera's exact move since the frame before.
struct GpuCamera {
  double right[3], up[3], back[3];
  double inv_sx = 0, inv_sy = 0;
  bool has_delta = false;
  double delta[3] = {};
};

double f_at(const uint8_t* b, size_t off) {
  float v;
  std::memcpy(&v, b + off, sizeof v);
  return v;
}
double dot3(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
void cross3(const double* a, const double* b, double* o) {
  o[0] = a[1] * b[2] - a[2] * b[1];
  o[1] = a[2] * b[0] - a[0] * b[2];
  o[2] = a[0] * b[1] - a[1] * b[0];
}
double norm3(const double* a) { return std::sqrt(dot3(a, a)); }
bool unit3(double* a, double min_len) {
  const double n = norm3(a);
  if (n < min_len) return false;
  for (int i = 0; i < 3; ++i) a[i] /= n;
  return true;
}

// `ray`: 52 bytes of the ray buffer; `prev`: 64 bytes at 416 of the camera constants (the camera-relative
// to previous-clip matrix), or null. False if the bytes are not a camera.
bool decode_camera(const uint8_t* ray, const uint8_t* prev, GpuCamera* out) {
  // ray(ndc_x, ndc_y) = ndc_x * Vx + ndc_y * Vy + Vz
  const double vx[3] = {f_at(ray, 16), f_at(ray, 28), f_at(ray, 40)};
  const double vy[3] = {f_at(ray, 20), f_at(ray, 32), f_at(ray, 44)};
  const double vz[3] = {f_at(ray, 24), f_at(ray, 36), f_at(ray, 48)};
  for (int i = 0; i < 3; ++i)
    if (!std::isfinite(vx[i]) || !std::isfinite(vy[i]) || !std::isfinite(vz[i])) return false;
  const double inv_sx = norm3(vx), inv_sy = norm3(vy), norm_vz = norm3(vz);
  if (!(inv_sx >= 0.05 && inv_sx < 6.0) || !(inv_sy >= 0.05 && inv_sy < 6.0) || !(norm_vz >= 0.90 && norm_vz < 1.10))
    return false;
  double right0[3] = {vx[0] / inv_sx, vx[1] / inv_sx, vx[2] / inv_sx};
  double up0[3] = {vy[0] / inv_sy, vy[1] / inv_sy, vy[2] / inv_sy};
  if (std::fabs(dot3(right0, up0)) > 0.02) return false;
  // Orthonormalised (strips the sub-pixel jitter in vz).
  double fwd[3];
  cross3(right0, up0, fwd);
  if (!unit3(fwd, 0.98)) return false;
  if (dot3(fwd, vz) < 0.0)
    for (double& v : fwd) v = -v;
  if (dot3(fwd, vz) / norm_vz < 0.995) return false;
  double up[3];
  cross3(fwd, right0, up);
  if (!unit3(up, 0.98)) return false;
  if (dot3(up, up0) < 0.0)
    for (double& v : up) v = -v;
  double right[3];
  cross3(up, fwd, right);
  if (!unit3(right, 0.98)) return false;
  if (dot3(right, right0) < 0.0)
    for (double& v : right) v = -v;
  for (int i = 0; i < 3; ++i) {
    out->right[i] = right[i];
    out->up[i] = up[i];
    out->back[i] = -fwd[i];
  }
  out->inv_sx = inv_sx;
  out->inv_sy = inv_sy;
  out->has_delta = false;
  if (prev != nullptr) {
    // prev_clip = [q, 1] * M_prev = (q + d) * A_prev: solve the 3x3 system for the camera's move d.
    double m[4][4];
    bool finite = true;
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c) {
        m[r][c] = f_at(prev, static_cast<size_t>(r * 4 + c) * 4);
        finite = finite && std::isfinite(m[r][c]);
      }
    if (finite) {
      const double c0[3] = {m[0][0], m[0][1], m[0][3]}, c1[3] = {m[1][0], m[1][1], m[1][3]},
                   c2[3] = {m[2][0], m[2][1], m[2][3]}, rhs[3] = {m[3][0], m[3][1], m[3][3]};
      double t[3];
      cross3(c1, c2, t);
      const double det = dot3(c0, t);
      if (std::fabs(det) > 1e-6) {
        double d[3], u[3];
        d[0] = dot3(rhs, t) / det;
        cross3(rhs, c2, u);
        d[1] = dot3(c0, u) / det;
        cross3(c1, rhs, u);
        d[2] = dot3(c0, u) / det;
        if (std::isfinite(d[0]) && std::isfinite(d[1]) && std::isfinite(d[2]) && norm3(d) < 50.0) {
          out->has_delta = true;
          for (int i = 0; i < 3; ++i) out->delta[i] = d[i];
        }
      }
    }
  }
  return true;
}

// The last G-buffer bound.
struct GBuffer {
  std::array<uintptr_t, kTargets> title{};
  std::array<void*, kTargets> host{};
  std::array<uint32_t, kTargets> formats{};
  uintptr_t depth_title = 0;
  void* depth_host = nullptr;
  uint32_t size[2] = {};
  uint32_t depth_size[2] = {};
  int score = 0;  // how much it looks like the upscale dispatch's view (main_view_score)
};

// What the last 5 s saw.
struct Window {
  uint64_t gbuffer_binds = 0;
  uint64_t gbuffer_sets = 0;  // binds whose albedo target differs from the bind before
  uint64_t other_binds = 0;   // six targets and depth, another shape
  std::array<uint32_t, 8> other_formats{};
  uint32_t other_count = 0;
  uint64_t dispatches = 0;
  uint64_t no_gbuffer = 0;    // dispatches with no G-buffer seen since the one before
  uint64_t same_vectors = 0;  // the G-buffer's slot 4 is the dispatch's motion vectors
  uint64_t same_depth = 0;    // its depth is the dispatch's depth
  uint32_t render[2] = {};
  uint64_t gbuffer_passed = 0;  // later sets of a frame passed over: they fit the dispatch less (cutscenes)
  // Step B.
  uint64_t resolves = 0;          // dispatches of the watched program
  uint64_t resolve_vectors = 0;   // whose table 0 / 528 is the upscale dispatch's motion vectors
  uint64_t resolve_depth = 0;     // whose table 0 / 448 is the upscale dispatch's depth
  uint64_t hit_copies = 0;        // copies of the hit distance recorded
  uint64_t no_hit = 0;            // no hit-distance view in the table entry
  // Port step 2.
  uint64_t rt_normal_copies = 0;  // copies of the RT normal+roughness recorded
  uint64_t cameras = 0;           // GPU cameras decoded
  uint64_t camera_failed = 0;     // ray buffer or constants there but not a camera
  uint64_t camera_moves = 0;      // of those, with the per-frame move
  double move_max = 0;            // the largest move, metres
  uint64_t scene_binds = 0;       // one RGBA16F target + the G-buffer's depth, at its size
  uint64_t trans_copies = 0;      // scene colour copies (the first such bind of a frame)
  uint64_t trans_failed = 0;
  // Glass guides.
  uint64_t glass_resolves = 0;    // dispatches of the alpha resolve (1069ceb574bc92ca)
  uint64_t glass_copies = 0;      // of those, with the glass layer and distance copied
  uint64_t glass_applied = 0;     // decodes the glass pass ran after
};

std::mutex g_mutex;
bool g_have = false;
GBuffer g_last;
uint64_t g_binds_since_dispatch = 0;
Window g_window;
bool g_said_found = false;
// The upscale dispatch's depth and motion vectors, the last seen.
uintptr_t g_dispatch_depth = 0;
uintptr_t g_dispatch_vectors = 0;
// The upscale dispatch's render size, the last seen (kept across report windows).
uint32_t g_render[2] = {};
bool g_said_resolve = false;
std::string g_hit_state = "none yet";
std::string g_rt_normal_state = "none yet";
std::string g_trans_state = "none yet";
bool g_said_camera = false;
bool g_trans_this_frame = false;  // the scene colour was copied since the last upscale dispatch
GpuCamera g_camera;
bool g_have_camera = false;
// Taken by the upscale hook (port step 3) and cleared there: what this frame copied or decoded.
bool g_hit_fresh = false, g_rt_normal_fresh = false, g_scene_fresh = false, g_camera_fresh = false;
bool g_glass_fresh = false;
std::string g_glass_state = "none yet";
bool g_said_glass = false;
uint64_t g_unpacks = 0;         // guides decoded, in the window
uint64_t g_given = 0;           // of those, given to the Rust layer for Ray Reconstruction
// Port step 4: the camera of the decodes, and of Ray Reconstruction later.
uint64_t g_cpu_frames = 0;      // upscale dispatches whose CPU camera is the dispatch's, in the window
uint64_t g_gpu_frames = 0;      // of those, synced with the GPU camera
uint64_t g_spec_mv_frames = 0;  // decodes with specular motion vectors
double g_align_min = 1.0;       // smallest dot of the GPU axes with the CPU ones, in the window
double g_origin_off_max = 0.0;  // largest distance of the GPU origin from the CPU camera, metres
[[maybe_unused]] bool g_origin_set = false;
[[maybe_unused]] double g_origin[3] = {};
[[maybe_unused]] bool g_prev_set = false;
[[maybe_unused]] rr_camera::Frame g_prev;
[[maybe_unused]] rr_camera::Frame g_frame;       // the last frame's camera, for Ray Reconstruction (step 5)
[[maybe_unused]] bool g_frame_set = false;
std::string g_unpack_state = "none yet";
[[maybe_unused]] bool g_said_unpack = false;
std::chrono::steady_clock::time_point g_since = std::chrono::steady_clock::now();

void size_of_texture([[maybe_unused]] void* texture, uint32_t out[2]) {
  out[0] = out[1] = 0;
#if defined(_WIN32)
  if (texture == nullptr) return;
  const D3D12_RESOURCE_DESC d = static_cast<ID3D12Resource*>(texture)->GetDesc();
  out[0] = static_cast<uint32_t>(d.Width);
  out[1] = d.Height;
#endif
}

// Under g_mutex: how much a G-buffer set looks like the view of the upscale dispatch (the last one seen):
// its size is the render size (4), its motion target the dispatch's vectors (2), its depth the dispatch's (1).
int main_view_score(const uint32_t size[2], uintptr_t motion, uintptr_t depth) {
  int s = 0;
  if (g_render[0] != 0 && size[0] == g_render[0] && size[1] == g_render[1]) s += 4;
  if (g_dispatch_vectors != 0 && motion == g_dispatch_vectors) s += 2;
  if (g_dispatch_depth != 0 && depth == g_dispatch_depth) s += 1;
  return s;
}

// D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | PIXEL_SHADER_RESOURCE: what NGX reads its inputs in.
[[maybe_unused]] constexpr uint32_t kReadState = 0x40 | 0x80;
#if defined(_WIN32)
ID3D12Resource* g_scene = nullptr;  // the scene colour before transparency; never released (as g_hit)
uint32_t g_scene_size[2] = {};
uint32_t g_scene_state = kRestState;  // its legacy state now (kReadState between a decode and the next copy)
#endif

// Under g_mutex, inside the targets hook: one colour target and depth were bound. The first bind of a frame
// of an RGBA16F target with the G-buffer's depth, at its size, is the scene's colour before glass and
// particles are drawn into it (larp-rr's snapshot_before_transparency): copied, through the Rust layer
// (patches/rust/rr/0314), which alone may move the target out of its render-target layout.
void scene_bound(uintptr_t title, [[maybe_unused]] void* host, uint32_t format, uintptr_t depth_title) {
  if (!g_have || format != kRgba16Float || depth_title != g_last.depth_title || host == nullptr) return;
  uint32_t size[2];
  size_of_texture(host, size);
  if (size[0] != g_last.size[0] || size[1] != g_last.size[1]) return;
  ++g_window.scene_binds;
  if (g_trans_this_frame) return;
  g_trans_this_frame = true;
#if defined(_WIN32)
  if (g_scene == nullptr || g_scene_size[0] != size[0] || g_scene_size[1] != size[1]) {
    ID3D12Device* device = nullptr;
    if (FAILED(static_cast<ID3D12Resource*>(host)->GetDevice(IID_PPV_ARGS(&device)))) return;
    device->Release();
    std::string why;
    ID3D12Resource* made = rr_gpu::make_texture(device, size[0], size[1], DXGI_FORMAT_R16G16B16A16_FLOAT,
                                                L"Neo RR scene colour before transparency", &why);
    if (made == nullptr) {
      ++g_window.trans_failed;
      g_trans_state = "no texture: " + why;
      return;
    }
    g_scene = made;
    g_scene_size[0] = size[0];
    g_scene_size[1] = size[1];
    g_scene_state = kRestState;
  }
  if (layer::rr_copy_title(title, g_scene, g_scene_state)) {
    ++g_window.trans_copies;
    g_scene_fresh = true;
    g_trans_state = std::format("kept, {}x{}", size[0], size[1]);
  } else {
    ++g_window.trans_failed;
    g_trans_state = "the Rust layer could not copy it";
  }
#else
  (void)title;
#endif
}

// On the threads that record the title's lists (patches/rust/rr/0312).
void targets_set(void* /*list*/, uint32_t count, const uintptr_t* title, void* const* host, const uint32_t* formats,
                 uintptr_t depth_title, void* depth_host) {
  if (title == nullptr || host == nullptr || formats == nullptr) return;
  std::lock_guard lock(g_mutex);
  if (count == 1) {
    scene_bound(title[0], host[0], formats[0], depth_title);
    return;
  }
  if (!is_gbuffer(count, formats)) {
    ++g_window.other_binds;
    if (g_window.other_count == 0) {
      g_window.other_count = count < 8 ? count : 8;
      for (uint32_t i = 0; i < g_window.other_count; ++i) g_window.other_formats[i] = formats[i];
    }
    return;
  }
  ++g_window.gbuffer_binds;
  // Neo RR (cutscenes): a frame can draw two G-buffers, the view DLSS gets (its render size, motion vectors and
  // depth) and another (1504x832 in cutscenes, other targets). The last one bound used to win, so the guides went
  // missing on most cutscene frames. Within a frame, a set that fits the dispatch less does not replace one that
  // fits it more; the first set of a frame is always taken.
  uint32_t size[2];
  size_of_texture(host[0], size);
  const int score = main_view_score(size, title[kMotionSlot], depth_title);
  if (g_have && g_binds_since_dispatch > 0 && score < g_last.score) {
    ++g_window.gbuffer_passed;
    return;
  }
  ++g_binds_since_dispatch;
  g_last.score = score;
  const bool new_set = !g_have || g_last.title[0] != title[0] || g_last.depth_title != depth_title;
  if (new_set) {
    ++g_window.gbuffer_sets;
    for (uint32_t i = 0; i < kTargets; ++i) {
      g_last.title[i] = title[i];
      g_last.host[i] = host[i];
      g_last.formats[i] = formats[i];
    }
    g_last.depth_title = depth_title;
    g_last.depth_host = depth_host;
    g_last.size[0] = size[0];
    g_last.size[1] = size[1];
    size_of_texture(depth_host, g_last.depth_size);
  }
  g_have = true;
  if (!g_said_found) {
    g_said_found = true;
    say(std::format("rr-inputs      G-buffer found: {}x{}, view formats {}, depth {}x{} (the guides come from it)",
                    g_last.size[0], g_last.size[1], formats_text(g_last.formats.data(), kTargets),
                    g_last.depth_size[0], g_last.depth_size[1]));
  }
}

bool hit_copy_on() {
  static const bool on = [] {
    const char* v = std::getenv("LARP_NEO_RR_HIT");
    return !(v != nullptr && (v[0] == '0' || std::string(v) == "off"));
  }();
  return on;
}

std::string texture_text([[maybe_unused]] void* texture) {
#if defined(_WIN32)
  if (texture == nullptr) return "none";
  const D3D12_RESOURCE_DESC d = static_cast<ID3D12Resource*>(texture)->GetDesc();
  return std::format("{}x{} format {}", d.Width, d.Height, static_cast<int>(d.Format));
#else
  return texture == nullptr ? "none" : "?";
#endif
}

#if defined(_WIN32)
// The copy of the hit distance: the title's texture as it is (its whole first subresource; the data is
// half render size in its top-left quarter), into a texture of ours of the same size, float4, kept for the
// run and shown by the debug view (F11, "hit distance").
const char* const kCopyHlsl = R"(
Texture2D<float4> src : register(t0);
RWTexture2D<float4> dst : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    dst.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    dst[id.xy] = src.Load(int3(id.xy, 0));
}
)";

rr_gpu::Pass g_copy;
bool g_copy_failed = false;
// The glass layer's copy: two words a pixel, copied as they are.
const char* const kCopyUintHlsl = R"(
Texture2D<uint2> src : register(t0);
RWTexture2D<uint2> dst : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    dst.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    dst[id.xy] = src.Load(int3(id.xy, 0));
}
)";
rr_gpu::Pass g_copy_uint;
ID3D12Resource* g_glass_layer = nullptr;     // as g_hit
uint32_t g_glass_layer_size[2] = {};
ID3D12Resource* g_glass_distance = nullptr;  // as g_hit
uint32_t g_glass_distance_size[2] = {};
bool g_glass_failed = false;
ID3D12Resource* g_hit = nullptr;  // never released: the view may still read it (replaced at most on a resize)
uint32_t g_hit_size[2] = {};
ID3D12Resource* g_rt_normal = nullptr;  // as g_hit
uint32_t g_rt_normal_size[2] = {};
// The copies' formats: the sources' own (hit distance RGBA16F, RT normal+roughness B8G8R8A8 read as RGBA), so
// the copy is exact; float4 (16 bytes a pixel) before 2026-12-12, two to four times the bytes for nothing.
constexpr DXGI_FORMAT kHitFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT kRtNormalFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

bool copy_into(ID3D12GraphicsCommandList* list, ID3D12Resource* source, ID3D12Resource** kept, uint32_t kept_size[2],
               const wchar_t* name, const char* label, bool show, DXGI_FORMAT format);

// Under g_mutex. True if the copy was recorded.
bool copy_hit(ID3D12GraphicsCommandList* list, ID3D12Resource* source) {
  return copy_into(list, source, &g_hit, g_hit_size, L"Neo RR hit distance", "hit distance", true, kHitFormat);
}

// Under g_mutex: a whole-texture copy of `source` (a texture the watched program reads) into *kept, a float4
// texture of ours of its size, made (again) as needed; `show`: the one the debug view's hit distance shows.
bool copy_into(ID3D12GraphicsCommandList* list, ID3D12Resource* source, ID3D12Resource** kept, uint32_t kept_size[2],
               const wchar_t* name, const char* label, bool show, DXGI_FORMAT format) {
  if (g_copy_failed) return false;
  ID3D12Device* device = nullptr;
  if (FAILED(list->GetDevice(IID_PPV_ARGS(&device)))) return false;
  device->Release();  // the device outlives the module; a weak pointer is enough
  std::string why;
  if (!g_copy.made() && !g_copy.make(device, kCopyHlsl, 1, 1, 0, &why)) {
    g_copy_failed = true;
    say("rr-hit         the copy pass could not be made, the hit distance is not kept: " + why);
    return false;
  }
  const D3D12_RESOURCE_DESC d = source->GetDesc();
  const uint32_t w = static_cast<uint32_t>(d.Width), h = d.Height;
  if (*kept == nullptr || kept_size[0] != w || kept_size[1] != h) {
    ID3D12Resource* made = rr_gpu::make_texture(device, w, h, format, name, &why);
    if (made == nullptr) {
      g_copy_failed = true;
      say(std::format("rr-hit         the copy's texture could not be made, the {} is not kept: {}", label, why));
      return false;
    }
    if (*kept != nullptr) say(std::format("rr-hit         the {}'s texture made again for {}x{}", label, w, h));
    *kept = made;
    kept_size[0] = w;
    kept_size[1] = h;
    if (show) layer::rr_set_hit_view(made);
  }
  const rr_gpu::View src[] = {{source, DXGI_FORMAT_UNKNOWN}};
  const rr_gpu::View dst[] = {{*kept, format}};
  g_copy.record(list, src, dst, nullptr, (w + 7) / 8, (h + 7) / 8);
  return true;
}
#endif

#if defined(_WIN32)
// Under g_mutex: the glass layer (uint2) and the glass ray's distance copied into textures of ours.
bool copy_glass(ID3D12GraphicsCommandList* list, ID3D12Resource* layer_src, ID3D12Resource* distance_src) {
  if (g_glass_failed) return false;
  ID3D12Device* device = nullptr;
  if (FAILED(list->GetDevice(IID_PPV_ARGS(&device)))) return false;
  device->Release();
  std::string why;
  if (!g_copy_uint.made() && !g_copy_uint.make(device, kCopyUintHlsl, 1, 1, 0, &why)) {
    g_glass_failed = true;
    say("rr-glass       the glass layer's copy pass could not be made, no glass guides: " + why);
    return false;
  }
  const D3D12_RESOURCE_DESC ld = layer_src->GetDesc();
  const D3D12_RESOURCE_DESC dd = distance_src->GetDesc();
  const bool layer_ok = ld.Format == DXGI_FORMAT_R32G32_UINT || ld.Format == DXGI_FORMAT_R32G32_TYPELESS;
  const bool distance_ok = dd.Format == DXGI_FORMAT_R16G16_FLOAT || dd.Format == DXGI_FORMAT_R16G16_TYPELESS;
  if (!layer_ok || !distance_ok) {
    g_glass_failed = true;
    say(std::format("rr-glass       unexpected formats (layer {}, distance {}): no glass guides",
                    static_cast<int>(ld.Format), static_cast<int>(dd.Format)));
    return false;
  }
  const uint32_t w = static_cast<uint32_t>(ld.Width), h = ld.Height;
  if (g_glass_layer == nullptr || g_glass_layer_size[0] != w || g_glass_layer_size[1] != h) {
    ID3D12Resource* made = rr_gpu::make_texture(device, w, h, DXGI_FORMAT_R32G32_UINT, L"Neo RR glass layer", &why);
    if (made == nullptr) {
      g_glass_failed = true;
      say("rr-glass       the glass layer's texture could not be made: " + why);
      return false;
    }
    g_glass_layer = made;
    g_glass_layer_size[0] = w;
    g_glass_layer_size[1] = h;
  }
  const rr_gpu::View src[] = {{layer_src, DXGI_FORMAT_R32G32_UINT}};
  const rr_gpu::View dst[] = {{g_glass_layer, DXGI_FORMAT_R32G32_UINT}};
  g_copy_uint.record(list, src, dst, nullptr, (w + 7) / 8, (h + 7) / 8);
  return copy_into(list, distance_src, &g_glass_distance, g_glass_distance_size, L"Neo RR glass ray distance",
                   "glass ray distance", false, DXGI_FORMAT_R16G16_FLOAT);
}
#endif

// Right after the alpha resolve's dispatch (1069ceb574bc92ca): its glass layer and ray distance kept.
bool glass_dispatched([[maybe_unused]] void* list, uint32_t count, void* const* host) {
  if (!glass_on() || host == nullptr || count < kGlassViews) return false;
  std::lock_guard lock(g_mutex);
  ++g_window.glass_resolves;
  if (!g_said_glass) {
    g_said_glass = true;
    say(std::format("rr-glass       the alpha reflections' temporal resolve (1069ceb574bc92ca) seen: glass layer {}; "
                    "glass ray distance {}",
                    texture_text(host[kGlassLayerView]), texture_text(host[kGlassDistanceView])));
  }
#if defined(_WIN32)
  if (host[kGlassLayerView] == nullptr || host[kGlassDistanceView] == nullptr) return false;
  auto* l = static_cast<ID3D12GraphicsCommandList*>(list);
  if (!copy_glass(l, static_cast<ID3D12Resource*>(host[kGlassLayerView]),
                  static_cast<ID3D12Resource*>(host[kGlassDistanceView]))) {
    return true;  // the uint copy may have been recorded
  }
  ++g_window.glass_copies;
  g_glass_fresh = true;
  g_glass_state = std::format("kept, layer {}x{}, distance {}x{}", g_glass_layer_size[0], g_glass_layer_size[1],
                              g_glass_distance_size[0], g_glass_distance_size[1]);
  return true;
#else
  return false;
#endif
}

// On the threads that record the title's lists (patches/rust/rr/0313): right after a watched program's
// dispatch.
bool dispatched(void* list, uint64_t hash, uint32_t count, const uintptr_t* title, void* const* host,
                const uint64_t* ranges);

bool resolve_dispatched([[maybe_unused]] void* list, uint64_t /*hash*/, uint32_t count, const uintptr_t* title,
                        void* const* host, const uint64_t* ranges) {
  if (title == nullptr || host == nullptr || ranges == nullptr || count < kResolveViews) return false;
  std::lock_guard lock(g_mutex);
  Window& w = g_window;
  ++w.resolves;
  w.resolve_vectors += title[kVectorsView] != 0 && title[kVectorsView] == g_dispatch_vectors;
  w.resolve_depth += title[kDepthView] != 0 && title[kDepthView] == g_dispatch_depth;
  if (!g_said_resolve) {
    g_said_resolve = true;
    std::string views;
    for (uint32_t i = 0; i < kResolveViews; ++i) {
      const std::string what = ranges[2 * i + 1] != 0
                                   ? std::format("memory {:#x}+{}", ranges[2 * i], ranges[2 * i + 1])
                                   : texture_text(host[i]);
      views += std::format("{}{}: {}", i == 0 ? "" : "; ", kViewNames[i], what);
    }
    say("rr-hit         the reflections' temporal resolve (71883e40620a567a) seen: " + views);
  }
  // The GPU camera: 52 bytes of the ray buffer, 64 at 416 of the camera constants.
  if (ranges[2 * kRayView + 1] >= 52) {
    uint8_t ray[52], prev[64];
    const bool have_prev = ranges[2 * kCameraView + 1] >= 480 &&
                           layer::rr_read_title(ranges[2 * kCameraView] + 416, prev, sizeof prev);
    GpuCamera cam;
    if (layer::rr_read_title(ranges[2 * kRayView], ray, sizeof ray) &&
        decode_camera(ray, have_prev ? prev : nullptr, &cam)) {
      ++w.cameras;
      g_camera = cam;
      g_have_camera = true;
      g_camera_fresh = true;
      if (cam.has_delta) {
        ++w.camera_moves;
        w.move_max = std::max(w.move_max, norm3(cam.delta));
      }
      if (!g_said_camera) {
        g_said_camera = true;
        say(std::format("rr-cam         GPU camera decoded: right {:.3f} {:.3f} {:.3f}, up {:.3f} {:.3f} {:.3f}, back "
                        "{:.3f} {:.3f} {:.3f}; inverse scales x {:.4f} y {:.4f} (vertical fov {:.1f} deg); per-frame "
                        "move {}",
                        cam.right[0], cam.right[1], cam.right[2], cam.up[0], cam.up[1], cam.up[2], cam.back[0],
                        cam.back[1], cam.back[2], cam.inv_sx, cam.inv_sy, 2.0 * std::atan(cam.inv_sy) * 57.29578,
                        cam.has_delta ? std::format("{:.4f} m", norm3(cam.delta)) : std::string("none")));
      }
    } else {
      ++w.camera_failed;
    }
  }
  if (!hit_copy_on()) return false;
  bool recorded = false;
#if defined(_WIN32)
  auto* l = static_cast<ID3D12GraphicsCommandList*>(list);
  if (host[kHitView] == nullptr) {
    ++w.no_hit;
  } else if (copy_hit(l, static_cast<ID3D12Resource*>(host[kHitView]))) {
    ++w.hit_copies;
    g_hit_state = std::format("kept, {}x{}", g_hit_size[0], g_hit_size[1]);
    g_hit_fresh = true;
    recorded = true;
  } else {
    g_hit_state = "not kept (see above)";
  }
  if (host[kRtNormalView] != nullptr &&
      copy_into(l, static_cast<ID3D12Resource*>(host[kRtNormalView]), &g_rt_normal, g_rt_normal_size,
                L"Neo RR RT normal and roughness", "RT normal+roughness", false, kRtNormalFormat)) {
    ++w.rt_normal_copies;
    g_rt_normal_state = std::format("kept, {}x{}", g_rt_normal_size[0], g_rt_normal_size[1]);
    g_rt_normal_fresh = true;
    recorded = true;
  }
#else
  if (host[kHitView] == nullptr) ++w.no_hit;
#endif
  return recorded;
}

bool dispatched(void* list, uint64_t hash, uint32_t count, const uintptr_t* title, void* const* host,
                const uint64_t* ranges) {
  if (hash == kGlassHash) return glass_dispatched(list, count, host);
  return resolve_dispatched(list, hash, count, title, host, ranges);
}

// Port step 3: the guides, decoded with larp-rr's unpack shader right before DLSS evaluates.
// The constants as the shader's cbuffer packs them: 40 dwords.
struct UnpackConstants {
  uint32_t width, height, flags;
  float react_max;  // the shader's ReactMax (Neo RR reactive mask, reactive_mode())
  float mv_scale[2], inv_mv_scale[2];
  float near_p, far_p, inv_sx, inv_sy;
  float right[3], pad1;
  float up[3], pad2;
  float back[3], pad3;
  float prev[4][4];
};
static_assert(sizeof(UnpackConstants) == 160);

// Neo RR: the reactive mask (DLSS.Input.Bias.Current.Color.Mask) made from the scene colour before and after
// glass, water and particles. LARP_NEO_RR_REACTIVE: clean (default: lone pixels dropped), raw (larp-rr's mask as
// it was), off (no mask; RR still gets the colour before and after transparency). LARP_NEO_RR_REACTIVE_MAX:
// its ceiling, 0..1 (default 1).
struct Reactive {
  int mode;  // 0 off, 1 raw, 2 clean
  float max;
};
[[maybe_unused]] Reactive parse_reactive(const char* mode, const char* ceiling) {
  Reactive r = {2, 1.0f};
  if (mode != nullptr) {
    const std::string m(mode);
    if (m == "off" || m == "0") r.mode = 0;
    else if (m == "raw" || m == "larp-rr") r.mode = 1;
  }
  if (ceiling != nullptr) {
    char* end = nullptr;
    const float v = std::strtof(ceiling, &end);
    if (end != ceiling && std::isfinite(v)) r.max = std::clamp(v, 0.0f, 1.0f);
  }
  return r;
}
const Reactive& reactive_mode() {
  static const Reactive r = parse_reactive(std::getenv("LARP_NEO_RR_REACTIVE"), std::getenv("LARP_NEO_RR_REACTIVE_MAX"));
  return r;
}

bool guides_on() {
  static const bool on = [] {
    const char* v = std::getenv("LARP_NEO_RR_GUIDES");
    return !(v != nullptr && (v[0] == '0' || std::string(v) == "off"));
  }();
  return on;
}

// The flags and constants of a decode, from what this frame has (pure: unit-tested).
// `frame`: the camera (null: none); `prev`: this frame's camera-relative to the previous frame's clip
// (null: none, then no specular motion vectors).
[[maybe_unused]] UnpackConstants unpack_constants(const layer::RrUpscale& u, bool hit, const rr_camera::Frame* frame,
                                                  const rr_camera::M4* prev, bool depth, bool scene, bool rt_normal) {
  UnpackConstants c = {};
  c.width = u.render[0];
  c.height = u.render[1];
  const bool inverted = u.depth_inverted != 0;
  const bool camera = frame != nullptr;
  const bool spec_mv = hit && camera && depth && prev != nullptr;
  c.flags = (hit ? 1u : 0u) | (spec_mv ? 2u : 0u) | (camera ? 4u : 0u) | (inverted ? 8u : 0u) | (depth ? 16u : 0u) |
            32u | 64u | (scene ? 128u : 0u) | (rt_normal ? 256u : 0u) |
            (reactive_mode().mode == 2 ? 512u : 0u);
  c.react_max = reactive_mode().mode == 0 ? 0.0f : reactive_mode().max;
  const auto scale = [](float s) { return std::isfinite(s) && s != 0.0f ? s : 1.0f; };
  c.mv_scale[0] = scale(u.vectors_scale[0]);
  c.mv_scale[1] = scale(u.vectors_scale[1]);
  c.inv_mv_scale[0] = 1.0f / c.mv_scale[0];
  c.inv_mv_scale[1] = 1.0f / c.mv_scale[1];
  // The dispatch has them swapped when its depth is inverted: the shader wants near < far.
  c.near_p = std::min(u.planes[0], u.planes[1]);
  c.far_p = std::max(u.planes[0], u.planes[1]);
  if (camera) {
    c.inv_sx = frame->inv_sx;
    c.inv_sy = frame->inv_sy;
    for (int i = 0; i < 3; ++i) {
      c.right[i] = frame->right[i];
      c.up[i] = frame->up[i];
      c.back[i] = frame->back[i];
    }
  }
  if (spec_mv) {
    const rr_camera::M4f m = rr_camera::single(*prev);
    for (int i = 0; i < 4; ++i)
      for (int j = 0; j < 4; ++j) c.prev[i][j] = m[i][j];
  }
  return c;
}

// The glass pass (Darner's glass.rs shader, adapted: our guides' encodings, our camera constants, our sky
// distance): after the decode, over specular albedo (u0), normal+roughness (u1) and hit distance (u2).
constexpr const char* kGlassHlsl = R"(
cbuffer Params : register(b0) {
    uint Width;
    uint Height;
    uint Flags;        // bit 0: camera, bit 1: depth inverted
    uint DistWidth;
    uint DistHeight;
    float InvSx;
    float InvSy;
    float _pad0;
    float3 CamRight;
    float _pad1;
    float3 CamUp;
    float _pad2;
    float3 CamBack;
    float _pad3;
};
Texture2D<uint2>  gLayer    : register(t0);
Texture2D<float>  gDepth    : register(t1);
Texture2D<float2> gDistance : register(t2);
RWTexture2D<float4> gSpecularAlbedo      : register(u0);
RWTexture2D<float4> gNormalRoughness     : register(u1);
RWTexture2D<float>  gSpecularHitDistance : register(u2);

float3 decode_glass_normal(uint p) {
    float2 e = float2((float)(p & 0xfffu), (float)((p >> 12) & 0xfffu)) / 2047.5f - 1.0f;
    float3 n = float3(e, 1.0f - abs(e.x) - abs(e.y));
    float t = saturate(-n.z);
    n.x -= n.x >= 0.0f ? t : -t;
    n.y -= n.y >= 0.0f ? t : -t;
    return normalize(n);
}

float3 EnvBRDFApprox2(float3 SpecularColor, float alpha, float NoV) {
    NoV = abs(NoV);
    float4 X = float4(1.0f, NoV, NoV * NoV, NoV * NoV * NoV);
    float4 Y = float4(1.0f, alpha, alpha * alpha, alpha * alpha * alpha);
    float2x2 M1 = float2x2(0.99044f, -1.28514f, 1.29678f, -0.755907f);
    float3x3 M2 = float3x3(1.f, 2.92338f, 59.4188f, 20.3225f, -27.0302f, 222.592f, 121.563f, 626.13f, 316.627f);
    float2x2 M3 = float2x2(0.0365463f, 3.32707f, 9.0632f, -9.04756f);
    float3x3 M4 = float3x3(1.f, 3.59685f, -1.36772f, 9.04401f, -16.3174f, 9.22949f, 5.56589f, 19.7886f, -20.2123f);
    float bias = dot(mul(M1, X.xy), Y.xy) * rcp(dot(mul(M2, X.xyw), Y.xyw));
    float scale = dot(mul(M3, X.xy), Y.xy) * rcp(dot(mul(M4, X.xzw), Y.xyw));
    bias *= saturate(SpecularColor.g * 50.0f);
    return mad(SpecularColor, max(0.0f, scale), max(0.0f, bias));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= Width || id.y >= Height) return;
    uint2 layer = gLayer[id.xy];
    uint p = layer.x & 0xffffffu;
    float glass_raw = asfloat(layer.y);
    float depth_raw = gDepth.Load(int3(id.xy, 0));
    // In "reversed" terms (1 near, 0 far) whatever the depth's direction.
    bool inverted = (Flags & 2u) != 0u;
    float glass_r = inverted ? glass_raw : 1.0f - glass_raw;
    float depth_r = inverted ? depth_raw : 1.0f - depth_raw;
    if (p == 0u || !(glass_raw > 0.0f) || glass_r < depth_r * 0.999f) return;
    float3 n = decode_glass_normal(p);
    float roughness = (float)((layer.x >> 24) & 31u) / 31.0f;
    float n_dot_v = 0.5f;
    if ((Flags & 1u) != 0u) {
        float ndc_x = ((float(id.x) + 0.5f) / float(Width)) * 2.0f - 1.0f;
        float ndc_y = 1.0f - ((float(id.y) + 0.5f) / float(Height)) * 2.0f;
        float3 ray = (ndc_x * InvSx) * CamRight + (ndc_y * InvSy) * CamUp - CamBack;
        n_dot_v = saturate(dot(n, -normalize(ray)));
    }
    int2 grid = int2(DistWidth, DistHeight);
    int2 center = min(int2(id.xy * uint2(DistWidth, DistHeight) / uint2(Width, Height)), grid - 1);
    float dist = gDistance.Load(int3(center, 0)).x;
    if (dist == 0.0f) {
        const int2 offsets[8] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1),
                                  int2(-1, -1), int2(1, -1), int2(-1, 1), int2(1, 1) };
        float best = 16.0f;
        [unroll]
        for (uint i = 0u; i < 8u; ++i) {
            int2 sp = center + offsets[i];
            if (any(sp < 0) || any(sp >= grid)) continue;
            float d = gDistance.Load(int3(sp, 0)).x;
            if (d == 0.0f || !isfinite(d)) continue;
            int2 lp = int2(id.xy) + offsets[i];
            if (any(lp < 0) || any(lp >= int2(Width, Height))) continue;
            uint2 nl = gLayer[lp];
            if ((nl.x & 0xffffffu) == 0u || !(asfloat(nl.y) > 0.0f)) continue;
            float3 nn = decode_glass_normal(nl.x & 0xffffffu);
            float sep = dot(float2(offsets[i]), float2(offsets[i]));
            if (sep < best && dot(n, nn) > 0.95f) {
                dist = d;
                best = sep;
            }
        }
    }
    // The ray left the scene: the decode's sky distance.
    float hit = dist > 0.0f ? dist : (dist == 0.0f ? 0.0f : 10000.0f);
    gSpecularAlbedo[id.xy] = float4(EnvBRDFApprox2(float3(0.04f, 0.04f, 0.04f), roughness * roughness, n_dot_v), 1.0f);
    gNormalRoughness[id.xy] = float4(n, roughness);
    gSpecularHitDistance[id.xy] = hit;
}
)";

struct GlassConstants {
  uint32_t width, height, flags, dist_width, dist_height;
  float inv_sx, inv_sy, pad0;
  float right[3], pad1;
  float up[3], pad2;
  float back[3], pad3;
};
static_assert(sizeof(GlassConstants) == 80);

#if defined(_WIN32)
rr_gpu::Pass g_glass;
rr_gpu::Pass g_unpack, g_tiles;
bool g_unpack_failed = false;
// The guides (render size, unordered access state, never released): diffuse, specular, normal+roughness,
// hit distance, specular motion vectors, reactive mask; and the debug view's tiles.
constexpr DXGI_FORMAT kGuideFormats[6] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT,
                                          DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16_FLOAT,
                                          DXGI_FORMAT_R16G16_FLOAT,       DXGI_FORMAT_R8_UNORM};
const wchar_t* const kGuideNames[6] = {L"Neo RR diffuse albedo", L"Neo RR specular albedo",
                                       L"Neo RR normal and roughness", L"Neo RR specular hit distance",
                                       L"Neo RR specular motion vectors", L"Neo RR reactive mask"};
ID3D12Resource* g_guides[6] = {};
bool g_guides_readable = false;  // in kReadState (after a decode, for NGX) rather than kRestState

// Records transitions of `textures` (non-null ones) from `before` to `after` on `list`.
void transition(ID3D12GraphicsCommandList* list, ID3D12Resource* const* textures, int count, uint32_t before,
                uint32_t after) {
  D3D12_RESOURCE_BARRIER barriers[8] = {};
  UINT n = 0;
  for (int i = 0; i < count && n < 8; ++i) {
    if (textures[i] == nullptr) continue;
    D3D12_RESOURCE_BARRIER& b = barriers[n++];
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = textures[i];
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = static_cast<D3D12_RESOURCE_STATES>(before);
    b.Transition.StateAfter = static_cast<D3D12_RESOURCE_STATES>(after);
  }
  if (n != 0) list->ResourceBarrier(n, barriers);
}
ID3D12Resource* g_tile_texture = nullptr;
uint32_t g_guides_size[2] = {};
#endif

// Under no lock, on the upscale dispatch's recording thread (patches/rust/rr/0315).
bool upscale_ready([[maybe_unused]] void* list, const layer::RrUpscale* u) {
  if (u == nullptr || !guides_on()) return false;
  std::lock_guard lock(g_mutex);
  [[maybe_unused]] const bool hit = g_hit_fresh, rt_normal = g_rt_normal_fresh, scene = g_scene_fresh,
                              camera = g_camera_fresh;
  g_hit_fresh = g_rt_normal_fresh = g_scene_fresh = g_camera_fresh = false;
  if (!g_have || g_last.size[0] != u->render[0] || g_last.size[1] != u->render[1]) {
    g_unpack_state = g_have ? std::format("G-buffer {}x{} is not the render size {}x{}", g_last.size[0],
                                          g_last.size[1], u->render[0], u->render[1])
                            : "no G-buffer yet";
    return false;
  }
#if defined(_WIN32)
  if (g_unpack_failed) return false;
  auto* l = static_cast<ID3D12GraphicsCommandList*>(list);
  ID3D12Device* device = nullptr;
  if (FAILED(l->GetDevice(IID_PPV_ARGS(&device)))) return false;
  device->Release();
  std::string why;
  if (!g_unpack.made() && !g_unpack.make(device, kUnpackHlsl, 6, 9, 40, &why)) {
    g_unpack_failed = true;
    say("rr-guides      the decode pass could not be made, no guides: " + why);
    return false;
  }
  if (!g_tiles.made() && !g_tiles.make(device, kTilesHlsl, 0, 6, 0, &why)) {
    g_unpack_failed = true;
    say("rr-guides      the tiles pass could not be made, no guides: " + why);
    return false;
  }
  const uint32_t w = u->render[0], h = u->render[1];
  // The camera (port step 4): the CPU camera's frame, synced with the GPU camera where the reflections'
  // shaders gave one this frame, its origin tracked by the GPU's per-frame move (larp-rr's unpack).
  const bool reset = u->reset != 0;
  if (reset) g_origin_set = false;
  rr_camera::Frame frame;
  layer::Camera cpu{};
  const bool have_frame = dlss_cpp::read_camera(&cpu) &&
                          rr_camera::from_cpu(cpu.matrix, cpu.near_plane, cpu.far_plane, cpu.fov_degrees, u->planes,
                                              u->fov, u->depth_inverted != 0, w, h, &frame);
  if (have_frame) {
    ++g_cpu_frames;
    if (camera && g_have_camera) {
      double origin[3];
      rr_camera::next_origin(g_origin_set ? g_origin : nullptr, g_camera.has_delta ? g_camera.delta : nullptr,
                             frame.pos, origin);
      const double off = std::sqrt((origin[0] - frame.pos[0]) * (origin[0] - frame.pos[0]) +
                                   (origin[1] - frame.pos[1]) * (origin[1] - frame.pos[1]) +
                                   (origin[2] - frame.pos[2]) * (origin[2] - frame.pos[2]));
      double align = 1.0;
      frame = rr_camera::with_gpu(frame, g_camera.right, g_camera.up, g_camera.back, g_camera.inv_sx,
                                  g_camera.inv_sy, origin, &align);
      for (int i = 0; i < 3; ++i) g_origin[i] = origin[i];
      g_origin_set = true;
      ++g_gpu_frames;
      g_align_min = std::min(g_align_min, align);
      g_origin_off_max = std::max(g_origin_off_max, off);
    }
  }
  rr_camera::M4 prev_clip{};
  const bool have_prev = have_frame && g_prev_set && !reset;
  if (have_prev) prev_clip = rr_camera::rel_to_prev_clip(frame, g_prev);
  g_prev = frame;
  g_prev_set = have_frame;
  g_frame = frame;
  g_frame_set = have_frame;
  if (g_guides[0] == nullptr || g_guides_size[0] != w || g_guides_size[1] != h) {
    for (int i = 0; i < 6; ++i) {
      g_guides[i] = rr_gpu::make_texture(device, w, h, kGuideFormats[i], kGuideNames[i], &why);
      if (g_guides[i] == nullptr) {
        g_unpack_failed = true;
        say("rr-guides      a guide's texture could not be made, no guides: " + why);
        return false;
      }
    }
    g_tile_texture = rr_gpu::make_texture(device, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, L"Neo RR guides tiles", &why);
    if (g_tile_texture == nullptr) {
      g_unpack_failed = true;
      say("rr-guides      the tiles' texture could not be made, no guides: " + why);
      return false;
    }
    g_guides_size[0] = w;
    g_guides_size[1] = h;
    g_guides_readable = false;
    layer::rr_set_guides_view(g_tile_texture);
  }
  // The G-buffer's first three targets, made readable on this list as DLSS's inputs are.
  ID3D12Resource* rt[3];
  for (int i = 0; i < 3; ++i) {
    rt[i] = static_cast<ID3D12Resource*>(layer::rr_readable(g_last.title[i]));
    if (rt[i] == nullptr) {
      g_unpack_state = std::format("G-buffer target {} not readable", i);
      return false;
    }
  }
  const bool depth = u->depth != nullptr &&
                     rr_gpu::typed(static_cast<ID3D12Resource*>(u->depth)->GetDesc().Format) != DXGI_FORMAT_UNKNOWN;
  const bool scene_ok = scene && g_scene != nullptr && u->colour != nullptr &&
                        static_cast<ID3D12Resource*>(u->colour)->GetDesc().Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
  const bool rt_normal_ok = rt_normal && g_rt_normal != nullptr && g_rt_normal_size[0] == w && g_rt_normal_size[1] == h;
  const bool hit_ok = hit && g_hit != nullptr;
  const UnpackConstants c = unpack_constants(*u, hit_ok, have_frame ? &frame : nullptr, have_prev ? &prev_clip : nullptr,
                                             depth, scene_ok, rt_normal_ok);
  g_spec_mv_frames += (c.flags & 2u) != 0;
  const rr_gpu::View srvs[6] = {{rt[0], DXGI_FORMAT_R8G8B8A8_UNORM},
                                {rt[1], DXGI_FORMAT_R8G8B8A8_UNORM},
                                {rt[2], DXGI_FORMAT_R8G8B8A8_UNORM},
                                {depth ? static_cast<ID3D12Resource*>(u->depth) : nullptr, DXGI_FORMAT_UNKNOWN},
                                {static_cast<ID3D12Resource*>(u->vectors), DXGI_FORMAT_UNKNOWN},
                                {static_cast<ID3D12Resource*>(u->colour), DXGI_FORMAT_UNKNOWN}};
  const rr_gpu::View uavs[9] = {{hit_ok ? g_hit : nullptr, kHitFormat},
                                {scene_ok ? g_scene : nullptr, DXGI_FORMAT_R16G16B16A16_FLOAT},
                                {rt_normal_ok ? g_rt_normal : nullptr, kRtNormalFormat},
                                {g_guides[0], kGuideFormats[0]},
                                {g_guides[1], kGuideFormats[1]},
                                {g_guides[2], kGuideFormats[2]},
                                {g_guides[3], kGuideFormats[3]},
                                {g_guides[4], kGuideFormats[4]},
                                {g_guides[5], kGuideFormats[5]}};
  // Ours back to the unordered access state for the decode (NGX read them in kReadState last frame).
  if (g_guides_readable) {
    transition(l, g_guides, 6, kReadState, kRestState);
    g_guides_readable = false;
  }
  if (g_scene != nullptr && g_scene_state != kRestState) {
    transition(l, &g_scene, 1, g_scene_state, kRestState);
    g_scene_state = kRestState;
  }
  g_unpack.record(l, srvs, uavs, &c, (w + 7) / 8, (h + 7) / 8);
  // Glass guides over the decode's, where the pane is in front (Darner's glass pass).
  const bool glass = g_glass_fresh;
  g_glass_fresh = false;
  if (glass && glass_on() && depth && !g_glass_failed && g_glass_layer != nullptr && g_glass_distance != nullptr &&
      g_glass_layer_size[0] == w && g_glass_layer_size[1] == h) {
    if (!g_glass.made() && !g_glass.make(device, kGlassHlsl, 3, 3, 20, &why)) {
      g_glass_failed = true;
      say("rr-glass       the glass pass could not be made, no glass guides: " + why);
    } else {
      // The decode wrote the three guides: its writes before the glass pass's.
      D3D12_RESOURCE_BARRIER uav[3] = {};
      for (int i = 0; i < 3; ++i) {
        uav[i].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav[i].UAV.pResource = g_guides[1 + i];
      }
      l->ResourceBarrier(3, uav);
      GlassConstants gc = {};
      gc.width = w;
      gc.height = h;
      gc.flags = ((c.flags & 4u) != 0 ? 1u : 0u) | (u->depth_inverted != 0 ? 2u : 0u);
      gc.dist_width = g_glass_distance_size[0];
      gc.dist_height = g_glass_distance_size[1];
      gc.inv_sx = c.inv_sx;
      gc.inv_sy = c.inv_sy;
      for (int i = 0; i < 3; ++i) {
        gc.right[i] = c.right[i];
        gc.up[i] = c.up[i];
        gc.back[i] = c.back[i];
      }
      const rr_gpu::View gsrv[3] = {{g_glass_layer, DXGI_FORMAT_R32G32_UINT},
                                    {static_cast<ID3D12Resource*>(u->depth), DXGI_FORMAT_UNKNOWN},
                                    {g_glass_distance, DXGI_FORMAT_R16G16_FLOAT}};
      const rr_gpu::View guav[3] = {{g_guides[1], kGuideFormats[1]},
                                    {g_guides[2], kGuideFormats[2]},
                                    {g_guides[3], kGuideFormats[3]}};
      g_glass.record(l, gsrv, guav, &gc, (w + 7) / 8, (h + 7) / 8);
      ++g_window.glass_applied;
      l->ResourceBarrier(3, uav);
    }
  }
  const rr_gpu::View tiles[6] = {{g_guides[0], kGuideFormats[0]}, {g_guides[1], kGuideFormats[1]},
                                 {g_guides[2], kGuideFormats[2]}, {g_guides[3], kGuideFormats[3]},
                                 {g_guides[5], kGuideFormats[5]}, {g_tile_texture, DXGI_FORMAT_R16G16B16A16_FLOAT}};
  // The tiles are only seen in the F11 view "Ray Reconstruction guides": recorded only while it is shown
  // (patches/rust/rr/0342; performance work 2026-12-12, a full-size pass every frame before).
  if (layer::rr_guides_shown()) g_tiles.record(l, {}, tiles, nullptr, (w + 7) / 8, (h + 7) / 8);
  ++g_unpacks;
  // Port step 5: the guides for Ray Reconstruction (patches/rust/rr/0316), which reads them in kReadState; the
  // Rust layer evaluates it only where LARP_NEO_RR_ON=1 and NGX has it, else Super Resolution.
  transition(l, g_guides, 6, kRestState, kReadState);
  g_guides_readable = true;
  if (scene_ok) {
    transition(l, &g_scene, 1, kRestState, kReadState);
    g_scene_state = kReadState;
  }
  if (have_frame) {
    layer::RrGuides guides = {};
    guides.diffuse = g_guides[0];
    guides.specular = g_guides[1];
    guides.normal_roughness = g_guides[2];
    guides.hit_distance = g_guides[3];
    guides.specular_vectors = g_guides[4];
    guides.reactive = reactive_mode().mode == 0 ? nullptr : g_guides[5];
    // LARP_NEO_RR_TRANSPARENCY=off: RR is not told the colour before and after glass/water/particles (a test
    // switch: the reactive mask is still made from it).
    static const bool give_trans = [] {
      const char* v = std::getenv("LARP_NEO_RR_TRANSPARENCY");
      return !(v != nullptr && (v[0] == '0' || std::string(v) == "off"));
    }();
    guides.before_transparency = scene_ok && give_trans ? g_scene : nullptr;
    const rr_camera::M4f w2v = rr_camera::single(frame.from_world), v2c = rr_camera::single(frame.to_clip);
    for (int i = 0; i < 4; ++i)
      for (int j = 0; j < 4; ++j) {
        guides.world_to_view[i][j] = w2v[i][j];
        guides.view_to_clip[i][j] = v2c[i][j];
      }
    layer::rr_give_guides(&guides);
    ++g_given;
  }
  g_unpack_state = std::format("{}x{}, inputs: hit distance {}, camera {}, depth {}, scene before transparency {}, "
                               "RT normal+roughness {}, specular motion vectors {}",
                               w, h, hit_ok ? "yes" : "no", (c.flags & 4u) != 0 ? "yes" : "no", depth ? "yes" : "no",
                               scene_ok ? "yes" : "no", rt_normal_ok ? "yes" : "no",
                               (c.flags & 2u) != 0 ? "yes" : "no");
  if (!g_said_unpack) {
    g_said_unpack = true;
    say("rr-guides      first decode: " + g_unpack_state + std::format(" (flags {:#x})", c.flags));
    say(std::format("rr-react       reactive mask {} (LARP_NEO_RR_REACTIVE: clean, raw, off), ceiling {}",
                    reactive_mode().mode == 0 ? "off" : reactive_mode().mode == 1 ? "raw (larp-rr's)" : "clean (lone pixels dropped)",
                    reactive_mode().max));
  }
  return true;
#else
  return false;
#endif
}

void report(double seconds) {
  const Window& w = g_window;
  const auto share = [&](uint64_t n) { return std::format("{}/{}", n, w.dispatches); };
  std::string other = "none";
  if (w.other_binds != 0) {
    other = std::format("{} (first {})", w.other_binds, formats_text(w.other_formats.data(), w.other_count));
  }
  say(std::format(
      "rr-inputs      {:.1f} s: G-buffer binds {} ({} new sets), {}x{} for render {}x{}; dispatches {}: with no "
      "G-buffer since the last {}, its motion target = the dispatch's vectors {}, its depth = the dispatch's depth "
      "{}; other six-target sets {}; later sets passed over (fit the dispatch less) {}",
      seconds, w.gbuffer_binds, w.gbuffer_sets, g_last.size[0], g_last.size[1], w.render[0], w.render[1],
      w.dispatches, share(w.no_gbuffer), share(w.same_vectors), share(w.same_depth), other, w.gbuffer_passed));
  say(std::format(
      "rr-hit         {:.1f} s: reflections' temporal resolve {} times (its table's motion vectors = the dispatch's {}, "
      "its depth = the dispatch's {}), no hit-distance view {}, copies {}; hit distance {}",
      seconds, w.resolves, w.resolve_vectors, w.resolve_depth, w.no_hit, w.hit_copies, g_hit_state));
  say(std::format("rr-cam         {:.1f} s: GPU cameras decoded {}, not a camera {}, with the per-frame move {} (largest "
                  "{:.3f} m); RT normal+roughness copies {}, {}",
                  seconds, w.cameras, w.camera_failed, w.camera_moves, w.move_max, w.rt_normal_copies,
                  g_rt_normal_state));
  say(std::format("rr-trans       {:.1f} s: scene-colour binds {} (one RGBA16F target + the G-buffer's depth), copies "
                  "before transparency {}, failed {}; {}",
                  seconds, w.scene_binds, w.trans_copies, w.trans_failed, g_trans_state));
  if (glass_on())
    say(std::format("rr-glass       {:.1f} s: alpha resolves {}, glass layer copies {}, glass passes {}; {}", seconds,
                    w.glass_resolves, w.glass_copies, w.glass_applied, g_glass_state));
  say(std::format("rr-guides      {:.1f} s: decodes {} of {} dispatches, given for Ray Reconstruction {}; last: {}",
                  seconds, g_unpacks, w.dispatches, g_given, g_unpack_state));
  g_given = 0;
  say(std::format("rr-camera      {:.1f} s: CPU camera = the dispatch's {}, synced with the GPU camera {} (axes agree to "
                  "{:.5f} at worst, GPU origin at most {:.3f} m from the CPU camera), specular motion vectors {}",
                  seconds, g_cpu_frames, g_gpu_frames, g_align_min, g_origin_off_max, g_spec_mv_frames));
  g_unpacks = g_cpu_frames = g_gpu_frames = g_spec_mv_frames = 0;
  g_align_min = 1.0;
  g_origin_off_max = 0.0;
}

}  // namespace

bool enabled() {
  static const bool on = [] {
    const char* v = std::getenv("LARP_NEO_RR");
    return !(v != nullptr && (v[0] == '0' || std::string(v) == "off"));
  }();
  return on;
}

void start() {
  static bool started = false;
  if (started || !enabled()) return;
  started = true;
  layer::rr_set_targets_hook(&targets_set);
  layer::RrWatch watch[2];
  watch[0].hash = kResolveHash;
  watch[0].count = kResolveViews;
  const uint32_t views[kResolveViews][2] = {{1, 16}, {0, 528}, {0, 448}, {1, 88}, {1, 8}, {1, 152}};
  for (uint32_t i = 0; i < kResolveViews; ++i) {
    watch[0].views[i][0] = views[i][0];
    watch[0].views[i][1] = views[i][1];
  }
  // The alpha resolve: glass layer (table 0, 936), glass ray distance (table 1, 16).
  watch[1].hash = kGlassHash;
  watch[1].count = kGlassViews;
  watch[1].views[kGlassLayerView][0] = 0;
  watch[1].views[kGlassLayerView][1] = 936;
  watch[1].views[kGlassDistanceView][0] = 1;
  watch[1].views[kGlassDistanceView][1] = 16;
  layer::rr_set_dispatch_hook(&dispatched, watch, glass_on() ? 2 : 1);
  layer::rr_set_upscale_hook(&upscale_ready);
  say("rr-inputs      on: the C++ Ray Reconstruction module watches the G-buffer pass and the reflections' temporal "
      "resolve (steps A, B and port step 2: nothing on screen changes; LARP_NEO_RR=0 off, LARP_NEO_RR_HIT=0 no "
      "copies at the resolve)");
}

void dispatch_seen(uintptr_t /*colour*/, uintptr_t depth, uintptr_t vectors, uint32_t render_width,
                   uint32_t render_height) {
  if (!enabled()) return;
  std::lock_guard lock(g_mutex);
  Window& w = g_window;
  ++w.dispatches;
  g_dispatch_depth = depth;
  g_dispatch_vectors = vectors;
  w.render[0] = render_width;
  w.render[1] = render_height;
  g_render[0] = render_width;
  g_render[1] = render_height;
  if (g_binds_since_dispatch == 0) ++w.no_gbuffer;
  g_binds_since_dispatch = 0;
  g_trans_this_frame = false;
  if (g_have) {
    w.same_vectors += g_last.title[kMotionSlot] == vectors;
    w.same_depth += g_last.depth_title == depth;
  }
  const auto now = std::chrono::steady_clock::now();
  const double seconds = std::chrono::duration<double>(now - g_since).count();
  if (seconds >= 5.0) {
    report(seconds);
    g_window = Window{};
    g_since = now;
  }
}

}  // namespace larp::app::rr_cpp

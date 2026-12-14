// The Neo RR project's C++ Ray Reconstruction bridge (port of crates/larp-gpu/src/rrbridge.rs
// and rrview.rs, patches/rust/rr/0311..0320, 0342, 0348, 0352): hooks apps/larp/rr_cpp.cpp sets
// into the GPU layer, Ray Reconstruction guide carry/fallback state, F10 switch & preset, and
// F11 debug views of DLSS inputs/guides.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "larp/core/base.h"

namespace larp::gpu::list {
struct HostList;
struct RecordState;
}  // namespace larp::gpu::list

namespace larp::gpu::rr_bridge {

using TargetsHook = void (*)(void* list, u32 count, const usize* title, void* const* host,
                             const u32* formats, usize depth_title, void* depth_host);

struct Watch {
  u64 hash = 0;
  u32 count = 0;
  u32 views[8][2] = {};
};

using DispatchHook = bool (*)(void* list, u64 hash, u32 count, const usize* title,
                              void* const* host, const u64* ranges);

struct Upscale {
  void* colour = nullptr;
  void* depth = nullptr;
  void* vectors = nullptr;
  void* output = nullptr;
  usize title_colour = 0;
  usize title_depth = 0;
  usize title_vectors = 0;
  u32 render[2] = {};
  f32 vectors_scale[2] = {};
  f32 planes[2] = {};
  f32 fov = 0.0f;
  u32 depth_inverted = 0;
  u32 reset = 0;
};

using UpscaleHook = bool (*)(void* list, const Upscale* upscale);

struct Guides {
  void* diffuse = nullptr;
  void* specular = nullptr;
  void* normal_roughness = nullptr;
  void* hit_distance = nullptr;
  void* specular_vectors = nullptr;
  void* reactive = nullptr;
  void* before_transparency = nullptr;
  f32 world_to_view[4][4] = {};
  f32 view_to_clip[4][4] = {};
};

// Snapshot of the last DLSS evaluation for the performance overlay badge.
struct EvalStatus {
  bool active = false;
  bool rr = false;
  u32 preset = 0;
  i32 quality = 0;
  std::array<u32, 2> render{};
  std::array<u32, 2> output{};
};

// ---- Hooks set by apps/larp/rr_cpp.cpp ----
void set_targets_hook(TargetsHook hook);
[[nodiscard]] TargetsHook targets_hook() noexcept;

void set_dispatch_hook(DispatchHook hook, std::span<const Watch> watches);
[[nodiscard]] std::optional<std::pair<DispatchHook, const Watch*>> watched(std::string_view hash_hex) noexcept;

void set_hit_view(void* texture) noexcept;
[[nodiscard]] void* hit_view() noexcept;

void set_guides_view(void* texture) noexcept;
[[nodiscard]] void* guides_view() noexcept;

void set_upscale_hook(UpscaleHook hook);
[[nodiscard]] UpscaleHook upscale_hook() noexcept;

// ---- Invoked by draw_set, draw_dispatch, dlss_ngx inside a HostList recording ----
void call_targets_hook(const list::HostList* list, TargetsHook hook, u32 count, const usize* title,
                       void* const* host, const u32* formats, usize depth_title, void* depth_host);
[[nodiscard]] bool call_dispatch_hook(const list::HostList* list, DispatchHook hook, u64 hash, u32 count,
                                      const usize* title, void* const* host, const u64* ranges);
[[nodiscard]] bool call_upscale_hook(const list::HostList* list, UpscaleHook hook, const Upscale* upscale);

// ---- Services called by rr_cpp.cpp inside a hook ----
[[nodiscard]] bool copy_title(usize title, void* dst, u32 dst_state);
[[nodiscard]] bool read_title(u64 at, u8* out, usize len);
[[nodiscard]] void* readable(usize title);
void give_guides(const Guides* guides) noexcept;
[[nodiscard]] std::optional<Guides> take_guides() noexcept;
[[nodiscard]] std::optional<Guides> guides_for_evaluation(bool rr);
[[nodiscard]] bool guides_shown() noexcept;

// ---- F10 menu switch & preset ----
void ask_ray_reconstruction(bool has, bool on);
[[nodiscard]] bool ray_reconstruction_asked() noexcept;
[[nodiscard]] u32 ray_reconstruction_preset() noexcept;

// Hook so the shader translator's neo_rr flag learns the first F10 answer (rr/0352).
void set_shader_rr_hook(void (*hook)(bool on)) noexcept;

// ---- Evaluation state for the overlay ----
void note_evaluated(bool rr, u32 preset, i32 quality, std::array<u32, 2> render, std::array<u32, 2> output) noexcept;
[[nodiscard]] EvalStatus eval_status() noexcept;

}  // namespace larp::gpu::rr_bridge

namespace larp::gpu::rr_view {

struct Inputs {
  void* colour = nullptr;
  void* depth = nullptr;
  void* vectors = nullptr;
  void* output = nullptr;
  std::array<u32, 2> render{};
  std::array<f32, 2> vectors_scale{};
  std::array<f32, 2> planes{};
  bool depth_inverted = false;
};

[[nodiscard]] bool guides_shown() noexcept;
void record(const list::HostList* list, list::RecordState* state, const Inputs& inputs);

}  // namespace larp::gpu::rr_view

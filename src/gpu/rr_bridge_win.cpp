// Pure C++ port of crates/larp-gpu/src/rrbridge.rs (Neo RR project).
#include "larp/gpu/rr_bridge.h"

#include <windows.h>
#include <d3d12.h>

#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <mutex>
#include <string>
#include <vector>

#include "larp/core/log.h"
#include "larp/gpu/barriers.h"
#include "larp/gpu/dlss_ngx.h"
#include "larp/gpu/host_list.h"
#include "larp/gpu/host_memory.h"
#include "larp/gpu/layouts.h"
#include "larp/gpu/resource.h"
#include "larp/gpu/texture.h"
#include "larp/shader/emit/by_hash.h"

namespace larp::gpu::rr_bridge {

namespace {

constexpr std::string_view kModule = "larp_gpu::rrbridge";

std::atomic<TargetsHook> g_targets{nullptr};

std::mutex g_dispatches_mu;
std::atomic<bool> g_dispatches_set{false};
DispatchHook g_dispatch_hook = nullptr;
std::vector<Watch> g_watches;

std::atomic<void*> g_hit_view{nullptr};
std::atomic<void*> g_guides_view{nullptr};
std::atomic<UpscaleHook> g_upscale{nullptr};

thread_local const list::HostList* t_current_list = nullptr;
thread_local std::optional<Guides> t_guides;

struct ListGuard {
  const list::HostList* prev;
  explicit ListGuard(const list::HostList* list) noexcept : prev(t_current_list) { t_current_list = list; }
  ~ListGuard() { t_current_list = prev; }
  ListGuard(const ListGuard&) = delete;
  ListGuard& operator=(const ListGuard&) = delete;
};

// Guides carry/fallback state across evaluations (rr/0317, rr/0320).
constexpr u32 kKeepGuidesFor = 8;
constexpr u32 kResumeAfter = 60;

struct HoldState {
  std::optional<Guides> last;
  u32 missed = 0;
  bool fallen = false;
  u32 streak = 0;
  u32 falls = 0;
};

std::mutex g_hold_mu;
HoldState g_hold;

// 0 none yet, 1 off, 2 on, 3 default (on).
std::atomic<u8> g_asked{0};
std::atomic<void (*)(bool)> g_shader_rr_hook{nullptr};

std::mutex g_eval_mu;
EvalStatus g_eval;

std::string trim_ascii(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
    s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
    s.remove_suffix(1);
  return std::string(s);
}

}  // namespace

void set_targets_hook(TargetsHook hook) {
  TargetsHook expected = nullptr;
  if (hook != nullptr && g_targets.compare_exchange_strong(expected, hook, std::memory_order_acq_rel)) {
    log_text(Level::Info, kModule,
             "Neo RR: the C++ module watches draws with six or one colour targets and depth");
  }
}

TargetsHook targets_hook() noexcept { return g_targets.load(std::memory_order_acquire); }

void set_dispatch_hook(DispatchHook hook, std::span<const Watch> watches) {
  if (hook == nullptr) return;
  std::lock_guard lock(g_dispatches_mu);
  if (g_dispatches_set.load(std::memory_order_relaxed)) return;
  g_dispatch_hook = hook;
  g_watches.assign(watches.begin(), watches.end());
  g_dispatches_set.store(true, std::memory_order_release);
  std::string hashes;
  for (usize i = 0; i < g_watches.size(); ++i) {
    if (i > 0) hashes += ", ";
    hashes += std::format("{:016x}", g_watches[i].hash);
  }
  log_text(Level::Info, kModule,
           std::format("Neo RR: the C++ module watches these compute programs programs=[{}]", hashes));
}

std::optional<std::pair<DispatchHook, const Watch*>> watched(std::string_view hash_hex) noexcept {
  if (!g_dispatches_set.load(std::memory_order_acquire)) return std::nullopt;
  u64 hash = 0;
  const auto res = std::from_chars(hash_hex.data(), hash_hex.data() + hash_hex.size(), hash, 16);
  if (res.ec != std::errc{} || res.ptr != hash_hex.data() + hash_hex.size()) return std::nullopt;
  for (const Watch& w : g_watches) {
    if (w.hash == hash) return std::pair<DispatchHook, const Watch*>{g_dispatch_hook, &w};
  }
  return std::nullopt;
}

void set_hit_view(void* texture) noexcept { g_hit_view.store(texture, std::memory_order_relaxed); }
void* hit_view() noexcept { return g_hit_view.load(std::memory_order_relaxed); }

void set_guides_view(void* texture) noexcept { g_guides_view.store(texture, std::memory_order_relaxed); }
void* guides_view() noexcept { return g_guides_view.load(std::memory_order_relaxed); }

void set_upscale_hook(UpscaleHook hook) {
  UpscaleHook expected = nullptr;
  if (hook != nullptr && g_upscale.compare_exchange_strong(expected, hook, std::memory_order_acq_rel)) {
    log_text(Level::Info, kModule, "Neo RR: the C++ module records its passes before each DLSS evaluation");
  }
}

UpscaleHook upscale_hook() noexcept { return g_upscale.load(std::memory_order_acquire); }

void call_targets_hook(const list::HostList* list, TargetsHook hook, u32 count, const usize* title,
                       void* const* host, const u32* formats, usize depth_title, void* depth_host) {
  if (list == nullptr || list->list == nullptr || hook == nullptr) return;
  ListGuard guard(list);
  hook(static_cast<void*>(list->list), count, title, host, formats, depth_title, depth_host);
}

bool call_dispatch_hook(const list::HostList* list, DispatchHook hook, u64 hash, u32 count, const usize* title,
                        void* const* host, const u64* ranges) {
  if (list == nullptr || list->list == nullptr || hook == nullptr) return false;
  ListGuard guard(list);
  return hook(static_cast<void*>(list->list), hash, count, title, host, ranges);
}

bool call_upscale_hook(const list::HostList* list, UpscaleHook hook, const Upscale* upscale) {
  if (list == nullptr || list->list == nullptr || hook == nullptr || upscale == nullptr) return false;
  ListGuard guard(list);
  return hook(static_cast<void*>(list->list), upscale);
}

bool copy_title(usize title, void* dst, u32 dst_state) {
  const list::HostList* list = t_current_list;
  if (list == nullptr || list->list == nullptr || title == 0 || dst == nullptr) return false;
  const auto this_res = reinterpret_cast<object::This>(title);
  ID3D12Resource* const texture = resource::host_resource(this_res);
  std::shared_ptr<resource::HostTexture> copy = resource::host_copy(this_res);
  if (texture == nullptr || !copy) return false;
  const std::optional<u32> layout = list->layout_now(*copy);
  if (!layout) return false;
  auto* const dst_res = static_cast<ID3D12Resource*>(dst);
  const D3D12_RESOURCE_DESC a = texture->GetDesc();
  const D3D12_RESOURCE_DESC b = dst_res->GetDesc();
  if (a.Width != b.Width || a.Height != b.Height || a.Format != b.Format ||
      a.DepthOrArraySize != 1 || a.MipLevels != 1 || a.SampleDesc.Count != 1) {
    return false;
  }
  constexpr std::array<u32, 6> kWhole = {0xFFFF'FFFFu, 0, 0, 0, 0, 0};
  const std::array<barriers::Texture, 2> br =
      barriers::around(texture, kWhole, *layout, barriers::kAccessCopySource);
  const D3D12_RESOURCE_BARRIER dst_to =
      host::transition(host::Transition{dst_res, dst_state, static_cast<u32>(D3D12_RESOURCE_STATE_COPY_DEST)});
  const D3D12_RESOURCE_BARRIER dst_back =
      host::transition(host::Transition{dst_res, static_cast<u32>(D3D12_RESOURCE_STATE_COPY_DEST), dst_state});
  list->list->ResourceBarrier(1, &dst_to);
  barriers::record_textures(list->list, std::span<const barriers::Texture>(&br[0], 1));
  list->list->CopyResource(dst_res, texture);
  barriers::record_textures(list->list, std::span<const barriers::Texture>(&br[1], 1));
  list->list->ResourceBarrier(1, &dst_back);
  list->hold(std::move(copy));
  return true;
}

bool read_title(u64 at, u8* out, usize len) {
  if (out == nullptr || len == 0) return false;
  const auto* src = reinterpret_cast<const u8*>(static_cast<usize>(at));
  if (!texture::committed(src, len)) return false;
  return host::read_into(src, std::span<u8>(out, len));
}

void* readable(usize title) {
  const list::HostList* list = t_current_list;
  if (list == nullptr || title == 0) return nullptr;
  return static_cast<void*>(dlss::input_resource(list, reinterpret_cast<object::This>(title)));
}

void give_guides(const Guides* guides) noexcept {
  if (guides != nullptr) {
    t_guides = *guides;
  } else {
    t_guides.reset();
  }
}

std::optional<Guides> take_guides() noexcept {
  std::optional<Guides> out = t_guides;
  t_guides.reset();
  return out;
}

std::optional<Guides> guides_for_evaluation(bool rr) {
  const std::optional<Guides> fresh = take_guides();
  if (!rr) return std::nullopt;
  std::lock_guard lock(g_hold_mu);
  if (fresh) {
    g_hold.last = *fresh;
    g_hold.missed = 0;
    if (!g_hold.fallen) return *fresh;
    g_hold.streak += 1;
    if (g_hold.streak < kResumeAfter) return std::nullopt;
    g_hold.fallen = false;
    g_hold.streak = 0;
    log_text(Level::Info, kModule,
             std::format("Neo RR: Ray Reconstruction back after {} evaluations in a row with guides", kResumeAfter));
    std::printf("rr-hold        Ray Reconstruction back: guides for %u frames in a row\n", kResumeAfter);
    return *fresh;
  }
  g_hold.streak = 0;
  if (g_hold.fallen) return std::nullopt;
  if (g_hold.last && g_hold.missed < kKeepGuidesFor) {
    g_hold.missed += 1;
    return *g_hold.last;
  }
  if (g_hold.last) {
    g_hold.fallen = true;
    g_hold.falls += 1;
    const u32 falls = g_hold.falls;
    log_text(Level::Info, kModule,
             std::format("Neo RR: no guides for more than {} evaluations: Super Resolution until {} in a row have them "
                         "(fall {})",
                         kKeepGuidesFor, kResumeAfter, falls));
    std::printf("rr-hold        no guides for %u+ frames: Super Resolution until %u frames in a row have them (fall %u "
                "of the run)\n",
                kKeepGuidesFor, kResumeAfter, falls);
  }
  return std::nullopt;
}

bool guides_shown() noexcept { return rr_view::guides_shown(); }

void set_shader_rr_hook(void (*hook)(bool on)) noexcept {
  g_shader_rr_hook.store(hook, std::memory_order_release);
  const u8 cur = g_asked.load(std::memory_order_relaxed);
  if (hook != nullptr && cur != 0) hook(cur != 1);
}

void ask_ray_reconstruction(bool has, bool on) {
  const u8 v = !has ? 3 : (on ? 2 : 1);
  // rr/0352: the translator keeps the first answer (reflections' history cap follows it).
  shader::emit::by_hash::set_neo_rr(v != 1);
  if (const auto hook = g_shader_rr_hook.load(std::memory_order_acquire)) hook(v != 1);
  const u8 was = g_asked.exchange(v, std::memory_order_relaxed);
  if (was != v) {
    const bool now = v != 1;
    const char* why = has ? "asked" : "the default";
    log_text(Level::Info, kModule,
             std::format("Neo RR: Ray Reconstruction {} ({}; the F10 menu's DLSS Ray Reconstruction)",
                         now ? "on" : "off", why));
    std::printf("rr-switch      Ray Reconstruction %s (%s, F10 menu)\n", now ? "on" : "off", why);
  }
}

bool ray_reconstruction_asked() noexcept {
  const u8 v = g_asked.load(std::memory_order_relaxed);
  if (v == 1) return false;
  if (v == 2 || v == 3) return true;
  static const bool initial = [] {
    const char* raw = std::getenv("LARP_NEO_RR_ON");
    bool on = true;
    if (raw != nullptr) {
      const std::string t = trim_ascii(raw);
      if (t == "0" || t == "off" || t == "false" || t == "OFF" || t == "FALSE") on = false;
    }
    log_text(Level::Info, kModule,
             std::format("Neo RR: Ray Reconstruction {} before the settings' answer (LARP_NEO_RR_ON)",
                         on ? "on" : "off"));
    return on;
  }();
  return initial;
}

u32 ray_reconstruction_preset() noexcept {
  static const u32 preset = []() -> u32 {
    const char* raw = std::getenv("LARP_NEO_RR_PRESET");
    if (raw == nullptr) return 6;  // F
    const std::string t = trim_ascii(raw);
    if (t.size() == 1) {
      const char c = t[0];
      if (c >= 'A' && c <= 'O') return static_cast<u32>(c - 'A' + 1);
      if (c >= 'a' && c <= 'o') return static_cast<u32>(c - 'a' + 1);
    }
    u32 parsed = 0;
    const auto res = std::from_chars(t.data(), t.data() + t.size(), parsed);
    if (res.ec == std::errc{} && res.ptr == t.data() + t.size() && parsed >= 1 && parsed <= 15) return parsed;
    return 6;
  }();
  return preset;
}

void note_evaluated(bool rr, u32 preset, i32 quality, std::array<u32, 2> render, std::array<u32, 2> output) noexcept {
  std::lock_guard lock(g_eval_mu);
  g_eval.active = true;
  g_eval.rr = rr;
  g_eval.preset = preset;
  g_eval.quality = quality;
  g_eval.render = render;
  g_eval.output = output;
}

EvalStatus eval_status() noexcept {
  std::lock_guard lock(g_eval_mu);
  return g_eval;
}

}  // namespace larp::gpu::rr_bridge

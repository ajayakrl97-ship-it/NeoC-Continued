// What the frame-presentation modules (planes, the overlay, reflex, the
// upscalers, the frame generators) ask of modules that are not ported yet:
// `host` above all, and `shows`, `cardzones`, `hostmem`, `sharpen`, `slfg`
// and larp-core's texts. One table for the group, filled as the targets
// land; an entry that is null answers as its comment says.
#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "larp/core/base.h"

struct ID3D12Device;
struct ID3D12Resource;

namespace larp::gpu::present {

struct PresentHooks {
  // --- host.rs ---
  // host::compile: `source` compiled by D3DCompile as `target` from `entry`
  // (none: refused, or no hook).
  std::optional<std::vector<u8>> (*host_compile)(std::string_view source, const char* entry, const char* target) = nullptr;
  // host::shown_client_size: the client size of the window frames are shown
  // in (none: no window yet).
  std::optional<std::array<u32, 2>> (*host_shown_client_size)() = nullptr;
  // Host::rtv(slot, resource, None): a view of the whole of `resource` in
  // the host's render target slot `slot` (the handle's ptr; 0: no hook).
  usize (*host_rtv)(u32 slot, ID3D12Resource* resource) = nullptr;

  // Host::upload_buffer(hostmem::Pool::Upload, bytes): a mapped upload
  // buffer of the host's (a reference the caller owns) and where it is
  // mapped (none: refused, or no hook).
  struct Upload {
    ID3D12Resource* resource = nullptr;
    u8* data = nullptr;
  };
  std::optional<Upload> (*host_upload_buffer)(u64 bytes) = nullptr;
  // host::shown_dpi: the DPI of the monitor the shown window is on and the
  // window's client height (none: no window).
  std::optional<std::pair<u32, u32>> (*host_shown_dpi)() = nullptr;

  // Host::video_memory_groups: budget, use, what may be reserved and what
  // is, of the card's own memory and of the PC's shared with it (none: no
  // adapter to ask, or no hook).
  std::optional<std::array<std::array<u64, 4>, 2>> (*host_video_memory_groups)() = nullptr;

  // --- hostmem.rs, cardmem.rs ---
  // hostmem::now() for the card: the pools with bytes, largest first (each
  // pool's number and name), the heaps' free space, and the total.
  struct CardPool {
    usize pool = 0;
    std::string name;
    u64 bytes = 0;
  };
  struct CardAccount {
    std::vector<CardPool> largest;
    u64 free = 0;
    u64 total = 0;
  };
  CardAccount (*hostmem_card)() = nullptr;
  // cardmem::figures().map(target) (none: no figures yet, or no hook).
  std::optional<u64> (*cardmem_target)() = nullptr;

  // --- slfg.rs, dlssfg.rs (until they are ported) ---
  bool (*slfg_live)() = nullptr;             // slfg::live (null: false)
  u32 (*slfg_shown_per_frame)() = nullptr;   // slfg::shown_per_frame
  // dlssfg::running: the generator that generates now, its name and whether
  // it is AMD's kind (Fsr, Ditto); none: no generator runs.
  struct Generator {
    std::string_view name;
    bool amd = false;
  };
  std::optional<Generator> (*dlssfg_running)() = nullptr;
  u32 (*dlssfg_generated_each)() = nullptr;  // dlssfg::generated_each

  // --- reflex.rs's own needs of host.rs, slfg.rs and dlssfg.rs ---
  ID3D12Device* (*host_device)() = nullptr;        // host::host().device (null: no host device)
  u32 (*dlssfg_asked_count)() = nullptr;           // dlssfg::asked_count (null: 0)
  bool (*slfg_reflex_ready)() = nullptr;           // slfg::reflex_ready (null: false)
  i32 (*slfg_reflex_set)(u32 mode) = nullptr;      // slfg::reflex_set (null: refused, -1)
  i32 (*slfg_pcl_marker)(u64 frame, u32 kind) = nullptr;  // slfg::pcl_marker (null: refused, -1)
  i32 (*slfg_reflex_sleep)(u64 frame) = nullptr;   // slfg::reflex_sleep (null: refused, -1)

  // --- shows.rs ---
  // shows::wrote(cpu, resource, what).
  void (*shows_wrote)(usize cpu, ID3D12Resource* resource, const char* what) = nullptr;

  // --- larp-core i18n.rs ---
  // i18n::lookup (null, or an empty answer: the English text the caller has).
  std::string_view (*i18n_lookup)(std::string_view key) = nullptr;
  // i18n::language: the selected language's tag (null: "en").
  std::string_view (*i18n_language)() = nullptr;
};
void set_present_hooks(const PresentHooks& hooks) noexcept;
[[nodiscard]] PresentHooks present_hooks() noexcept;

// larp-core i18n.rs's `format_template`: each `{n}` of `message` that names
// one of `args` is replaced by it; anything else stays as it is.
[[nodiscard]] std::string format_template(std::string_view message, std::span<const std::string_view> args);
// i18n::text through the hook, `english` where it has none.
[[nodiscard]] std::string_view text(std::string_view key, std::string_view english) noexcept;

}  // namespace larp::gpu::present

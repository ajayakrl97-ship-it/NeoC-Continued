// The built-in multi-frame generation unlocker, 2x to 6x (port of larp-gpu
// mfg.rs).
//
// - The NVIDIA card's architecture is found by DXGI adapter enumeration
//   (vendor 0x10DE) and kept; `set_device_adapter` replaces it with the
//   host device's own adapter.
// - On RTX 50 (`Blackwell`) the hardware does up to 6x (5 generated frames)
//   with no NVIDIA binary patched.
// - On RTX 40 (`Ada`), when LARP_MFG_UNLOCKER is on (`1`/`true`/`on`) and no
//   external `mfg\winmm.dll` / `MFGUnlocker.dll` is loaded, the loaded
//   `nvngx_dlssg*.dll` and NVIDIA's OTA DLSS-G `.bin` modules are looked at
//   for the 13-byte `ngx_mfg_gate` check: exactly one match, a forward
//   disp32 (0x10..=0x400), the branch target `cmp r8d, 1`, SEH unwind
//   entries in the image for both, and PAGE_EXECUTE_READ protection; then
//   the 2-byte conditional branch [0x0f, 0x84] becomes the short jump
//   [0xeb, 0x04].
// - Where a loaded module on `Ada` lacks the gate or the checks refuse the
//   patch, the most is held at 1 (2x) so NGX does not freeze, and a status
//   note says so for the menu.
#pragma once

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "larp/core/base.h"

namespace larp::gpu::mfg {

// The NVIDIA card's architecture, as the unlocker's policy reads it.
enum class Arch : u8 { Blackwell, Ada, AmpereTuring, Other };

// Whether LARP_MFG_UNLOCKER is on (`1`, `true` or `on`).
[[nodiscard]] bool enabled();

// Whether an external `mfg\winmm.dll` / `MFGUnlocker.dll` was loaded.
void set_external_loaded(bool loaded) noexcept;
[[nodiscard]] bool external_loaded() noexcept;

// Whether the Ada `ngx_mfg_gate` of a loaded `nvngx_dlssg*.dll` is patched.
[[nodiscard]] bool gate_patched() noexcept;

// The host D3D12 device's adapter (its LUID's two halves) decides the
// architecture, whatever the enumeration found before.
void set_device_adapter(u32 luid_low, i32 luid_high);

// The architecture found (kept; DXGI enumeration the first time).
[[nodiscard]] Arch arch();

// Looks at the loaded `nvngx_dlssg*.dll` and OTA DLSS-G `.bin` modules and
// patches the Ada gate when `enabled() && arch() == Arch::Ada` (never on
// `Blackwell`, never with an external unlocker loaded).
void try_unlock_loaded_providers();

// The most frames generated for each of the title's (1: 2x, 5: 6x).
[[nodiscard]] u32 effective_max_generated(u32 native_most);

// A note for the menu about a hold on Ada, a refusal or the unlocker at
// work (none: nothing to say).
[[nodiscard]] std::optional<std::string> status_note();

namespace detail {

inline constexpr u32 kImageScnMemExecute = 0x2000'0000;
inline constexpr std::array<u8, 2> kGateOrigJcc = {0x0f, 0x84};
inline constexpr std::array<u8, 2> kGatePatchedJmp = {0xeb, 0x04};
inline constexpr std::array<u8, 4> kGateTargetCmpR8d1 = {0x41, 0x83, 0xf8, 0x01};

[[nodiscard]] bool parse_enabled(std::optional<std::string_view> value);
[[nodiscard]] Arch classify_adapter_description(std::string_view description);

struct ExecSection {
  u32 rva = 0;
  u32 size = 0;
  bool operator==(const ExecSection&) const = default;
};
struct PeLayout {
  u32 size_of_image = 0;
  std::vector<ExecSection> exec_sections;
  bool operator==(const PeLayout&) const = default;
};
// The image size and executable sections of a PE32+ image for x64, from
// its headers (none: not one).
[[nodiscard]] std::optional<PeLayout> parse_pe_layout(std::span<const u8> headers);

enum class GateKind : u8 { Unpatched, AlreadyPatched };
struct GateCandidate {
  u32 rva = 0;
  u32 patch_rva = 0;
  i32 disp32 = 0;
  u32 target_rva = 0;
  GateKind kind = GateKind::Unpatched;
  u32 max_gen = 0;
  bool operator==(const GateCandidate&) const = default;
};
struct GateScanResult {
  enum class Kind : u8 { Found, NotFound, Ambiguous, Invalid };
  Kind kind = Kind::NotFound;
  GateCandidate found;         // Found
  usize matches = 0;           // Ambiguous
  const char* why = nullptr;   // Invalid
};
struct GateMatch {
  GateKind kind = GateKind::Unpatched;
  i32 disp32 = 0;
  u32 max_gen = 0;
};
// `test dl, dl; jz +disp32 (or the patched jmp); mov esi, <3|5>` at the
// start of `win` (13 bytes at least).
[[nodiscard]] std::optional<GateMatch> match_gate_window(std::span<const u8> win);

struct ExecSlice {
  u32 rva = 0;
  std::span<const u8> bytes;
};
[[nodiscard]] GateScanResult scan_and_validate_gate(
    std::span<const ExecSlice> sections, u32 size_of_image,
    const std::function<std::optional<std::array<u8, 4>>(u32 target_rva)>& read_target_4,
    const std::function<bool(u32 rva, u32 seh_end_rva)>& verify_seh);

// Whether a page protection (PAGE_*) can be read.
[[nodiscard]] bool is_readable_protect(u32 protect) noexcept;

[[nodiscard]] bool is_dlssg_provider_path(std::string_view full_path, std::string_view file_name);

[[nodiscard]] u32 effective_max_generated_with(u32 native_most, Arch arch, bool enabled, bool external, bool gate_patched,
                                               bool gate_missing, bool gate_rejected, u32 gate_max) noexcept;
[[nodiscard]] std::optional<std::string> status_note_with(Arch arch, bool enabled, bool external, bool gate_patched,
                                                          bool gate_missing, bool gate_rejected, u32 gate_max);

// For tests: the architecture as found, set or forgotten (none).
void set_arch(std::optional<Arch> arch) noexcept;

}  // namespace detail

}  // namespace larp::gpu::mfg

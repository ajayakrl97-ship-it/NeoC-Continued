// mfg.rs's arithmetic: the words, the PE headers, the gate's bytes and the
// policy. The process's modules and the adapters are in mfg_win.cpp.
#include "larp/gpu/mfg.h"

#include <algorithm>
#include <format>

#include "larp/core/switch.h"

namespace larp::gpu::mfg::detail {

namespace {

constexpr u16 kImageDosSignature = 0x5A4D;
constexpr u32 kImageNtSignature = 0x0000'4550;
constexpr u16 kImageFileMachineAmd64 = 0x8664;
constexpr u16 kImageNtOptionalHdr64Magic = 0x020B;
constexpr std::array<u8, 2> kGateSigHead = {0x84, 0xd2};
constexpr i32 kGateDisp32Min = 0x10;
constexpr i32 kGateDisp32Max = 0x400;

std::string ascii_lower(std::string_view text) {
  std::string out(text);
  for (char& c : out)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return out;
}

std::string ascii_upper(std::string_view text) {
  std::string out(text);
  for (char& c : out)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return out;
}

bool ascii_alnum(char c) noexcept {
  return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

std::optional<u16> read_u16_le(std::span<const u8> bytes, usize off) {
  if (off > bytes.size() || bytes.size() - off < 2) return std::nullopt;
  return static_cast<u16>(bytes[off] | (bytes[off + 1] << 8));
}

std::optional<u32> read_u32_le(std::span<const u8> bytes, usize off) {
  if (off > bytes.size() || bytes.size() - off < 4) return std::nullopt;
  return static_cast<u32>(bytes[off]) | (static_cast<u32>(bytes[off + 1]) << 8) | (static_cast<u32>(bytes[off + 2]) << 16) |
         (static_cast<u32>(bytes[off + 3]) << 24);
}

u32 clamp_1_5(u32 v) noexcept { return std::clamp<u32>(v, 1, 5); }

}  // namespace

bool parse_enabled(std::optional<std::string_view> value) {
  if (!value) return false;
  const std::string word = ascii_lower(switches::detail::trimmed(*value));
  return word == "1" || word == "true" || word == "on";
}

Arch classify_adapter_description(std::string_view description) {
  const std::string upper = ascii_upper(description);
  const auto contains = [&](std::string_view what) { return upper.find(what) != std::string::npos; };
  bool has_ada = false;
  for (usize at = 0; at <= upper.size();) {
    usize end = at;
    while (end < upper.size() && ascii_alnum(upper[end])) ++end;
    if (std::string_view(upper).substr(at, end - at) == "ADA") {
      has_ada = true;
      break;
    }
    at = end + 1;
  }
  if (has_ada || contains("L40") || (contains("RTX 40") && !contains("QUADRO"))) return Arch::Ada;
  if ((contains("RTX 50") && !contains("QUADRO")) || contains("BLACKWELL")) return Arch::Blackwell;
  if (contains("RTX 30") || contains("RTX 20") || contains("RTX A") || contains("QUADRO RTX") || contains("TITAN RTX"))
    return Arch::AmpereTuring;
  return Arch::Other;
}

std::optional<PeLayout> parse_pe_layout(std::span<const u8> headers) {
  if (read_u16_le(headers, 0) != kImageDosSignature) return std::nullopt;
  const auto lfanew = read_u32_le(headers, 0x3C);
  if (!lfanew) return std::nullopt;
  const i32 e_lfanew = static_cast<i32>(*lfanew);
  if (e_lfanew < 0x40 || e_lfanew > 0x10'000) return std::nullopt;
  const usize nt = static_cast<usize>(e_lfanew);
  if (read_u32_le(headers, nt) != kImageNtSignature) return std::nullopt;
  const usize file_header = nt + 4;
  if (read_u16_le(headers, file_header) != kImageFileMachineAmd64) return std::nullopt;
  const auto sections = read_u16_le(headers, file_header + 2);
  if (!sections) return std::nullopt;
  const auto opt = read_u16_le(headers, file_header + 16);
  if (!opt) return std::nullopt;
  const usize num_sections = *sections;
  const usize opt_size = *opt;
  if (opt_size < 112) return std::nullopt;
  const usize opt_header = file_header + 20;
  if (read_u16_le(headers, opt_header) != kImageNtOptionalHdr64Magic) return std::nullopt;
  const auto size_of_image = read_u32_le(headers, opt_header + 56);
  if (!size_of_image) return std::nullopt;
  const usize sec_table = opt_header + opt_size;
  const usize table_bytes = num_sections * 40;
  if (sec_table > headers.size() || headers.size() - sec_table < table_bytes) return std::nullopt;

  PeLayout layout;
  layout.size_of_image = *size_of_image;
  for (usize idx = 0; idx < num_sections; ++idx) {
    const usize sec = sec_table + idx * 40;
    const u32 virtual_size = *read_u32_le(headers, sec + 8);
    const u32 virtual_address = *read_u32_le(headers, sec + 12);
    const u32 raw_size = *read_u32_le(headers, sec + 16);
    const u32 characteristics = *read_u32_le(headers, sec + 36);
    if ((characteristics & kImageScnMemExecute) == 0) continue;
    const u32 span = virtual_size != 0 ? virtual_size : raw_size;
    if (virtual_address < layout.size_of_image && span > 0)
      layout.exec_sections.push_back({virtual_address, std::min(span, layout.size_of_image - virtual_address)});
  }
  return layout;
}

std::optional<GateMatch> match_gate_window(std::span<const u8> win) {
  if (win.size() < 13 || win[0] != kGateSigHead[0] || win[1] != kGateSigHead[1]) return std::nullopt;
  GateKind kind;
  if (win[2] == kGateOrigJcc[0] && win[3] == kGateOrigJcc[1])
    kind = GateKind::Unpatched;
  else if (win[2] == kGatePatchedJmp[0] && win[3] == kGatePatchedJmp[1])
    kind = GateKind::AlreadyPatched;
  else
    return std::nullopt;
  const i32 disp32 = static_cast<i32>(*read_u32_le(win, 4));
  if (disp32 < kGateDisp32Min || disp32 > kGateDisp32Max) return std::nullopt;
  if (win[8] != 0xbe || (win[9] != 3 && win[9] != 5) || win[10] != 0 || win[11] != 0 || win[12] != 0) return std::nullopt;
  return GateMatch{kind, disp32, win[9]};
}

GateScanResult scan_and_validate_gate(std::span<const ExecSlice> sections, u32 size_of_image,
                                      const std::function<std::optional<std::array<u8, 4>>(u32)>& read_target_4,
                                      const std::function<bool(u32, u32)>& verify_seh) {
  struct Match {
    u32 rva;
    GateMatch gate;
  };
  std::vector<Match> matches;
  for (const ExecSlice& sec : sections) {
    if (sec.bytes.size() < 13) continue;
    for (usize offset = 0; offset + 13 <= sec.bytes.size(); ++offset) {
      const auto gate = match_gate_window(sec.bytes.subspan(offset, 13));
      if (!gate) continue;
      if (offset > 0xffff'ffffull || static_cast<u32>(offset) > 0xffff'ffffu - sec.rva) continue;
      matches.push_back({sec.rva + static_cast<u32>(offset), *gate});
    }
  }
  GateScanResult result;
  if (matches.empty()) return result;
  if (matches.size() != 1) {
    result.kind = GateScanResult::Kind::Ambiguous;
    result.matches = matches.size();
    return result;
  }
  const auto invalid = [&](const char* why) {
    result.kind = GateScanResult::Kind::Invalid;
    result.why = why;
    return result;
  };
  const u32 rva = matches[0].rva;
  const GateMatch gate = matches[0].gate;
  if (rva > 0xffff'ffffu - 2) return invalid("patch RVA overflow");
  const u32 patch_rva = rva + 2;
  const i64 target = i64{rva} + 8 + i64{gate.disp32};
  if (target < 0 || target + 4 > i64{size_of_image}) return invalid("gate branch target is outside module bounds");
  const u32 target_rva = static_cast<u32>(target);
  if (read_target_4(target_rva) != std::optional(kGateTargetCmpR8d1))
    return invalid("gate branch target does not start with cmp r8d, 1");
  if (target_rva > 0xffff'ffffu - 3) return invalid("SEH target RVA overflow");
  const u32 seh_end_rva = target_rva + 3;
  if (!verify_seh(rva, seh_end_rva))
    return invalid("gate site and branch target do not share valid SEH entries in this image");
  result.kind = GateScanResult::Kind::Found;
  result.found = GateCandidate{rva, patch_rva, gate.disp32, target_rva, gate.kind, gate.max_gen};
  return result;
}

bool is_readable_protect(u32 protect) noexcept {
  // PAGE_GUARD, PAGE_NOCACHE, PAGE_WRITECOMBINE.
  if ((protect & (0x100u | 0x200u | 0x400u)) != 0) return false;
  switch (protect & 0xFF) {
    case 0x02:  // PAGE_READONLY
    case 0x04:  // PAGE_READWRITE
    case 0x08:  // PAGE_WRITECOPY
    case 0x20:  // PAGE_EXECUTE_READ
    case 0x40:  // PAGE_EXECUTE_READWRITE
    case 0x80:  // PAGE_EXECUTE_WRITECOPY
      return true;
    default:
      return false;
  }
}

bool is_dlssg_provider_path(std::string_view full_path, std::string_view file_name) {
  const std::string file_name_lower = ascii_lower(file_name);
  if (file_name_lower.find("nvngx_dlssg") != std::string::npos) return true;
  const std::string full_path_lower = ascii_lower(full_path);
  return (full_path_lower.find("\\models\\dlssg\\") != std::string::npos ||
          full_path_lower.find("/models/dlssg/") != std::string::npos) &&
         file_name_lower.ends_with(".bin");
}

u32 effective_max_generated_with(u32 native_most, Arch arch, bool enabled, bool external, bool gate_patched,
                                 bool gate_missing, bool gate_rejected, u32 gate_max) noexcept {
  if (!enabled && !external) return clamp_1_5(native_most);
  switch (arch) {
    case Arch::Ada:
      if (external) return 5;
      if (gate_patched) return clamp_1_5(gate_max);
      if (gate_missing || gate_rejected) return 1;
      return clamp_1_5(native_most);
    case Arch::Blackwell:
      return clamp_1_5(native_most);
    case Arch::AmpereTuring:
    case Arch::Other:
      break;
  }
  return external ? 5 : clamp_1_5(native_most);
}

std::optional<std::string> status_note_with(Arch arch, bool enabled, bool external, bool gate_patched, bool gate_missing,
                                            bool gate_rejected, u32 gate_max) {
  if (!enabled && !external) return std::nullopt;
  if (external) return "MFG Unlocker: external DLL active.";
  switch (arch) {
    case Arch::Ada:
      if (gate_patched)
        return std::format("Built-in MFG Unlocker active (Ada gate patched, up to {}x).", clamp_1_5(gate_max) + 1);
      if (gate_rejected) return "MFG Unlocker: Ada gate validation rejected patch (see log); held at safe cap";
      if (gate_missing)
        return "MFG Unlocker: nvngx_dlssg.dll lacks multi-frame gate (update DLSS-G to 310.7+); held at 2x";
      return "Built-in MFG Unlocker active (Ada).";
    case Arch::Blackwell:
      return "Built-in MFG Unlocker active (Blackwell native, up to 6x).";
    case Arch::AmpereTuring:
      return "Built-in MFG Unlocker active (RTX 30/20 requires external mfg\\winmm.dll for DLSS-G).";
    case Arch::Other:
      break;
  }
  return "Built-in MFG Unlocker active.";
}

}  // namespace larp::gpu::mfg::detail

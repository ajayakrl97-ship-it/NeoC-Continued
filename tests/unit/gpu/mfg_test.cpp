// The multi-frame generation unlocker (mfg.rs): the Rust's tests of the gate
// finder on built PE images, the provider paths, the architectures, the
// policy and its notes.
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "larp/gpu/mfg.h"

using namespace larp;
namespace mf = larp::gpu::mfg;
namespace md = larp::gpu::mfg::detail;

namespace {

struct Section {
  u32 rva;
  u32 chars;
  std::vector<u8> bytes;
};

void put16(std::vector<u8>& img, usize at, u16 v) { std::memcpy(img.data() + at, &v, 2); }
void put32(std::vector<u8>& img, usize at, u32 v) { std::memcpy(img.data() + at, &v, 4); }

std::vector<u8> build_test_pe(const std::vector<Section>& sections, u32 size_of_image) {
  std::vector<u8> img(size_of_image, 0);
  put16(img, 0, 0x5A4D);
  const usize nt = 0x80;
  put32(img, 0x3C, static_cast<u32>(nt));
  put32(img, nt, 0x0000'4550);
  put16(img, nt + 4, 0x8664);
  put16(img, nt + 6, static_cast<u16>(sections.size()));
  const u16 opt_size = 0xF0;
  put16(img, nt + 20, opt_size);
  const usize opt = nt + 24;
  put16(img, opt, 0x020B);
  put32(img, opt + 56, size_of_image);
  put32(img, opt + 60, 0x400);
  const usize sec_table = opt + opt_size;
  for (usize i = 0; i < sections.size(); ++i) {
    const usize s = sec_table + i * 40;
    const u32 vsize = static_cast<u32>(sections[i].bytes.size());
    put32(img, s + 8, vsize);
    put32(img, s + 12, sections[i].rva);
    put32(img, s + 16, vsize);
    put32(img, s + 36, sections[i].chars);
    std::memcpy(img.data() + sections[i].rva, sections[i].bytes.data(), sections[i].bytes.size());
  }
  return img;
}

md::GateScanResult scan_pe_bytes(const std::vector<u8>& image, bool seh_ok, u32* seh_rva = nullptr,
                                 u32* seh_end = nullptr) {
  const auto layout = md::parse_pe_layout(image);
  md::GateScanResult none;
  if (!layout) {
    CHECK(layout.has_value());
    return none;
  }
  std::vector<md::ExecSlice> slices;
  for (const md::ExecSection& sec : layout->exec_sections)
    slices.push_back({sec.rva, std::span<const u8>(image.data() + sec.rva, sec.size)});
  return md::scan_and_validate_gate(
      slices, layout->size_of_image,
      [&](u32 target_rva) -> std::optional<std::array<u8, 4>> {
        if (usize{target_rva} + 4 > image.size()) return std::nullopt;
        return std::array<u8, 4>{image[target_rva], image[target_rva + 1], image[target_rva + 2], image[target_rva + 3]};
      },
      [&](u32 rva, u32 end) {
        if (seh_rva != nullptr) *seh_rva = rva;
        if (seh_end != nullptr) *seh_end = end;
        return seh_ok;
      });
}

std::array<u8, 13> gate_bytes_with(bool patched, i32 disp32, u8 max_gen) {
  const auto jcc = patched ? md::kGatePatchedJmp : md::kGateOrigJcc;
  const u32 d = static_cast<u32>(disp32);
  return {0x84, 0xd2, jcc[0], jcc[1], static_cast<u8>(d), static_cast<u8>(d >> 8), static_cast<u8>(d >> 16),
          static_cast<u8>(d >> 24), 0xbe, max_gen, 0x00, 0x00, 0x00};
}
std::array<u8, 13> gate_bytes(bool patched) { return gate_bytes_with(patched, 0x0103, 5); }

void place(std::vector<u8>& text, usize at, std::span<const u8> bytes) {
  std::memcpy(text.data() + at, bytes.data(), bytes.size());
}

bool found(const md::GateScanResult& r, const md::GateCandidate& want) {
  return r.kind == md::GateScanResult::Kind::Found && r.found == want;
}

}  // namespace

TEST(gpu_mfg_pe_gate_finder_unique_match_and_already_patched) {
  std::vector<u8> text(0x400, 0x90);
  const usize gate_off = 0x40;
  place(text, gate_off, gate_bytes(false));
  const usize target_off = gate_off + 8 + 0x0103;
  place(text, target_off, md::kGateTargetCmpR8d1);

  const auto pe = build_test_pe({{0x1000, md::kImageScnMemExecute, text}}, 0x2000);
  CHECK(found(scan_pe_bytes(pe, true),
              {0x1040, 0x1042, 0x0103, 0x1040 + 8 + 0x0103, md::GateKind::Unpatched, 5}));

  // Already patched [0xeb, 0x04] is recognized cleanly.
  std::vector<u8> text_patched = text;
  place(text_patched, gate_off, gate_bytes(true));
  const auto pe_patched = build_test_pe({{0x1000, md::kImageScnMemExecute, text_patched}}, 0x2000);
  CHECK(found(scan_pe_bytes(pe_patched, true),
              {0x1040, 0x1042, 0x0103, 0x1040 + 8 + 0x0103, md::GateKind::AlreadyPatched, 5}));
}

TEST(gpu_mfg_pe_gate_finder_supports_4x_variants_custom_disp32_unaligned_and_seh_end_byte) {
  // DLSS-G 310.1-310.6 (max_gen = 3), a disp32 of 0x240, an odd RVA.
  std::vector<u8> text(0x500, 0x90);
  const usize gate_off = 0x41;
  const i32 disp32 = 0x0240;
  place(text, gate_off, gate_bytes_with(false, disp32, 3));
  const usize target_off = gate_off + 8 + static_cast<usize>(disp32);
  place(text, target_off, md::kGateTargetCmpR8d1);
  const auto pe = build_test_pe({{0x1000, md::kImageScnMemExecute, text}}, 0x2000);

  u32 seh_rva = 0;
  u32 seh_end = 0;
  const auto res = scan_pe_bytes(pe, true, &seh_rva, &seh_end);
  const u32 expected_target = 0x1041 + 8 + static_cast<u32>(disp32);
  CHECK(seh_rva == 0x1041);
  CHECK(seh_end == expected_target + 3);
  CHECK(found(res, {0x1041, 0x1043, disp32, expected_target, md::GateKind::Unpatched, 3}));

  // A disp32 outside 0x10..=0x400 and a max_gen that is neither 3 nor 5 are no gate.
  std::vector<u8> out_of_range(0x600, 0x90);
  place(out_of_range, 0x40, gate_bytes_with(false, 0x0401, 5));
  place(out_of_range, 0x100, gate_bytes_with(false, 0x0008, 5));
  place(out_of_range, 0x200, gate_bytes_with(false, 0x0103, 7));
  const auto pe_bad = build_test_pe({{0x1000, md::kImageScnMemExecute, out_of_range}}, 0x2000);
  CHECK(scan_pe_bytes(pe_bad, true).kind == md::GateScanResult::Kind::NotFound);
}

TEST(gpu_mfg_pe_gate_finder_rejects_duplicates_bad_target_and_seh) {
  // No gate (and a section that is not executable is not looked at).
  std::vector<u8> rdata(0x300, 0);
  place(rdata, 0x20, gate_bytes(false));
  const auto pe_non_exec = build_test_pe(
      {{0x1000, md::kImageScnMemExecute, std::vector<u8>(0x100, 0x90)}, {0x2000, 0x4000'0000, rdata}}, 0x3000);
  CHECK(scan_pe_bytes(pe_non_exec, true).kind == md::GateScanResult::Kind::NotFound);

  // Two matches.
  std::vector<u8> dup_text(0x600, 0x90);
  place(dup_text, 0x20, gate_bytes(false));
  place(dup_text, 0x20 + 8 + 0x103, md::kGateTargetCmpR8d1);
  place(dup_text, 0x200, gate_bytes(false));
  place(dup_text, 0x200 + 8 + 0x103, md::kGateTargetCmpR8d1);
  const auto pe_dup = build_test_pe({{0x1000, md::kImageScnMemExecute, dup_text}}, 0x2000);
  const auto dup = scan_pe_bytes(pe_dup, true);
  CHECK(dup.kind == md::GateScanResult::Kind::Ambiguous && dup.matches == 2);

  // The wrong instruction at the branch target.
  std::vector<u8> bad_target(0x400, 0x90);
  place(bad_target, 0x40, gate_bytes(false));
  const auto pe_bad_target = build_test_pe({{0x1000, md::kImageScnMemExecute, bad_target}}, 0x2000);
  CHECK(scan_pe_bytes(pe_bad_target, true).kind == md::GateScanResult::Kind::Invalid);

  // No SEH entries.
  std::vector<u8> valid_text(0x400, 0x90);
  place(valid_text, 0x40, gate_bytes(false));
  place(valid_text, 0x40 + 8 + 0x103, md::kGateTargetCmpR8d1);
  const auto pe_seh_fail = build_test_pe({{0x1000, md::kImageScnMemExecute, valid_text}}, 0x2000);
  CHECK(scan_pe_bytes(pe_seh_fail, false).kind == md::GateScanResult::Kind::Invalid);
}

TEST(gpu_mfg_dlssg_provider_path_matches_dll_and_ota_bin) {
  CHECK(md::is_dlssg_provider_path("C:\\Larp\\bin\\dlss\\nvngx_dlssg.dll", "nvngx_dlssg.dll"));
  CHECK(md::is_dlssg_provider_path("C:\\ProgramData\\NVIDIA\\NGX\\models\\dlssg\\versions\\190_E658703.bin",
                                   "190_E658703.bin"));
  CHECK(!md::is_dlssg_provider_path("C:\\ProgramData\\NVIDIA\\NGX\\models\\dlss\\versions\\190_E658703.bin",
                                    "190_E658703.bin"));
  CHECK(!md::is_dlssg_provider_path("C:\\Larp\\bin\\dlss\\nvngx_dlss.dll", "nvngx_dlss.dll"));
}

TEST(gpu_mfg_architecture_classification) {
  using mf::Arch;
  CHECK(md::classify_adapter_description("NVIDIA GeForce RTX 5090") == Arch::Blackwell);
  CHECK(md::classify_adapter_description("nvidia geforce rtx 5070 ti") == Arch::Blackwell);
  CHECK(md::classify_adapter_description("NVIDIA RTX PRO 6000 Blackwell") == Arch::Blackwell);
  CHECK(md::classify_adapter_description("NVIDIA GeForce RTX 4090") == Arch::Ada);
  CHECK(md::classify_adapter_description("NVIDIA GeForce RTX 4060 Laptop GPU") == Arch::Ada);
  CHECK(md::classify_adapter_description("NVIDIA RTX 5000 Ada Generation") == Arch::Ada);
  CHECK(md::classify_adapter_description("NVIDIA RTX 6000 Ada") == Arch::Ada);
  CHECK(md::classify_adapter_description("NVIDIA RTX 2000 Ada Generation") == Arch::Ada);
  CHECK(md::classify_adapter_description("NVIDIA L40S") == Arch::Ada);
  CHECK(md::classify_adapter_description("NVIDIA L40") == Arch::Ada);
  CHECK(md::classify_adapter_description("NVIDIA GeForce RTX 3080") == Arch::AmpereTuring);
  CHECK(md::classify_adapter_description("NVIDIA GeForce RTX 2080 Ti") == Arch::AmpereTuring);
  CHECK(md::classify_adapter_description("NVIDIA RTX A5000") == Arch::AmpereTuring);
  CHECK(md::classify_adapter_description("Quadro RTX 4000") == Arch::AmpereTuring);
  CHECK(md::classify_adapter_description("Quadro RTX 6000") == Arch::AmpereTuring);
  CHECK(md::classify_adapter_description("NVIDIA TITAN RTX") == Arch::AmpereTuring);
  CHECK(md::classify_adapter_description("AMD Radeon RX 7900 XTX") == Arch::Other);
  CHECK(md::classify_adapter_description("Microsoft Basic Display Adapter") == Arch::Other);
}

TEST(gpu_mfg_effective_max_generated_policy_states) {
  using mf::Arch;
  const auto most = md::effective_max_generated_with;
  // Off: the native limit up to 6x (5 generated), Blackwell's native 6x included.
  CHECK(most(0, Arch::Blackwell, false, false, false, false, false, 5) == 1);
  CHECK(most(1, Arch::Ada, false, false, false, false, false, 5) == 1);
  CHECK(most(3, Arch::Blackwell, false, false, false, false, false, 5) == 3);
  CHECK(most(5, Arch::Blackwell, false, false, false, false, false, 5) == 5);
  // Blackwell, on: the driver's and the DLL's limit.
  CHECK(most(1, Arch::Blackwell, true, false, false, false, false, 5) == 1);
  CHECK(most(3, Arch::Blackwell, true, false, false, false, false, 5) == 3);
  CHECK(most(5, Arch::Blackwell, true, false, false, false, false, 5) == 5);
  // Ada, on: the gate's own most when patched; 1 (2x) when missing or refused.
  CHECK(most(1, Arch::Ada, true, false, true, false, false, 5) == 5);
  CHECK(most(1, Arch::Ada, true, false, true, false, false, 3) == 3);
  CHECK(most(3, Arch::Ada, true, false, false, true, false, 5) == 1);
  CHECK(most(3, Arch::Ada, true, false, false, false, true, 5) == 1);
  CHECK(most(1, Arch::Ada, true, false, false, false, false, 5) == 1);
  CHECK(most(3, Arch::Ada, true, false, false, false, false, 5) == 3);
  // An external DLL: 5 (6x).
  CHECK(most(1, Arch::AmpereTuring, true, true, false, false, false, 5) == 5);
  CHECK(most(1, Arch::AmpereTuring, false, true, false, false, false, 5) == 5);
  CHECK(most(1, Arch::Ada, true, true, false, true, false, 5) == 5);
  CHECK(most(1, Arch::Ada, true, true, false, false, true, 5) == 5);
  CHECK(most(1, Arch::AmpereTuring, true, false, false, false, false, 5) == 1);
  CHECK(most(5, Arch::AmpereTuring, true, false, false, false, false, 5) == 5);
}

TEST(gpu_mfg_env_parsing_and_status_notes) {
  using mf::Arch;
  CHECK(md::parse_enabled("1"));
  CHECK(md::parse_enabled(" true "));
  CHECK(md::parse_enabled("ON"));
  CHECK(!md::parse_enabled("0"));
  CHECK(!md::parse_enabled("false"));
  CHECK(!md::parse_enabled(std::nullopt));

  CHECK(md::status_note_with(Arch::Blackwell, false, false, false, false, false, 5) == std::nullopt);
  CHECK(md::status_note_with(Arch::Ada, true, false, false, true, false, 5) ==
        std::optional<std::string>(
            "MFG Unlocker: nvngx_dlssg.dll lacks multi-frame gate (update DLSS-G to 310.7+); held at 2x"));
  const auto refused = md::status_note_with(Arch::Ada, true, false, false, false, true, 5);
  CHECK(refused && refused->find("rejected") != std::string::npos);
  CHECK(md::status_note_with(Arch::Ada, true, false, true, false, false, 5) ==
        std::optional<std::string>("Built-in MFG Unlocker active (Ada gate patched, up to 6x)."));
  CHECK(md::status_note_with(Arch::Ada, true, false, true, false, false, 3) ==
        std::optional<std::string>("Built-in MFG Unlocker active (Ada gate patched, up to 4x)."));
  CHECK(md::status_note_with(Arch::Blackwell, true, false, false, false, false, 5).has_value());
  CHECK(md::status_note_with(Arch::AmpereTuring, false, true, false, false, false, 5).has_value());
}

// Not in the Rust: the protections a scan reads through, and the state the
// public calls keep.
TEST(gpu_mfg_protections_and_state) {
  for (const u32 ok : {0x02u, 0x04u, 0x08u, 0x20u, 0x40u, 0x80u}) CHECK(md::is_readable_protect(ok));
  for (const u32 no : {0x00u, 0x01u, 0x10u, 0x102u, 0x220u, 0x404u}) CHECK(!md::is_readable_protect(no));
  CHECK(!mf::gate_patched());
  mf::set_external_loaded(true);
  CHECK(mf::external_loaded());
  md::set_arch(mf::Arch::AmpereTuring);
  CHECK(mf::arch() == mf::Arch::AmpereTuring);
  CHECK(mf::effective_max_generated(1) == 5);
  CHECK(mf::status_note() == std::optional<std::string>("MFG Unlocker: external DLL active."));
  mf::set_external_loaded(false);
  md::set_arch(std::nullopt);
}

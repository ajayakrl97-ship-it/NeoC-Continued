// refdiff's modes for the frame-presentation modules of larp-gpu (mfg,
// framewaits, planes, overlay, reflex, the upscalers and the frame
// generators); tools/refdiff.cpp dispatches here (`gpu_present_run`). Each
// mode draws its cases from a splitmix64 stream the Rust harness (refdiff-rs
// src/gpu_present.rs and the file named at each mode) draws the same way,
// and prints the same lines.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "larp/gpu/ffx.h"
#include "larp/gpu/framewaits.h"
#include "larp/gpu/mfg.h"
#include "larp/gpu/overlay.h"
#include "larp/gpu/overlay_perf.h"
#include "larp/gpu/planes.h"
#include "larp/gpu/reflex.h"

using namespace larp;

namespace {

struct Mix {
  u64 s;
  u64 next() {
    u64 z = (s += 0x9e37'79b9'7f4a'7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58'476d'1ce4'e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d0'49bb'1331'11ebull;
    return z ^ (z >> 31);
  }
  u32 below(u32 n) { return static_cast<u32>(next() % n); }
};

unsigned long long ull(u64 v) { return static_cast<unsigned long long>(v); }

// `refdiff gpu-mfg <n>` (refdiff-rs src/gpu_present/mfg.rs): the switch's
// words, an adapter's architecture, the policy and its note, a provider's
// path, and PE images with gates in them parsed and scanned.
namespace mfg_cases {

namespace mf = gpu::mfg;
namespace md = gpu::mfg::detail;

constexpr std::array<std::string_view, 12> kWords = {"1", "true",  "on", "ON",     " True ", "0",
                                                     "false", "", "  on\t", "yes", "1 ",     "o n"};
constexpr std::array<std::string_view, 24> kTokens = {
    "NVIDIA", "GeForce", "RTX",   "4090",      "40",     "50",  "5090", "Ada", "ADA",    "ada",    "L40S",    "Quadro",
    "QUADRO", "A5000",   "TITAN", "Blackwell", "nvidia", "rtx", "30",   "20",  "Radeon", "Laptop", "Adapter", "L4"};
constexpr std::array<std::string_view, 6> kSeps = {" ", " ", "-", "", "_", "("};
constexpr std::array<std::string_view, 8> kDirs = {"C:\\Larp\\bin\\dlss\\",
                                                   "C:\\ProgramData\\NVIDIA\\NGX\\models\\dlssg\\versions\\",
                                                   "C:/x/models/dlssg/",
                                                   "C:\\ProgramData\\NVIDIA\\NGX\\Models\\DLSSG\\v\\",
                                                   "C:\\models\\dlss\\",
                                                   "",
                                                   "D:\\models\\dlssg",
                                                   "/models/dlssg/"};
constexpr std::array<std::string_view, 8> kFiles = {"nvngx_dlssg.dll", "NVNGX_DLSSG.DLL",   "190_E658703.bin", "x.BIN",
                                                    "nvngx_dlss.dll",  "nvngx_dlssg_2.dll", "a.bin.txt",       "bin"};
constexpr std::array<i32, 8> kDisps = {0x103, 0x240, 0x10, 0x400, 0x401, 0x8, -4, 0x3f0};
constexpr std::array<u8, 4> kGens = {3, 5, 7, 5};
constexpr std::array<u16, 4> kOptSizes = {0xF0, 0x70, 0x6f, 0x100};
constexpr std::array<u32, 5> kGates = {0, 1, 1, 1, 2};

void put(std::vector<u8>& img, usize at, std::initializer_list<u8> bytes) {
  usize i = 0;
  for (const u8 b : bytes) {
    if (at + i < img.size()) img[at + i] = b;
    ++i;
  }
}
void put16(std::vector<u8>& img, usize at, u16 v) { put(img, at, {static_cast<u8>(v), static_cast<u8>(v >> 8)}); }
void put32(std::vector<u8>& img, usize at, u32 v) {
  put(img, at, {static_cast<u8>(v), static_cast<u8>(v >> 8), static_cast<u8>(v >> 16), static_cast<u8>(v >> 24)});
}

int run(u64 n) {
  Mix m{1159};
  std::string out;
  for (u64 c = 0; c < n; ++c) {
    const std::optional<std::string_view> word =
        m.below(8) == 0 ? std::nullopt : std::optional<std::string_view>(kWords[m.below(12)]);
    std::printf("%llu on=%d", ull(c), md::parse_enabled(word) ? 1 : 0);

    std::string description;
    const u32 count = m.below(6);
    for (u32 i = 0; i < count; ++i) {
      if (i > 0) description += kSeps[m.below(6)];
      description += kTokens[m.below(24)];
    }
    std::printf(" arch=%u", static_cast<unsigned>(md::classify_adapter_description(description)));

    const u32 native = m.below(8);
    const auto arch = static_cast<mf::Arch>(m.below(4));
    const u32 bits = m.below(32);
    const u32 gate_max = m.below(8);
    const bool enabled = (bits & 1) != 0, external = (bits & 2) != 0, patched = (bits & 4) != 0, missing = (bits & 8) != 0,
               rejected = (bits & 16) != 0;
    const u32 most = md::effective_max_generated_with(native, arch, enabled, external, patched, missing, rejected, gate_max);
    const auto note = md::status_note_with(arch, enabled, external, patched, missing, rejected, gate_max);
    std::printf(" most=%u note=%s", most, note ? note->c_str() : "-");

    const std::string_view dir = kDirs[m.below(8)];
    const std::string_view file = kFiles[m.below(8)];
    std::printf(" prov=%d", md::is_dlssg_provider_path(std::string(dir) + std::string(file), file) ? 1 : 0);

    const u32 size_of_image = 0x1000 + 0x800 * m.below(5);
    std::vector<u8> img(size_of_image, 0);
    const usize nt = 0x40 + 8 * usize{m.below(24)};
    const u16 opt_size = kOptSizes[m.below(4)];
    const usize sections = m.below(4);
    put16(img, 0, 0x5A4D);
    put32(img, 0x3C, static_cast<u32>(nt));
    put32(img, nt, 0x0000'4550);
    put16(img, nt + 4, 0x8664);
    put16(img, nt + 6, static_cast<u16>(sections));
    put16(img, nt + 20, opt_size);
    const usize opt = nt + 24;
    put16(img, opt, 0x020B);
    put32(img, opt + 56, size_of_image);
    const usize table = opt + opt_size;
    for (usize i = 0; i < sections; ++i) {
      const usize s = table + i * 40;
      const u32 rva = 0x400 + 0x100 * m.below(16);
      const u32 len = 0x40 + m.below(0x500);
      const u32 chars = m.below(4) == 0 ? 0x4000'0000u : md::kImageScnMemExecute;
      const u32 vsize = m.below(6) == 0 ? 0 : len;
      put32(img, s + 8, vsize);
      put32(img, s + 12, rva);
      put32(img, s + 16, len);
      put32(img, s + 36, chars);
      for (usize at = 0; at < len; ++at) put(img, rva + at, {0x90});
      const u32 gates = kGates[m.below(5)];
      for (u32 g = 0; g < gates; ++g) {
        const usize off = m.below(len);
        const i32 disp = kDisps[m.below(8)];
        const auto jcc = m.below(4) == 0 ? md::kGatePatchedJmp : md::kGateOrigJcc;
        const u8 max_gen = kGens[m.below(4)];
        const u32 d = static_cast<u32>(disp);
        put(img, rva + off,
            {0x84, 0xd2, jcc[0], jcc[1], static_cast<u8>(d), static_cast<u8>(d >> 8), static_cast<u8>(d >> 16),
             static_cast<u8>(d >> 24), 0xbe, max_gen, 0, 0, 0});
        if (m.below(5) != 0) {
          const i64 target = i64{rva} + static_cast<i64>(off) + 8 + i64{disp};
          if (target >= 0)
            put(img, static_cast<usize>(target),
                {md::kGateTargetCmpR8d1[0], md::kGateTargetCmpR8d1[1], md::kGateTargetCmpR8d1[2], md::kGateTargetCmpR8d1[3]});
        }
      }
    }
    if (m.below(10) == 0) {
      const usize at = m.below(0x200);
      img[at] ^= static_cast<u8>(1u << m.below(8));
    }
    const usize headers = m.below(8) == 0 ? m.below(static_cast<u32>(img.size())) : img.size();
    const bool seh_ok = m.below(6) != 0;
    const auto layout = md::parse_pe_layout(std::span<const u8>(img.data(), headers));
    if (!layout) {
      std::printf(" pe=none\n");
      continue;
    }
    std::printf(" pe=%x", layout->size_of_image);
    std::vector<md::ExecSlice> slices;
    for (const md::ExecSection& sec : layout->exec_sections) {
      std::printf(",%x+%x", sec.rva, sec.size);
      if (u64{sec.rva} + sec.size <= img.size())
        slices.push_back({sec.rva, std::span<const u8>(img.data() + sec.rva, sec.size)});
    }
    const md::GateScanResult scan = md::scan_and_validate_gate(
        slices, layout->size_of_image,
        [&](u32 target_rva) -> std::optional<std::array<u8, 4>> {
          if (u64{target_rva} + 4 > img.size()) return std::nullopt;
          return std::array<u8, 4>{img[target_rva], img[target_rva + 1], img[target_rva + 2], img[target_rva + 3]};
        },
        [&](u32, u32) { return seh_ok; });
    switch (scan.kind) {
      case md::GateScanResult::Kind::Found:
        std::printf(" gate=F:%x:%x:%d:%x:%d:%u\n", scan.found.rva, scan.found.patch_rva, scan.found.disp32,
                    scan.found.target_rva, scan.found.kind == md::GateKind::AlreadyPatched ? 1 : 0, scan.found.max_gen);
        break;
      case md::GateScanResult::Kind::NotFound:
        std::printf(" gate=N\n");
        break;
      case md::GateScanResult::Kind::Ambiguous:
        std::printf(" gate=A%llu\n", ull(scan.matches));
        break;
      case md::GateScanResult::Kind::Invalid:
        std::printf(" gate=I:%s\n", scan.why);
        break;
    }
  }
  return 0;
}

}  // namespace mfg_cases

// `refdiff gpu-framewaits <n>` (refdiff-rs src/gpu_present/framewaits.rs):
// the three lines of a report from sums of every magnitude.
namespace framewaits_cases {

namespace fw = gpu::framewaits;

u64 some(Mix& m) {
  switch (m.below(6)) {
    case 0:
      return 0;
    case 1:
      return m.below(10);
    case 2:
      return m.below(1000);
    case 3:
      return m.below(1'000'000);
    case 4:
      return m.next() % 100'000'000'000ull;
    default:
      return u64{m.below(50)} * 125;
  }
}

int run(u64 n) {
  Mix m{367};
  for (u64 c = 0; c < n; ++c) {
    f64 frames = 0;
    switch (m.below(6)) {
      case 0:
        frames = 1.0;
        break;
      case 1:
        frames = 600.0;
        break;
      case 2:
        frames = static_cast<f64>(1 + m.below(4000)) / 2.0;
        break;
      case 3:
        frames = static_cast<f64>(1 + m.below(100'000)) / 3.0;
        break;
      default:
        frames = static_cast<f64>(1 + m.below(2000));
        break;
    }
    const u32 count = m.below(4) == 0 ? m.below(20) : m.below(5);
    std::vector<std::pair<uptr, fw::detail::PlaceSums>> places;
    for (u32 i = 0; i < count; ++i) {
      uptr at = 0;
      switch (m.below(6)) {
        case 0:
          at = 0;
          break;
        case 1:
          at = 1;
          break;
        default:
          at = 2 + static_cast<uptr>(m.next() % 0x4000'0000ull);
          break;
      }
      fw::detail::PlaceSums sums{};
      sums[0] = 1 + some(m);
      sums[1] = some(m);
      sums[2] = some(m);
      sums[3] = m.below(40);
      places.emplace_back(at, sums);
    }
    std::array<std::array<u64, fw::kSlices>, 2> after{};
    for (auto& what : after) {
      u32 filled = 0;
      switch (m.below(4)) {
        case 0:
          filled = 0;
          break;
        case 1:
          filled = static_cast<u32>(fw::kSlices);
          break;
        default:
          filled = m.below(static_cast<u32>(fw::kSlices) + 1);
          break;
      }
      for (u32 i = 0; i < filled; ++i) what[i] = m.below(3) == 0 ? 0 : some(m);
    }
    std::array<std::array<u64, 3>, fw::kCalls> calls{};
    for (auto& sum : calls) {
      if (m.below(3) != 0) {
        sum[0] = some(m);
        sum[1] = some(m);
        sum[2] = some(m);
      }
    }
    const u64 slept = some(m);
    const u64 slept_us = some(m);
    std::vector<std::pair<uptr, std::array<u64, 3>>> fences;
    const u32 fence_count = m.below(4);
    for (u32 i = 0; i < fence_count; ++i) {
      const uptr fence = static_cast<uptr>(m.next() % 0x7fff'ffff'ffffull);
      std::array<u64, 3> sum{};
      sum[0] = some(m);
      sum[1] = some(m);
      sum[2] = some(m);
      fences.emplace_back(fence, sum);
    }
    std::printf("%llu %016llx\n", ull(c), ull(std::bit_cast<u64>(frames)));
    const auto line = [](const std::optional<std::string>& text) { std::printf("%s\n", text ? text->c_str() : "-"); };
    line(fw::detail::sleeps_line(std::move(places), frames));
    line(fw::detail::slices_line(after[0], after[1], frames));
    line(fw::detail::frame_line(calls, slept, slept_us, std::move(fences), frames));
  }
  return 0;
}

}  // namespace framewaits_cases

// `refdiff gpu-planes <n>` (refdiff-rs src/gpu_present/planes.rs): the
// exposure asked for and its figures, the viewport that keeps a back
// buffer's aspect in a window, and what a plane's draw is given.
namespace planes_cases {

namespace pd = gpu::planes::detail;

constexpr std::array<std::array<u32, 2>, 10> kDims = {{{1920, 1080}, {2560, 1440}, {3840, 2160}, {1920, 1200},
                                                       {3440, 1440}, {5120, 1440}, {1280, 720},  {2560, 1080},
                                                       {1366, 768},  {3840, 1600}}};
constexpr std::array<f32, 4> kWhites = {80.0f, 150.0f, 203.0f, 500.0f};

std::array<u32, 2> size(Mix& m) {
  switch (m.below(8)) {
    case 0: {
      const u32 w = m.below(3);
      const u32 h = m.below(3);
      return {w, h};
    }
    case 1:
    case 2: {
      const u32 w = 1 + m.below(8000);
      const u32 h = 1 + m.below(5000);
      return {w, h};
    }
    default:
      return kDims[m.below(10)];
  }
}

unsigned bits(f32 v) { return std::bit_cast<u32>(v); }

int run(u64 n) {
  Mix m{435};
  for (u64 c = 0; c < n; ++c) {
    f64 ev = 0;
    switch (m.below(8)) {
      case 0:
        ev = std::bit_cast<f64>(m.next());
        break;
      case 1:
        ev = std::numeric_limits<f64>::quiet_NaN();
        break;
      case 2:
        ev = m.below(2) == 0 ? std::numeric_limits<f64>::infinity() : -std::numeric_limits<f64>::infinity();
        break;
      default:
        ev = (static_cast<f64>(m.below(60001)) - 30000.0) / 10000.0;
        break;
    }
    const f32 e = pd::exposure_of(ev);
    std::printf("%llu ev=%08x", ull(c), bits(e));
    if (std::fabs(e) <= 1e-4f) {
      std::printf(" -");
    } else {
      const auto figures = pd::exposure_figures(e);
      std::printf(" %s %s", figures[0].c_str(), figures[1].c_str());
    }

    const std::array<u32, 2> buf = size(m);
    const std::array<u32, 2> win = size(m);
    const auto window = pd::aspect_viewport_for(buf, win);
    if (!window)
      std::printf(" vp=none");
    else
      std::printf(" vp=%08x,%08x,%08x,%08x", bits(window->top_left_x), bits(window->top_left_y), bits(window->width),
                  bits(window->height));

    const bool blend = m.below(2) == 1;
    const bool hdr = m.below(2) == 1;
    const f32 paper_white = m.below(4) == 0 ? std::bit_cast<f32>(static_cast<u32>(m.next())) : kWhites[m.below(4)];
    const bool native = m.below(3) == 0;
    const std::array<u32, 2> source = m.below(3) == 0 ? size(m) : kDims[m.below(3)];
    const pd::Drawn d = pd::drawn(buf, blend, hdr, e, paper_white, window, native, source[0], source[1]);
    std::printf(" c=%08x,%08x,%u d=%08x,%08x,%08x,%08x clear=%d\n", d.constants[0], d.constants[1], d.constants[2],
                bits(d.viewport.top_left_x), bits(d.viewport.top_left_y), bits(d.viewport.width), bits(d.viewport.height),
                d.clear ? 1 : 0);
  }
  return 0;
}

}  // namespace planes_cases

// `refdiff gpu-overlay <n>` (refdiff-rs src/gpu_present/overlay.rs): a
// panel's fit, its drawing, the encodings and the squeeze; the squeeze of an
// output, the corner's scale and a half float; the frame lows and the perf
// panel's texts; the panels' settings as read and a box's place; the small
// panel's parts, its shade and its straight pixels.
namespace overlay_cases {

namespace ov = gpu::overlay;
namespace od = gpu::overlay::detail;
namespace pf = gpu::overlay::perf;
namespace pl = gpu::overlay::panels;

constexpr u64 kFnv = 0xcbf2'9ce4'8422'2325ull;
void fnv(u64& h, const void* data, usize bytes) {
  const u8* p = static_cast<const u8*>(data);
  for (usize i = 0; i < bytes; ++i) h = (h ^ p[i]) * 0x0000'0100'0000'01b3ull;
}

ov::Tone a_tone(Mix& m) {
  const u32 k = m.below(9);
  if (k < 7) return ov::Tone(static_cast<ov::Tone::Kind>(k));
  const u8 r = static_cast<u8>(m.below(256));
  const u8 g = static_cast<u8>(m.below(256));
  const u8 b = static_cast<u8>(m.below(256));
  return ov::Tone::colour({r, g, b});
}

std::string a_text(Mix& m, bool wide) {
  constexpr std::array<std::string_view, 4> kWide = {"\xE4\xB8\xAD", "\xC3\xA9", "\xED\x95\x9C", "\xEF\xBD\x81"};
  const u32 n = m.below(12);
  std::string s;
  for (u32 i = 0; i < n; ++i) {
    if (wide && m.below(8) == 0) {
      s += kWide[m.below(4)];
    } else {
      s += static_cast<char>(0x20 + m.below(95));
    }
  }
  return s;
}

ov::Panel a_panel(Mix& m, bool wide) {
  ov::Panel panel;
  panel.columns = static_cast<u16>(4 + m.below(24));
  const u32 n = m.below(5);
  for (u32 i = 0; i < n; ++i) {
    ov::Row row;
    switch (m.below(10)) {
      case 0:
        row.band.kind = ov::Band::Title;
        break;
      case 1:
        row.band.kind = ov::Band::Selected;
        break;
      case 2:
        row.band.kind = ov::Band::Rule;
        break;
      case 3: {
        row.band.kind = ov::Band::Bars;
        const u32 count = m.below(40);
        for (u32 k = 0; k < count; ++k) {
          const u8 tall = static_cast<u8>(m.below(256));
          row.band.bars.emplace_back(tall, a_tone(m));
        }
        break;
      }
      case 4:
        row.band.kind = ov::Band::Head;
        break;
      case 5: {
        row.band.kind = ov::Band::Meter;
        const u32 count = m.below(5);
        for (u32 k = 0; k < count; ++k) {
          const u16 len = static_cast<u16>(m.below(30000));
          const u8 r = static_cast<u8>(m.below(256));
          const u8 g = static_cast<u8>(m.below(256));
          const u8 b = static_cast<u8>(m.below(256));
          row.band.parts.emplace_back(len, std::array<u8, 3>{r, g, b});
        }
        if (m.below(2) == 1) row.band.mark = static_cast<u16>(m.below(65536));
        row.band.thick = static_cast<u8>(1 + m.below(6));
        break;
      }
      default:
        break;
    }
    const u32 count = m.below(4);
    for (u32 k = 0; k < count; ++k) {
      ov::Span span;
      span.column = static_cast<u16>(m.below(u32{panel.columns} + 4));
      span.text = a_text(m, wide);
      span.tone = a_tone(m);
      row.spans.push_back(std::move(span));
    }
    panel.rows.push_back(std::move(row));
  }
  return panel;
}

constexpr std::array<std::pair<u32, u32>, 6> kOutputs = {{{1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}, {640, 360}, {300, 200}}};
constexpr std::array<usize, 9> kCounts = {0, 50, 99, 100, 101, 150, 250, 1000, 1001};
constexpr std::array<std::string_view, 16> kWords = {"",  "top-right", " right ", "bottom-left", "bottom-right", "top-left",
                                                     "0", "off",       "false",   " 1",          "50",           "+70",
                                                     "300", "25 ",     "x",       "-5"};

f32 part(Mix& m) { return m.below(4) == 0 ? 1.0f : static_cast<f32>(256 + m.below(3841)) / 4096.0f; }

int run(u64 n) {
  Mix m{1184};
  std::string out;
  for (u64 c = 0; c < n; ++c) {
    out = std::format("{} fit", c);
    // A panel's fit.
    {
      ov::Panel p = a_panel(m, true);
      const u16 least = static_cast<u16>(m.below(50));
      p = std::move(p).fit(least);
      out += std::format(" {}", p.columns);
      for (const ov::Row& row : p.rows)
        for (const ov::Span& s : row.spans) out += std::format(" {}", s.column);
    }
    // Its drawing.
    const ov::Panel p = a_panel(m, false);
    const auto [ow, oh] = kOutputs[m.below(6)];
    const auto [w, h] = od::size(p, od::Look::menu(1));
    const u32 s = od::scale(p, ow, oh);
    const od::Look look = m.below(2) == 0 ? od::Look::menu(std::clamp<u32>(s, 1, 2))
                                          : od::Look::corner(static_cast<f32>(4 + m.below(13)) / 8.0f);
    od::Picture pic = od::raster(p, look, false);
    u64 hash = kFnv;
    fnv(hash, pic.pixels.data(), pic.pixels.size() * 3);
    out += std::format("\n size {} {} scale {} pic {} {} {:016x}", w, h, s, pic.width, pic.height, hash);
    // Its encoding.
    constexpr std::array<od::Texel, 4> kTexels = {od::Texel::Rgba8, od::Texel::Bgra8, od::Texel::Rgb10a2,
                                                  od::Texel::Rgba16f};
    const od::Texel texel = kTexels[m.below(4)];
    const usize pitch = usize{pic.width} * od::texel_bytes(texel) + usize{8} * m.below(3);
    std::vector<u8> bytes(pitch * pic.height, 0);
    od::encode(pic, texel, bytes.data(), pitch);
    hash = kFnv;
    fnv(hash, bytes.data(), bytes.size());
    out += std::format(" enc {} {:016x}", od::texel_bytes(texel), hash);
    // Squeezed.
    {
      const f32 fx = part(m);
      const f32 fy = part(m);
      const od::Picture sq = od::squeeze(std::move(pic), fx, fy);
      hash = kFnv;
      fnv(hash, sq.pixels.data(), sq.pixels.size() * 3);
      out += std::format(" sq {} {} {:016x}", sq.width, sq.height, hash);
    }
    {
      od::Picture painted;
      painted.width = 1 + m.below(24);
      painted.height = 1 + m.below(12);
      std::vector<std::array<u8, 4>> rgba;
      for (u32 i = 0; i < painted.width * painted.height; ++i) {
        const u32 word = static_cast<u32>(m.next());
        rgba.push_back({static_cast<u8>(word), static_cast<u8>(word >> 8), static_cast<u8>(word >> 16),
                        static_cast<u8>(word >> 24)});
        painted.pixels.push_back({rgba.back()[0], rgba.back()[1], rgba.back()[2]});
      }
      painted.rgba = std::move(rgba);
      const f32 fx = part(m);
      const f32 fy = part(m);
      const od::Picture sq = od::squeeze(std::move(painted), fx, fy);
      hash = kFnv;
      fnv(hash, sq.pixels.data(), sq.pixels.size() * 3);
      fnv(hash, sq.rgba->data(), sq.rgba->size() * 4);
      out += std::format(" {} {} {:016x}", sq.width, sq.height, hash);
    }
    // The squeeze of an output, the corner's scale and a half float.
    {
      const auto [vow, voh] = kOutputs[m.below(6)];
      const f32 vw0 = static_cast<f32>(m.below(4000));
      const f32 vw = vw0 + static_cast<f32>(m.below(100)) / 100.0f;
      const f32 vh0 = static_cast<f32>(m.below(2400));
      const f32 vh = vh0 + static_cast<f32>(m.below(100)) / 100.0f;
      const auto of = od::squeeze_of(vow, voh, std::pair<f32, f32>{vw, vh});
      constexpr std::array<u32, 8> kDpi = {96, 120, 144, 168, 192, 240, 288, 48};
      constexpr std::array<u32, 6> kClient = {0, 720, 1080, 1440, 2160, 1017};
      const u32 dpi = kDpi[m.below(8)];
      const u32 client_height = kClient[m.below(6)];
      const u32 back_height = kOutputs[m.below(6)].second;
      const f32 corner = od::corner_scale_of(dpi, client_height, back_height);
      const f32 v = m.below(8) == 0 ? std::bit_cast<f32>(static_cast<u32>(m.next()))
                                    : static_cast<f32>(m.below(1u << 24)) / 16'777'216.0f;
      out += std::format("\n of {} {} corner {:08x} half {:04x}", of.first, of.second, std::bit_cast<u32>(corner),
                         od::half(v));
    }
    // The frame lows and the perf panel's texts.
    {
      const usize count = kCounts[m.below(9)];
      std::vector<f32> times;
      times.reserve(count);
      for (usize i = 0; i < count; ++i) times.push_back(static_cast<f32>(1 + m.below(5000)) / 100.0f);
      if (const auto l = pf::frame_lows(times)) {
        out += std::format(" lows {:08x} {:08x} {:08x}", std::bit_cast<u32>((*l)[0]), std::bit_cast<u32>((*l)[1]),
                           std::bit_cast<u32>((*l)[2]));
      } else {
        out += " lows -";
      }
      const f32 ms = static_cast<f32>(m.below(200'000)) / 1000.0f;
      const u64 word = m.next();
      const u64 amount = word >> (20 + m.below(40));
      out += std::format(" [{}] [{}]", pf::detail::rate_and_time(ms), pf::detail::size_text(amount));
    }
    // The panels' settings as read, and a box's place.
    {
      const std::string_view word = kWords[m.below(16)];
      const u32 bw = m.below(4200);
      const u32 bh = m.below(2400);
      const auto output = kOutputs[m.below(6)];
      const u32 margin = m.below(64);
      const bool right = m.below(2) == 1;
      const bool bottom = m.below(2) == 1;
      const auto at = pl::detail::place_at({bw, bh}, output, margin, right, bottom);
      out += std::format("\n set {} {} {} {} at {} {}", pl::detail::corner_of(word), pl::detail::opacity_of(word),
                         pl::detail::scale_of(word), pl::detail::off(word) ? 1 : 0, at.first, at.second);
    }
    // The small panel: its parts, its shade and its straight pixels.
    {
      pf::detail::Snapshot snap;
      snap.fps = static_cast<f64>(m.below(400'000)) / 1000.0;
      snap.frame_ms = snap.fps > 0.0 ? 1000.0 / snap.fps : 0.0;
      snap.low1_fps = static_cast<f64>(m.below(300'000)) / 1000.0;
      snap.generation_times = m.below(5);
      snap.screen_fps = snap.fps * static_cast<f64>(std::max<u32>(snap.generation_times, 1));
      snap.counted = m.below(2) == 1;
      const bool detail_shown = m.below(4) != 0;
      for (const auto& sp : pf::detail::small_parts(snap, detail_shown))
        out += std::format(" {}/{}/{}", sp.text, sp.weight, sp.gap);
      const u32 sw = 1 + m.below(12);
      const u32 sh = 1 + m.below(6);
      std::vector<u8> px;
      for (u32 i = 0; i < sw * sh; ++i) {
        const u32 a = m.below(256);
        // Premultiplied: no colour above its alpha.
        const u64 word = m.next();
        for (u32 k = 0; k < 3; ++k) px.push_back(static_cast<u8>(static_cast<u32>(word >> (8 * k)) % (a + 1)));
        px.push_back(static_cast<u8>(a));
      }
      const f32 strength = static_cast<f32>(m.below(130)) / 100.0f - 0.1f;
      hash = kFnv;
      const auto st = pf::detail::straight(px);
      fnv(hash, st.data(), st.size() * 4);
      pf::detail::shade(px, sw, pl::kColours[1].second, strength);
      fnv(hash, px.data(), px.size());
      out += std::format(" shade {:016x}\n", hash);
    }
    std::fputs(out.c_str(), stdout);
  }
  return 0;
}

}  // namespace overlay_cases

// `refdiff gpu-reflex <n>` (refdiff-rs src/gpu_present/reflex.rs): the
// frames' numbers from tick to present under calls in any order, the markers
// the driver is given (functions standing in for NVAPI's note them, and
// refuse every seventh frame's) and the line.
namespace reflex_cases {

namespace rx = gpu::reflex;
namespace rd = gpu::reflex::detail;

std::string g_noted;

i32 __cdecl fake_mode(void*, rd::SleepMode*) { return 0; }
i32 __cdecl fake_sleep(void*) { return 0; }
i32 __cdecl fake_marker(void*, rd::Marker* marker) {
  const u8* bytes = reinterpret_cast<const u8*>(marker);
  u64 hash = 0xcbf2'9ce4'8422'2325ull;
  // The padding is not the structure's to say: only the fields' bytes.
  for (usize i = 0; i < sizeof(rd::Marker); ++i) {
    if ((i >= 4 && i < 8) || (i >= 20 && i < 24)) continue;
    hash = (hash ^ bytes[i]) * 0x0000'0100'0000'01b3ull;
  }
  g_noted += std::format("\n mark {} {} {:016x}", ull(marker->frame), marker->kind, hash);
  return marker->frame % 7 == 3 ? 1 : 0;
}

int run(u64 n) {
  Mix m{582};
  rd::reset(rd::Api{false, nullptr, fake_mode, fake_sleep, fake_marker});
  rx::set(rx::Mode::On);
  u64 last = 0;
  rx::submit_begin();
  std::string out;
  for (u64 c = 0; c < n; ++c) {
    out = std::format("{}", c);
    for (int op = 0; op < 6; ++op) {
      switch (m.below(10)) {
        case 0:
          rx::tick_begin();
          break;
        case 1:
          rx::tick_end();
          break;
        case 2:
          rx::frame_built();
          break;
        case 3: {
          const u64 token = m.below(4) == 0 ? u64{1 + m.below(5)} : 0;
          rx::frame_posted(token);
          break;
        }
        case 4:
          rx::submit_begin();
          break;
        case 5:
          last = rx::present_begin();
          out += std::format(" b{}", last);
          break;
        case 6:
          rx::present_end(last);
          break;
        case 7:
          out += std::format(" p{}", rx::presenting());
          break;
        case 8: {
          const u64 us = m.below(2'000'000);
          const u64 longest = m.below(500'000);
          rd::set_slept(us, longest);
          const auto [sleeps, debug] = rd::lines();
          if (sleeps) g_noted += "\n " + *sleeps;
          if (debug) g_noted += "\n " + *debug;
          break;
        }
        default:
          rd::set_active(m.below(8) != 0);
          break;
      }
    }
    std::printf("%s%s\n", out.c_str(), g_noted.c_str());
    g_noted.clear();
  }
  return 0;
}

}  // namespace reflex_cases

// `refdiff gpu-ffx <n>` (refdiff-rs src/gpu_present/ffx.rs): a DXGI format as
// FidelityFX names it, what the API is told of a texture's description, the
// library's path and the text of a loaded library.
namespace ffx_cases {

namespace fx = gpu::ffx;

constexpr std::array<std::string_view, 8> kFolders = {"C:\\fsr", "C:\\fsr\\", "D:/x/fsr/", "fsr\\/", " ",
                                                      "C:\\a b\\sdk\\\\", "/", "x"};
constexpr std::array<std::string_view, 6> kNames = {"3.1.4", "4.0.2", "2.3.3", "1.0", "native", "?"};
constexpr std::array<u32, 6> kDepthFormats = {55, 40, 45, 20, 28, 10};

std::vector<std::string> names(Mix& m) {
  const u32 n = m.below(4);
  std::vector<std::string> out;
  for (u32 i = 0; i < n; ++i) out.emplace_back(kNames[m.below(6)]);
  return out;
}

bool g_is_file = false;
bool is_file(const std::string&) { return g_is_file; }

int run(u64 n) {
  Mix m{438};
  for (u64 c = 0; c < n; ++c) {
    const u32 format = m.below(132);
    const u32 dimension = m.below(6);
    const u32 of = m.below(3) == 0 ? kDepthFormats[m.below(6)] : m.below(132);
    const u32 flags = m.below(64);
    const u64 word = m.next();
    const u64 width = word >> (24 + m.below(40));
    const u32 height = m.below(16385);
    const u16 depth = m.below(3) == 0 ? u16{6} : static_cast<u16>(m.below(2049));
    const u16 mips = static_cast<u16>(m.below(16));
    const fx::ResourceDescription d = fx::detail::description_of(dimension, of, flags, width, height, depth, mips);
    const bool amd = m.below(2) == 0;
    std::optional<std::string> named;
    if (m.below(2) == 0) named = std::string(kFolders[m.below(8)]);
    std::expected<std::string, std::string> beside = std::unexpected(std::string("the executable has no folder"));
    if (m.below(8) != 0) beside = std::string(kFolders[m.below(8)]);
    g_is_file = m.below(2) == 0;
    const auto path = fx::detail::library_path(amd ? fx::Library::Amd : fx::Library::Ditto, std::move(named),
                                               std::move(beside), is_file);
    const std::vector<std::string> upscaler = names(m);
    const std::vector<std::string> framegeneration = names(m);
    std::printf("%llu %u | %u %u %u %u %u %u %u %u | %s %s | %s\n", ull(c), fx::surface_format(format), d.kind, d.format,
                d.width, d.height, d.depth, d.mip_count, d.flags, d.usage, path ? "ok" : "err",
                (path ? *path : path.error()).c_str(),
                fx::detail::loaded_text(amd ? fx::Library::Amd : fx::Library::Ditto, "P", upscaler, framegeneration)
                    .c_str());
  }
  return 0;
}

}  // namespace ffx_cases

}  // namespace

// The modes of this file; -1 where `argv[1]` is none of them.
int gpu_present_run(int argc, char** argv) {
  if (argc < 3) return -1;
  const u64 n = std::strtoull(argv[2], nullptr, 10);
  if (std::strcmp(argv[1], "gpu-mfg") == 0) return mfg_cases::run(n);
  if (std::strcmp(argv[1], "gpu-framewaits") == 0) return framewaits_cases::run(n);
  if (std::strcmp(argv[1], "gpu-planes") == 0) return planes_cases::run(n);
  if (std::strcmp(argv[1], "gpu-overlay") == 0) return overlay_cases::run(n);
  if (std::strcmp(argv[1], "gpu-reflex") == 0) return reflex_cases::run(n);
  if (std::strcmp(argv[1], "gpu-ffx") == 0) return ffx_cases::run(n);
  return -1;
}

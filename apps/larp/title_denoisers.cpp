// The title's own ray-tracing denoisers switched off in its code, so DLSS Ray Reconstruction denoises the raw
// signal: the patches of Clancy's title_denoisers (github.com/ka1qux/clancy-larp, crates/clancy-game/src/lib.rs,
// Jardiim's feat/dlss-rr 0890a68 / b5040c9, GPL-3.0-or-later), ported to Neo's C++ loader for the Neo RR project.
//
// Why: the title blurs its reflections and blends each frame with up to ~15 before Ray Reconstruction sees them.
// Where its rays alternate between two answers (recessed balcony glass: the slab above or the sky), that history
// pops, and RR takes the pop as real. Without the title's filters and history RR gets the rays as traced.
// Meant for runs with Ray Reconstruction on: without it the reflections are left noisy.
//
// LARP_NEO_TITLE_DENOISERS:
//   on (or unset)    the title's own denoisers, nothing written
//   reflections      the reflections' spatial filter off and its blur count 0
//   reflections_raw  also the reflections' temporal history: 1 frame, a camera cut every frame
//   off              also GI's temporal history: a camera cut every frame
// Separate switches (from Darner v2026.12.12.03, crates/darner-game/src/lib.rs, GPL-3.0-or-later; same build):
//   LARP_NEO_TITLE_SHADOWS=raw     the shadow mask's denoise stage not called (both masks): RR sees traced shadows
//   LARP_NEO_REFL_SSR=0            opaque reflections without screen-space tracing: every reflection is a ray
//   LARP_NEO_REFL_FULLRES=1        reflections traced on the full render grid, not half (costs GPU time)
// Every site of a group is compared with the bytes the table names before any is written; a group whose bytes
// differ (another build, another program's change) is left as it is, and said so.

#include "title_denoisers.h"

#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

#include "title.h"

namespace larp::app::title_denoisers {

namespace {

using title::say;

// Game build 1.0.2.1 (Series master), as game::hooks names it.
constexpr std::string_view kBuild = "b99f876b74d4a77f03af5f878223b27bd647b5c35a79d5decd9f716504239e93";

struct Patch {
  const char* name;
  uptr rva;
  std::span<const u8> expect;
  std::span<const u8> write;
};

// Clancy's table (rva, the bytes there, the bytes written; each pair the same length).
constexpr u8 kSpatialExpect[] = {0x0f, 0x97, 0x05, 0xdd, 0x28, 0x56, 0x05};  // seta byte [rip+0x55628dd]
constexpr u8 kSpatialWrite[] = {0xc6, 0x05, 0xdd, 0x28, 0x56, 0x05, 0x00};   // mov byte [rip+0x55628dd], 0
constexpr u8 kBlurExpect[] = {0x8b, 0x8d, 0x38, 0x01, 0x00, 0x00};            // mov ecx, [rbp+0x138]
constexpr u8 kBlurWrite[] = {0xb9, 0x00, 0x00, 0x00, 0x00, 0x90};             // mov ecx, 0; nop (keeps ZF)
constexpr u8 kHistExpect1[] = {0x8b, 0x0d, 0xd6, 0xfa, 0x5b, 0x03};           // mov ecx, [rip+...]
constexpr u8 kHistWrite1[] = {0xb9, 0x01, 0x00, 0x00, 0x00, 0x90};            // mov ecx, 1; nop
constexpr u8 kHistExpect2[] = {0x8b, 0x35, 0xc4, 0xfa, 0x5b, 0x03};           // mov esi, [rip+...]
constexpr u8 kHistWrite2[] = {0xbe, 0x01, 0x00, 0x00, 0x00, 0x90};            // mov esi, 1; nop
constexpr u8 kReflCutExpect[] = {0x0f, 0x84, 0x03, 0x01, 0x00, 0x00};         // je +0x103
constexpr u8 kReflCutWrite[] = {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00};          // 6-byte nop: the cut path always
constexpr u8 kGiCutExpect[] = {0x0f, 0x44, 0xd1};                             // cmove edx, ecx
constexpr u8 kGiCutWrite[] = {0x0f, 0x1f, 0x00};                              // 3-byte nop

// Darner's sites.
constexpr u8 kShadowCallExpect1[] = {0xe8, 0xa4, 0x22, 0x00, 0x00};  // call the shadow denoise stage
constexpr u8 kShadowCallExpect2[] = {0xe8, 0x57, 0x22, 0x00, 0x00};  // the same, second mask
constexpr u8 kCallNop[] = {0x0f, 0x1f, 0x44, 0x00, 0x00};           // 5-byte nop
constexpr u8 kSsrExpect[] = {0x0f, 0x93, 0xc0};                      // setae al
constexpr u8 kSsrWrite[] = {0xb0, 0x00, 0x90};                       // mov al, 0; nop
constexpr u8 kHalfGrid[] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};     // three u32 1s per reflection preset
constexpr u8 kFullGrid[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

constexpr Patch kShadows[] = {
    {"shadows: denoise stage not called", 0x142'8187, kShadowCallExpect1, kCallNop},
    {"shadows: denoise stage not called (second mask)", 0x142'81d4, kShadowCallExpect2, kCallNop},
};
constexpr Patch kNoSsr[] = {
    {"opaque reflections without screen-space tracing", 0x359'2879, kSsrExpect, kSsrWrite},
};
constexpr Patch kFullRes[] = {
    {"full-resolution reflection trace (preset 1)", 0x6b4'd780, kHalfGrid, kFullGrid},
    {"full-resolution reflection trace (preset 2)", 0x6b4'd880, kHalfGrid, kFullGrid},
    {"full-resolution reflection trace (preset 3)", 0x6b4'd980, kHalfGrid, kFullGrid},
};

constexpr Patch kFilters[] = {
    {"reflections: spatial filter off", 0x15e'b674, kSpatialExpect, kSpatialWrite},
    {"reflections: blur count 0", 0x1ee'd726, kBlurExpect, kBlurWrite},
};
constexpr Patch kReflectionHistory[] = {
    {"reflections: history length 1", 0x358'e470, kHistExpect1, kHistWrite1},
    {"reflections: history length 1 (second)", 0x358'e486, kHistExpect2, kHistWrite2},
    {"reflections: camera cut each frame", 0x22'af09, kReflCutExpect, kReflCutWrite},
};
constexpr Patch kGiHistory[] = {
    {"GI: camera cut each frame", 0x22'a3e9, kGiCutExpect, kGiCutWrite},
};

enum class Mode { On, Reflections, ReflectionsRaw, Off };

// Whether Ray Reconstruction is on at the start of this run: launch.ps1 / LarpNeo.exe set LARP_NEO_RR_START=off when
// settings.ini has ray_reconstruction = off. Raw reflections and shadows are the default only then
// (2026-12-13: tested clean at the towers, water and parks with RR on).
bool rr_on() {
  const auto off = [](const char* name) {
    const char* v = std::getenv(name);
    if (v == nullptr) return false;
    const std::string_view s(v);
    return s == "0" || s == "off" || s == "false" || s == "no";
  };
  // LARP_NEO_RR_START=off: the launcher saw ray_reconstruction = off at start (F10 fix, 2026-12-13);
  // LARP_NEO_RR=0: the C++ module off by hand.
  return !off("LARP_NEO_RR_START") && !off("LARP_NEO_RR");
}

Mode mode_from_env() {
  const char* v = std::getenv("LARP_NEO_TITLE_DENOISERS");
  if (v == nullptr) return rr_on() ? Mode::ReflectionsRaw : Mode::On;
  std::string s(v);
  std::erase_if(s, [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
  std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::ranges::replace(s, '-', '_');
  if (s == "reflections") return Mode::Reflections;
  if (s == "reflections_raw" || s == "raw") return Mode::ReflectionsRaw;
  if (s == "off" || s == "0" || s == "false" || s == "no") return Mode::Off;
  return Mode::On;  // "on" / "title": the title's own
}

const char* mode_name(Mode m) {
  switch (m) {
    case Mode::On: return "on";
    case Mode::Reflections: return "reflections";
    case Mode::ReflectionsRaw: return "reflections_raw";
    case Mode::Off: return "off";
  }
  return "?";
}

// The variable's value, lower case and trimmed; empty when unset.
std::string env_lower(const char* name) {
  const char* v = std::getenv(name);
  std::string s = v == nullptr ? std::string() : std::string(v);
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  s.erase(0, std::min(s.size(), s.find_first_not_of(" \t")));
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool is_one(const std::string& s) { return s == "1" || s == "on" || s == "true" || s == "yes"; }
bool is_zero(const std::string& s) { return s == "0" || s == "off" || s == "false" || s == "no"; }

bool same(uptr at, std::span<const u8> bytes) {
  return std::memcmp(reinterpret_cast<const void*>(at), bytes.data(), bytes.size()) == 0;
}

bool write_code(uptr at, std::span<const u8> bytes) {
  void* const where = reinterpret_cast<void*>(at);
  DWORD old = 0;
  if (VirtualProtect(where, bytes.size(), PAGE_EXECUTE_READWRITE, &old) == 0) return false;
  std::memcpy(where, bytes.data(), bytes.size());
  DWORD ignored = 0;
  VirtualProtect(where, bytes.size(), old, &ignored);
  FlushInstructionCache(GetCurrentProcess(), where, bytes.size());
  return true;
}

// All of a group or none: every site compared first.
bool apply(const char* group, std::span<const Patch> patches, uptr base) {
  for (const Patch& p : patches) {
    if (p.expect.size() != p.write.size() || !same(base + p.rva, p.expect)) {
      say(Level::Warn, "title-denoise  {}: title+{:#x} is not the code the table names ({}); the group is left as it is",
          group, p.rva, p.name);
      return false;
    }
  }
  for (const Patch& p : patches) {
    if (!write_code(base + p.rva, p.write)) {
      say(Level::Error, "title-denoise  {}: title+{:#x} could not be written ({})", group, p.rva, p.name);
      return false;
    }
    say(Level::Info, "title-denoise  {} at title+{:#x}", p.name, p.rva);
  }
  return true;
}

}  // namespace

void install(std::string_view blake3_hex, uptr base) {
  const Mode m = mode_from_env();
  const std::string shadows = env_lower("LARP_NEO_TITLE_SHADOWS");
  // Unset: raw with RR on (the default since 2026-12-13); "on" / "title" keeps the title's denoiser.
  const bool raw_shadows =
      shadows.empty() ? rr_on() : (shadows == "raw" || is_zero(shadows));
  const bool no_ssr = is_zero(env_lower("LARP_NEO_REFL_SSR"));
  const bool full_res = is_one(env_lower("LARP_NEO_REFL_FULLRES"));
  if (m == Mode::On && !raw_shadows && !no_ssr && !full_res) return;
  if (blake3_hex != kBuild) {
    say(Level::Warn, "title-denoise  not build 1.0.2.1; the title's denoisers and reflection setup stay as they are");
    return;
  }
  if (m != Mode::On) {
    bool ok = apply("reflection filters", kFilters, base);
    if (m == Mode::ReflectionsRaw || m == Mode::Off) ok = apply("reflection history", kReflectionHistory, base) && ok;
    if (m == Mode::Off) ok = apply("GI history", kGiHistory, base) && ok;
    say(Level::Info,
        "title-denoise  LARP_NEO_TITLE_DENOISERS={}: the title's {} {} (default with Ray Reconstruction on; "
        "LARP_NEO_TITLE_DENOISERS=on for the title's own)",
        mode_name(m),
        m == Mode::Reflections ? "reflection filters" : m == Mode::ReflectionsRaw ? "reflection filters and history"
                                                                                  : "reflection filters and history and GI history",
        ok ? "are off" : "are partly off (see above)");
  }
  if (raw_shadows && apply("shadow denoise", kShadows, base))
    say(Level::Info, "title-denoise  shadows raw: the title's shadow denoiser is off (default with RR on; LARP_NEO_TITLE_SHADOWS=on keeps it)");
  if (no_ssr && apply("reflection screen-space tracing", kNoSsr, base))
    say(Level::Info, "title-denoise  LARP_NEO_REFL_SSR=0: opaque reflections are traced rays only, no screen-space step");
  if (full_res && apply("reflection trace grid", kFullRes, base))
    say(Level::Info, "title-denoise  LARP_NEO_REFL_FULLRES=1: reflections traced at full render resolution");
}

}  // namespace larp::app::title_denoisers

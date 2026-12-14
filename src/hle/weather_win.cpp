// NeoC Dynamic Weather Engine (native C++23 port of VarIable Weather Everywhere).
// Uses callhook::hook_entry on PLAYER_PED_ID, byte-for-byte verified 1.0.2.1 sites,
// SEH-guarded game calls, Markov spell-based weather transitions, lightning flashes,
// story-mission yield, and live Ctrl+PgUp/PgDn/Home/End hotkeys.
#include "larp/hle/weather.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "larp/core/log.h"
#include "larp/loader/callhook.h"

namespace larp::hle::weather {

namespace {

constexpr std::string_view kModule = "larp_hle::weather";

// ---- Script command 64-bit hashes (1.0.2.1) ----
namespace cmd {
constexpr u64 kPlayerPedId = 0x6471'F11F'F69D'8A77ULL;
constexpr u64 kGetGameTimer = 0x582C'0998'B098'1713ULL;
constexpr u64 kGetClockHours = 0x3D4E'6E66'37D3'0DF7ULL;
constexpr u64 kGetClockMinutes = 0x47DC'2440'B1E9'DDCEULL;
constexpr u64 kGetClockDay = 0x3ABB'7F5A'20D0'2869ULL;
constexpr u64 kGetClockMonth = 0x8615'4E53'D2BB'1703ULL;
constexpr u64 kGetClockYear = 0x73B5'B745'1EC9'235DULL;
constexpr u64 kSetWeatherType = 0x01F6'A4A5'A6E8'B0E5ULL;
constexpr u64 kClearWeatherPersist = 0xECE1'B516'27A2'01A3ULL;
constexpr u64 kIsScreenFadedOut = 0x20D0'07B8'0AB8'D37FULL;
constexpr u64 kGetIsLoadingActive = 0x6F9A'64F3'8E2B'40A7ULL;
constexpr u64 kIsPlayerSwitchActive = 0xAD68'86E2'12DF'34E0ULL;
constexpr u64 kForceLightningFlash = 0xAEF0'5F7F'C962'4A4DULL;
}  // namespace cmd

// ---- Weather kinds & JOAAT hashes ----
enum class Kind : u8 {
  Clouds = 0,
  Misty,
  Fog,
  Overcast,
  DarkOvercast,
  Drizzle,
  Shower,
  Rain,
  Thunder,
  Thunderstorm,
  TropicalStorm,
  Hurricane,
  Count
};

struct WeatherInfo {
  Kind kind;
  u32 hash;
  const char* name;
  bool stormy;
  bool lightning;
  f32 weight;
};

constexpr std::array<WeatherInfo, static_cast<usize>(Kind::Count)> kWeathers = {{
    {Kind::Clouds, 0x30FD'AF5CU, "Clouds", false, false, 10.0f},
    {Kind::Misty, 0x5974'E8E5U, "Misty", false, false, 4.0f},
    {Kind::Fog, 0xD61B'DE01U, "Fog", false, false, 3.5f},
    {Kind::Overcast, 0xBB89'8D2DU, "Overcast", false, false, 15.0f},
    {Kind::DarkOvercast, 0x19D4'F1D9U, "Dark overcast", false, false, 12.0f},
    {Kind::Drizzle, 0x995C'7F44U, "Drizzle", false, false, 8.0f},
    {Kind::Shower, 0xE726'79D5U, "Shower", false, false, 10.0f},
    {Kind::Rain, 0x54A6'9840U, "Rain", true, false, 14.0f},
    {Kind::Thunder, 0xB677'829FU, "Thunder", true, true, 9.0f},
    {Kind::Thunderstorm, 0x7C1C'4A13U, "Thunderstorm", true, true, 9.0f},
    {Kind::TropicalStorm, 0x0669'5AA4U, "Tropical storm", true, true, 5.0f},
    {Kind::Hurricane, 0x320D'0951U, "Hurricane", true, true, 1.2f},
}};

constexpr u32 kHashSunny = 0x614A'1F91U;
constexpr u32 kHashClear = 0x36A8'3D84U;
constexpr u32 kMissionController = 0xB63F'E7D7U;

std::atomic<ToastFn> g_toast_hook{nullptr};

void notify_toast(std::string_view title, std::string_view detail) {
  if (const ToastFn fn = g_toast_hook.load(std::memory_order_acquire); fn != nullptr) fn(title, detail);
}

// ---- Verified 1.0.2.1 engine sites ----
struct Site {
  const char* name;
  u32 rva;
  std::span<const u8> bytes;
};

constexpr u8 kWeatherIndexBytes[] = {0x8b, 0x05, 0xbe, 0x0c, 0xe7, 0x08, 0x48, 0x85, 0xc0, 0x74, 0x1d, 0x48,
                                     0x8b, 0x15, 0xb6, 0x0c, 0xe7, 0x08, 0x45, 0x31, 0xc0, 0x42, 0x39, 0x0c};
constexpr u8 kWeatherTypesBytes[] = {0x8b, 0x15, 0x42, 0x0c, 0xe7, 0x08, 0xb8, 0xff, 0xff, 0xff, 0xff, 0x48,
                                     0x85, 0xd2, 0x74, 0x1b, 0x4c, 0x8b, 0x0d, 0x69, 0x0c, 0xe7, 0x08};
constexpr u8 kScriptThreadsBytes[] = {0x0f, 0xb7, 0x05, 0xa9, 0x19, 0x42, 0x07, 0x48, 0x85, 0xc0, 0x74, 0x27,
                                      0x48, 0x8b, 0x0d, 0x95, 0x19, 0x42, 0x07, 0x31, 0xd2, 0x4c, 0x8b, 0x04};
constexpr u8 kGameTimerPrologue[] = {0x56, 0x48, 0x83, 0xEC, 0x20};

// ---- SEH-guarded plain C helpers (no C++ destructors inside __try) ----
struct NativeCtx {
  u64* args;
  u64* ret;
  i32 argc;
  i32 retc;
};

u32 seh_read(void* dst, const void* src, usize n) noexcept {
  __try {
    std::memcpy(dst, src, n);
    return 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return GetExceptionCode();
  }
}

u32 seh_call_native(void* handler, NativeCtx* ctx) noexcept {
  __try {
    reinterpret_cast<void (*)(NativeCtx*)>(handler)(ctx);
    return 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return GetExceptionCode();
  }
}

u32 seh_call_i32_u32(void* fn, u32 arg, i32* out) noexcept {
  __try {
    *out = reinterpret_cast<i32 (*)(u32)>(fn)(arg);
    return 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return GetExceptionCode();
  }
}

template <class T>
std::optional<T> mem_read(uptr addr) noexcept {
  if (addr < 0x1'0000) return std::nullopt;
  T v{};
  if (seh_read(&v, reinterpret_cast<const void*>(addr), sizeof(T)) != 0) return std::nullopt;
  return v;
}

bool plausible_ptr(uptr p) noexcept { return p >= 0x1'0000 && p < 0x7FFF'FFFF'0000ULL && (p & 7) == 0; }

u32 rip_target(u32 site_rva, std::span<const u8> bytes, usize disp_at, usize end) noexcept {
  i32 d = 0;
  std::memcpy(&d, bytes.data() + disp_at, 4);
  return static_cast<u32>(static_cast<i64>(site_rva) + static_cast<i64>(end) + static_cast<i64>(d));
}

bool verify_site(uptr base, const Site& s) noexcept {
  std::array<u8, 32> buf{};
  if (s.bytes.size() > buf.size()) return false;
  if (seh_read(buf.data(), reinterpret_cast<const void*>(base + s.rva), s.bytes.size()) != 0) return false;
  return std::memcmp(buf.data(), s.bytes.data(), s.bytes.size()) == 0;
}

std::optional<std::string> env_text(const char* name) {
  char buf[128]{};
  const DWORD n = GetEnvironmentVariableA(name, buf, sizeof(buf));
  if (n == 0 || n >= sizeof(buf)) return std::nullopt;
  std::string s(buf, n);
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
  return s;
}

bool env_enabled() {
  const auto v = env_text("LARP_VARIABLE_WEATHER");
  if (!v) return true;  // default ON
  std::string low = *v;
  for (char& c : low)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return !(low == "0" || low == "off" || low == "false" || low == "no");
}

std::optional<Kind> parse_force_kind() {
  const auto v = env_text("LARP_WEATHER_FORCE");
  if (!v || v->empty()) return std::nullopt;
  std::string low = *v;
  for (char& c : low)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  if (low == "none" || low == "off" || low == "0") return std::nullopt;
  for (const auto& w : kWeathers) {
    std::string wn(w.name);
    for (char& c : wn)
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (wn == low) return w.kind;
  }
  return std::nullopt;
}

// ---- Native command scanner (.pdata + .text) ----
std::unordered_map<u64, uptr> scan_natives(uptr base) {
  std::unordered_map<u64, uptr> out;
  const auto lfanew = mem_read<i32>(base + 0x3C);
  if (!lfanew || *lfanew <= 0) return out;
  const uptr nt = base + static_cast<usize>(*lfanew);
  const auto sig = mem_read<u32>(nt);
  if (!sig || *sig != 0x0000'4550U) return out;
  const auto nsec = mem_read<u16>(nt + 6);
  const auto opt_sz = mem_read<u16>(nt + 20);
  const auto pd_rva = mem_read<u32>(nt + 24 + 112 + 3 * 8);
  const auto pd_len = mem_read<u32>(nt + 24 + 112 + 3 * 8 + 4);
  if (!nsec || !opt_sz || !pd_rva || !pd_len || *pd_rva == 0) return out;

  u32 t0 = 0, t1 = 0;
  const uptr sec_base = nt + 24 + *opt_sz;
  for (u16 i = 0; i < *nsec; ++i) {
    const auto name = mem_read<std::array<u8, 8>>(sec_base + usize{i} * 40);
    if (!name) continue;
    if (std::memcmp(name->data(), ".text\0", 6) == 0) {
      const auto vs = mem_read<u32>(sec_base + usize{i} * 40 + 8);
      const auto va = mem_read<u32>(sec_base + usize{i} * 40 + 12);
      if (vs && va) {
        t0 = *va;
        t1 = *va + *vs;
      }
      break;
    }
  }
  if (t1 <= t0) return out;

  const u8* const text = reinterpret_cast<const u8*>(base + t0);
  const u32 text_len = t1 - t0;
  const u8* const pdata = reinterpret_cast<const u8*>(base + *pd_rva);
  const u32 func_count = *pd_len / 12;

  std::unordered_map<u64, u32> seen;
  for (u32 i = 0; i < func_count; ++i) {
    u32 begin = 0, end = 0;
    std::memcpy(&begin, pdata + usize{i} * 12, 4);
    std::memcpy(&end, pdata + usize{i} * 12 + 4, 4);
    if (begin < t0 || end > t1 || end - begin < 0x10) continue;
    const u32 off0 = begin - t0;
    const u32 scan_len = std::min<u32>(end - begin, 0x50);
    if (off0 + scan_len > text_len) continue;
    const u8* code = text + off0;
    for (u32 o = 0; o + 4 <= scan_len; ++o) {
      if (code[o] != 0x83 || code[o + 1] != 0x79 || code[o + 2] != 0x10 || code[o + 3] != 0x00) continue;
      u32 target = 0;
      bool found_js = false;
      const u32 fn_len = end - begin;
      for (u32 k = o + 4; k < std::min<u32>(o + 16, fn_len > 5 ? fn_len - 5 : 0); ++k) {
        if (off0 + k + 6 > text_len) break;
        const u8* c = text + off0 + k;
        if (c[0] == 0x78) {
          target = static_cast<u32>(static_cast<i64>(begin) + static_cast<i64>(k) + 2 + static_cast<i8>(c[1]));
          found_js = true;
          break;
        }
        if (c[0] == 0x0F && c[1] == 0x88) {
          i32 d = 0;
          std::memcpy(&d, c + 2, 4);
          target = static_cast<u32>(static_cast<i64>(begin) + static_cast<i64>(k) + 6 + d);
          found_js = true;
          break;
        }
      }
      if (!found_js || target < t0 || target + 24 > t1) break;
      const u8* cold = text + (target - t0);
      for (u32 k = 0; k < 14; ++k) {
        if ((cold[k] == 0x48 || cold[k] == 0x49) && cold[k + 1] >= 0xB8 && cold[k + 1] <= 0xBF) {
          u64 id = 0;
          std::memcpy(&id, cold + k + 2, 8);
          const u32 cnt = ++seen[id];
          if (cnt == 1) {
            out[id] = base + begin;
          } else {
            out.erase(id);
          }
          break;
        }
      }
      break;
    }
  }
  return out;
}

// ---- Dynamic Weather Engine State ----
struct EngineState {
  std::unordered_map<u64, uptr> natives;
  uptr index_fn = 0;
  uptr types_count_at = 0;
  uptr types_table_at = 0;
  uptr threads_count_at = 0;
  uptr threads_table_at = 0;

  std::vector<Kind> available;
  std::optional<Kind> forced;
  std::mt19937_64 rng{0x9E37'79B9'7F4A'7C15ULL};

  bool enabled = true;
  bool data_ready = false;
  bool in_mission = false;
  u64 mission_ended_ms = 0;
  u64 last_data_check_ms = 0;
  u64 last_mission_check_ms = 0;
  u32 faults = 0;

  // Spell state
  bool spell_started = false;
  bool spell_fair = false;
  bool spell_storm = false;
  i64 spell_end_min = 0;
  i64 weather_end_min = 0;
  Kind current_kind = Kind::Clouds;
  bool blending = false;
  u64 blend_start_ms = 0;
  u64 blend_dur_ms = 0;
  bool holding = false;
  u64 next_lightning_ms = 0;
  std::array<bool, 4> keys_down{};

  std::optional<u64> call_u64(u64 id, std::span<const u64> args = {}) {
    const auto it = natives.find(id);
    if (it == natives.end()) return std::nullopt;
    u64 a[16]{};
    const usize n = std::min<usize>(args.size(), 16);
    for (usize i = 0; i < n; ++i) a[i] = args[i];
    u64 r[4]{};
    NativeCtx ctx{a, r, static_cast<i32>(n), 4};
    if (seh_call_native(reinterpret_cast<void*>(it->second), &ctx) != 0) {
      ++faults;
      return std::nullopt;
    }
    return r[0];
  }

  bool call_bool(u64 id) {
    const auto r = call_u64(id);
    return r && ((*r & 0xFF) != 0);
  }

  u32 call_u32(u64 id, u32 fallback = 0) {
    const auto r = call_u64(id);
    return r ? static_cast<u32>(*r) : fallback;
  }

  i32 weather_index(u32 hash) const {
    if (index_fn == 0) return -1;
    i32 idx = -1;
    if (seh_call_i32_u32(reinterpret_cast<void*>(index_fn), hash, &idx) != 0) return -1;
    return idx;
  }

  void transition_to(Kind k, f32 blend_secs) {
    const u32 h = kWeathers[static_cast<usize>(k)].hash;
    const u64 args[7] = {h, 0, 0, 1, std::bit_cast<u32>(std::max(blend_secs * 1.03f, 0.5f)), 0, 0};
    (void)call_u64(cmd::kSetWeatherType, args);
    current_kind = k;
    blending = true;
    blend_start_ms = GetTickCount64();
    blend_dur_ms = static_cast<u64>(std::max(blend_secs, 1.0f) * 1000.0f);
    holding = false;
    log_text(Level::Info, kModule,
             std::format("weather: blending to {} over {:.0f}s", kWeathers[static_cast<usize>(k)].name, blend_secs));
  }

  void hold_now(Kind k) {
    const u32 h = kWeathers[static_cast<usize>(k)].hash;
    const u64 args[7] = {h, 1, 1, 0, 0, 0, 0};
    (void)call_u64(cmd::kSetWeatherType, args);
    blending = false;
    holding = true;
  }

  void release_weather() {
    if (holding || blending) {
      (void)call_u64(cmd::kClearWeatherPersist);
      holding = false;
      blending = false;
    }
  }

  i64 clock_minutes() {
    const u32 y = call_u32(cmd::kGetClockYear, 2026);
    const u32 mo = call_u32(cmd::kGetClockMonth, 1);
    const u32 d = call_u32(cmd::kGetClockDay, 1);
    const u32 h = std::min<u32>(call_u32(cmd::kGetClockHours, 12), 23);
    const u32 mi = std::min<u32>(call_u32(cmd::kGetClockMinutes, 0), 59);
    return (static_cast<i64>(y) * 372 + static_cast<i64>(mo) * 31 + static_cast<i64>(d)) * 1440 +
           static_cast<i64>(h) * 60 + static_cast<i64>(mi);
  }

  Kind pick_weather(bool storm_only, std::optional<Kind> avoid) {
    f32 total = 0.0f;
    std::vector<std::pair<Kind, f32>> cands;
    for (const Kind k : available) {
      const auto& wi = kWeathers[static_cast<usize>(k)];
      if (storm_only && !wi.stormy) continue;
      f32 w = wi.weight;
      if (avoid && *avoid == k) w *= 0.15f;
      if (avoid) {
        const i32 dist = std::abs(static_cast<i32>(k) - static_cast<i32>(*avoid));
        if (dist <= 2) w *= 1.6f;
      }
      cands.emplace_back(k, w);
      total += w;
    }
    if (cands.empty()) return available.front();
    std::uniform_real_distribution<f32> dist(0.0f, total);
    f32 r = dist(rng);
    for (const auto& [k, w] : cands) {
      if (r <= w) return k;
      r -= w;
    }
    return cands.back().first;
  }

  void start_new_spell(i64 now_min, bool force_unsettled, bool force_storm) {
    std::uniform_int_distribution<i64> spell_h(4, 36);
    spell_started = true;
    spell_end_min = now_min + spell_h(rng) * 60;
    if (force_unsettled || force_storm) {
      spell_fair = false;
      spell_storm = force_storm || (std::uniform_int_distribution<int>(0, 99)(rng) < 35);
    } else {
      // Alternate fair (~40%) and unsettled (~60%) spells
      spell_fair = !spell_fair && (std::uniform_int_distribution<int>(0, 99)(rng) < 40);
      spell_storm = !spell_fair && (std::uniform_int_distribution<int>(0, 99)(rng) < 35);
    }
    if (spell_fair) {
      release_weather();
      log_text(Level::Info, kModule,
               std::format("weather: fair spell started ({}h)", (spell_end_min - now_min) / 60));
    } else {
      const Kind next = pick_weather(spell_storm, std::nullopt);
      std::uniform_int_distribution<i64> dur_m(90, 360);
      weather_end_min = std::min(spell_end_min, now_min + dur_m(rng));
      log_text(Level::Info, kModule,
               std::format("weather: {} spell started ({}h)", spell_storm ? "storm system" : "unsettled",
                           (spell_end_min - now_min) / 60));
      transition_to(next, 45.0f);
    }
  }

  void check_mission(u64 now_ms) {
    if (threads_count_at == 0 || threads_table_at == 0) return;
    if (last_mission_check_ms != 0 && now_ms - last_mission_check_ms < 500) return;
    last_mission_check_ms = now_ms;
    const auto n = mem_read<u16>(threads_count_at);
    const auto tbl = mem_read<uptr>(threads_table_at);
    if (!n || !tbl || !plausible_ptr(*tbl) || *n > 4096) return;
    bool active = false;
    for (u16 i = 0; i < std::min<u16>(*n, 1024); ++i) {
      const auto p = mem_read<uptr>(*tbl + usize{i} * 8);
      if (!p || !plausible_ptr(*p)) continue;
      const auto id = mem_read<u32>(*p + 840);
      const auto st = mem_read<u8>(*p + 836);
      if (!id || *id == 0 || !st || *st < 1 || *st > 3) continue;
      const auto hash = mem_read<u32>(*p + 0x2B8);
      if (hash && *hash == kMissionController) {
        active = true;
        break;
      }
    }
    if (active && !in_mission) {
      log_text(Level::Info, kModule, "weather: story mission started — handing weather back to mission");
      release_weather();
    } else if (!active && in_mission) {
      mission_ended_ms = now_ms;
      log_text(Level::Info, kModule, "weather: story mission ended — resuming dynamic weather in 20s");
    }
    in_mission = active;
  }

  void poll_hotkeys(i64 now_min) {
    DWORD pid = 0;
    const HWND fg = GetForegroundWindow();
    if (fg == nullptr || GetWindowThreadProcessId(fg, &pid) == 0 || pid != GetCurrentProcessId()) return;
    const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    if (!ctrl) {
      keys_down = {};
      return;
    }
    const int vks[4] = {VK_PRIOR, VK_NEXT, VK_HOME, VK_END};
    for (usize i = 0; i < 4; ++i) {
      const bool down = (GetAsyncKeyState(vks[i]) & 0x8000) != 0;
      const bool edge = down && !keys_down[i];
      keys_down[i] = down;
      if (!edge) continue;
      if (i == 3) {
        enabled = !enabled;
        if (!enabled) release_weather();
        log_text(Level::Info, kModule, std::format("weather: dynamic weather {}", enabled ? "ON" : "OFF"));
        notify_toast("NeoC Dynamic Weather", enabled ? "Enabled" : "Disabled");
      } else if (enabled && data_ready) {
        if (i == 0) {
          // Ctrl+PageUp: next weather now
          spell_fair = false;
          const Kind next = pick_weather(spell_storm, current_kind);
          weather_end_min = now_min + 180;
          if (spell_end_min < weather_end_min) spell_end_min = weather_end_min + 180;
          transition_to(next, 20.0f);
          notify_toast("Weather", std::string("Transitioning to ") + kWeathers[static_cast<usize>(next)].name);
        } else if (i == 1) {
          // Ctrl+PageDown: storm system now
          start_new_spell(now_min, true, true);
          notify_toast("Weather", std::string("Storm system: ") + kWeathers[static_cast<usize>(current_kind)].name);
        } else if (i == 2) {
          // Ctrl+Home: flip spell (Fair <-> Unsettled)
          const bool to_unsettled = spell_fair;
          start_new_spell(now_min, to_unsettled, false);
          notify_toast("Weather", to_unsettled ? std::string("Unsettled: ") + kWeathers[static_cast<usize>(current_kind)].name
                                               : "Fair spell (clear skies)");
        }
      }
    }
  }

  void tick() {
    if (faults >= 20) return;
    const u64 now_ms = GetTickCount64();

    if (!data_ready) {
      if (last_data_check_ms != 0 && now_ms - last_data_check_ms < 1000) return;
      last_data_check_ms = now_ms;
      if (weather_index(kHashSunny) < 0 && weather_index(kHashClear) < 0) return;
      available.clear();
      for (const auto& w : kWeathers) {
        if (weather_index(w.hash) >= 0) available.push_back(w.kind);
      }
      if (available.size() < 3) return;
      rng.seed(now_ms ^ static_cast<u64>(GetCurrentProcessId()) * 0x9E37'79B9'7F4A'7C15ULL);
      data_ready = true;
      log_text(Level::Info, kModule,
               std::format("weather: NeoC Dynamic Weather ready ({} weather types active; Ctrl+PgUp next, "
                           "Ctrl+PgDn storm, Ctrl+Home spell, Ctrl+End toggle)",
                           available.size()));
      return;
    }

    const i64 now_min = clock_minutes();
    poll_hotkeys(now_min);
    if (!enabled) return;

    // Pause during loading, fades, or character switches.
    if (call_bool(cmd::kIsScreenFadedOut) || call_bool(cmd::kGetIsLoadingActive) ||
        call_bool(cmd::kIsPlayerSwitchActive)) {
      return;
    }

    check_mission(now_ms);
    if (in_mission) return;
    if (mission_ended_ms != 0 && now_ms - mission_ended_ms < 20'000) return;

    // Lock in finished blends cleanly right before the game's timer expires.
    if (blending && now_ms - blend_start_ms >= blend_dur_ms) {
      hold_now(current_kind);
    }

    // Forced weather mode (LARP_WEATHER_FORCE=<name>)
    if (forced) {
      if (!holding && !blending) transition_to(*forced, 15.0f);
    } else {
      if (!spell_started || now_min >= spell_end_min || now_min + 1440 < spell_end_min - 48 * 60) {
        start_new_spell(now_min, false, false);
      } else if (!spell_fair && !blending && now_min >= weather_end_min) {
        const Kind next = pick_weather(spell_storm, current_kind);
        std::uniform_int_distribution<i64> dur_m(90, 360);
        weather_end_min = std::min(spell_end_min, now_min + dur_m(rng));
        transition_to(next, 45.0f);
      }
    }

    // Occasional lightning flashes during thunder/storm/hurricane.
    if (!spell_fair && kWeathers[static_cast<usize>(current_kind)].lightning) {
      if (next_lightning_ms == 0) {
        next_lightning_ms = now_ms + static_cast<u64>(std::uniform_int_distribution<int>(12'000, 35'000)(rng));
      } else if (now_ms >= next_lightning_ms) {
        (void)call_u64(cmd::kForceLightningFlash);
        next_lightning_ms = now_ms + static_cast<u64>(std::uniform_int_distribution<int>(14'000, 42'000)(rng));
      }
    } else {
      next_lightning_ms = 0;
    }
  }
};

EngineState& engine() {
  static EngineState s;
  return s;
}

std::atomic<bool> g_ticking{false};
std::atomic<u64> g_last_tick_ms{0};

void on_player_ped_id(callhook::Regs* regs) {
  if (regs == nullptr || regs->rcx < 0x1'0000) return;
  const auto argc = mem_read<i32>(regs->rcx + 0x10);
  if (!argc || *argc < 0) return;
  const u64 now = GetTickCount64();
  if (now - g_last_tick_ms.load(std::memory_order_relaxed) < 50) return;
  if (g_ticking.exchange(true, std::memory_order_acquire)) return;
  g_last_tick_ms.store(now, std::memory_order_relaxed);
  engine().tick();
  g_ticking.store(false, std::memory_order_release);
}

}  // namespace

void install(uptr image_base) {
  if (!env_enabled()) {
    log_text(Level::Info, kModule, "weather: LARP_VARIABLE_WEATHER=0, dynamic weather off");
    return;
  }
  EngineState& st = engine();
  st.forced = parse_force_kind();
  st.natives = scan_natives(image_base);
  const auto it = st.natives.find(cmd::kGetGameTimer);
  if (it == st.natives.end() || !st.natives.contains(cmd::kSetWeatherType) ||
      !st.natives.contains(cmd::kClearWeatherPersist)) {
    log_text(Level::Warn, kModule, "weather: required script commands not found; dynamic weather disabled");
    return;
  }

  const Site s_idx{"Weather_GetTypeIndexFromHash", 0x01CD'5210, kWeatherIndexBytes};
  const Site s_typ{"weather type table read", 0x01CD'5238, kWeatherTypesBytes};
  const Site s_thr{"script thread table read", 0x029D'5EB0, kScriptThreadsBytes};
  if (verify_site(image_base, s_idx)) st.index_fn = image_base + s_idx.rva;
  if (verify_site(image_base, s_typ)) {
    st.types_count_at = image_base + rip_target(s_typ.rva, s_typ.bytes, 2, 6);
    st.types_table_at = image_base + rip_target(s_typ.rva, s_typ.bytes, 19, 23);
  }
  if (verify_site(image_base, s_thr)) {
    st.threads_count_at = image_base + rip_target(s_thr.rva, s_thr.bytes, 3, 7);
    st.threads_table_at = image_base + rip_target(s_thr.rva, s_thr.bytes, 15, 19);
  }
  if (st.index_fn == 0) {
    log_text(Level::Warn, kModule, "weather: Weather_GetTypeIndexFromHash site mismatch; dynamic weather disabled");
    return;
  }

  const auto hooked = callhook::hook_entry(it->second, kGameTimerPrologue, &on_player_ped_id);
  if (!hooked) {
    log_text(Level::Warn, kModule,
             std::format("weather: failed to hook GET_GAME_TIMER ({}); dynamic weather disabled",
                         errc_text(hooked.error().code)));
    return;
  }
  log_text(Level::Info, kModule,
           std::format("weather: NeoC Dynamic Weather hooked ({} script commands bound, mission_detect={})",
                       st.natives.size(), st.threads_count_at != 0 ? "yes" : "no"));
}

void set_toast_hook(ToastFn fn) noexcept { g_toast_hook.store(fn, std::memory_order_release); }

}  // namespace larp::hle::weather

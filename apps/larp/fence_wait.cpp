// The title's fence wait (game+0x4FB0AD0 on the retail build) without its spin: upstream larp #4477
// (25234f6, ExzoTikStyle, GPL-3.0-or-later), ported to Neo's C++ hooks for the Neo RR project.
//
// The title waits for a GPU fence by spinning on its value. The detour keeps the title's own comparison
// (wrapping, the 0x0080'0000'0000'0000 bit), answers at once when the value is already reached, spins 64
// times, then sleeps on the value's address (WaitOnAddress, 1 ms at most a round; the GPU layer wakes it
// when the fence moves, rr/0327). Any call it does not recognise (a context, another compare helper,
// an unaligned or all-ones value) goes to the title's own wait. LARP_OPT_FENCE_WAIT=0 leaves the title's
// wait as it is.

#include "fence_wait.h"

#include <windows.h>

#include <atomic>
#include <cstdlib>
#include <string>
#include <string_view>

#include "larp/loader/detour.h"
#include "title.h"

#pragma comment(lib, "synchronization.lib")

namespace larp::app::fence_wait {

namespace {

using title::say;
using title::why;

// The retail build the RVAs are for (game::hooks' blake3 of the executable).
constexpr std::string_view kBuild = "b99f876b74d4a77f03af5f878223b27bd647b5c35a79d5decd9f716504239e93";
constexpr uptr kWaitRva = 0x4FB'0AD0;
constexpr uptr kDefaultCompareRva = 0x10'A330;
constexpr u8 kEntry[16] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                           0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x58};

std::atomic<uptr> g_original{0};
std::atomic<uptr> g_default_compare{0};
std::atomic<u64> g_fallbacks{0}, g_fast{0}, g_spin{0}, g_woken{0}, g_timed{0}, g_timeouts{0};

struct FenceDesc {
  uptr context;
  uptr compare;
};

using Original = void (*)(const void*, u64, const FenceDesc*, u8);
using GetAddress = u64 (*)(const void*);

bool reached(u64 observed, u64 expected) noexcept { return ((observed - expected) & 0x0080'0000'0000'0000ull) == 0; }

void fallback(const void* obj, u64 expected, const FenceDesc* desc, u8 mode) noexcept {
  g_fallbacks.fetch_add(1, std::memory_order_relaxed);
  reinterpret_cast<Original>(g_original.load(std::memory_order_acquire))(obj, expected, desc, mode);
}

void counters() {
  say(Level::Info,
      "hook: title fence wait counters fast_hits={} spin_hits={} wake_hits={} timeout_hits={} timeouts={} fallbacks={}",
      g_fast.load(std::memory_order_relaxed), g_spin.load(std::memory_order_relaxed),
      g_woken.load(std::memory_order_relaxed), g_timed.load(std::memory_order_relaxed),
      g_timeouts.load(std::memory_order_relaxed), g_fallbacks.load(std::memory_order_relaxed));
}

void wait_detour(const void* obj, u64 expected, const FenceDesc* desc, u8 mode) {
  if (obj == nullptr || desc == nullptr || desc->context != 0 ||
      desc->compare != g_default_compare.load(std::memory_order_relaxed)) {
    return fallback(obj, expected, desc, mode);
  }
  // The fence object's address method, slot 12 of its table.
  const auto* table = *static_cast<const uptr* const*>(obj);
  const u64 at = reinterpret_cast<GetAddress>(table[0x60 / sizeof(uptr)])(obj);
  if (at == 0 || (at & 7) != 0) return fallback(obj, expected, desc, mode);
  auto* value = reinterpret_cast<volatile u64*>(static_cast<uptr>(at));
  u64 observed = *value;
  if (observed == ~0ull) return fallback(obj, expected, desc, mode);
  if (reached(observed, expected)) {
    g_fast.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  for (int i = 0; i < 64; ++i) {
    YieldProcessor();
    observed = *value;
    if (observed == ~0ull) return fallback(obj, expected, desc, mode);
    if (reached(observed, expected)) {
      g_spin.fetch_add(1, std::memory_order_relaxed);
      return;
    }
  }
  for (;;) {
    u64 seen = observed;
    const bool woken = WaitOnAddress(const_cast<u64*>(value), &seen, sizeof seen, 1) != FALSE;
    observed = *value;
    if (observed == ~0ull) return fallback(obj, expected, desc, mode);
    if (reached(observed, expected)) {
      auto& hit = woken ? g_woken : g_timed;
      const u64 n = hit.fetch_add(1, std::memory_order_relaxed) + 1;
      if (n == 1 || (n >= 64 && (n & (n - 1)) == 0) || n % 4096 == 0) counters();
      return;
    }
    if (!woken) g_timeouts.fetch_add(1, std::memory_order_relaxed);
  }
}

}  // namespace

void install(std::string_view blake3_hex, uptr base) {
  if (const char* v = std::getenv("LARP_OPT_FENCE_WAIT"); v != nullptr && (std::string_view(v) == "0" ||
                                                                           std::string_view(v) == "off")) {
    say(Level::Info, "hook: title fence wait left as the title has it (LARP_OPT_FENCE_WAIT=0)");
    return;
  }
  if (blake3_hex != kBuild) {
    say(Level::Info, "hook: fence wait is unavailable for this build");
    return;
  }
  g_default_compare.store(base + kDefaultCompareRva, std::memory_order_relaxed);
  // The entry bytes are whole instructions (pushes and the stack reservation), with no rip-relative
  // operand and no branch into them, and no title code runs yet (upstream's table entry).
  if (const auto r = detour::detour(base + kWaitRva, kEntry, {}, reinterpret_cast<uptr>(&wait_detour), g_original); r) {
    say(Level::Info, "hook: installed title fence wait (upstream #4477; LARP_OPT_FENCE_WAIT=0 turns it off)");
  } else {
    say(Level::Warn, "hook: title fence wait at title+{:#x} not placed: {}", kWaitRva, why(r.error()));
  }
}

}  // namespace larp::app::fence_wait

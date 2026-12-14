// The sound threads in Windows' multimedia class for them ("Pro Audio",
// MMCSS), behind LARP_SOUND_THREADS (larp/hle/perf_switch.h; off by
// default). After upstream larp #2022, for the threads this runtime can
// name: its XMA decoder, the title's mixer thread (where it first advances
// an XMA read) and the thread that queues APU commands.
//
// Why: on a CPU whose cores are all busy the title's mixer, a few ordinary
// threads among dozens (the title puts a dozen of its own at
// THREAD_PRIORITY_HIGHEST), waits its turn for a core and hands the host its
// sound late: upstream counted 130 to 190 output gaps of 10 ms or more in
// 10 s on a 6-core PC. The class schedules its threads ahead of ordinary
// ones for the short runs a mixer makes.
//
// Not ported from #2022: its pacing-thread detection (a title thread that
// sleeps 2 ms or less 600 times while under 30% busy). And the caveat its
// review found stays true here: a thread whose priority the title sets
// after it joined keeps the class but takes that priority.
#pragma once

#include <windows.h>

#include <format>

#include "larp/core/base.h"
#include "larp/core/log.h"
#include "larp/hle/perf_switch.h"

namespace larp::hle::sound_class {

// Puts the calling thread in the class, once a thread; a no-op with the
// switch off. `who` is for the log. Returns whether the thread is in it.
inline bool join(const char* who) noexcept {
  // 0 not asked, 1 not in the class, 2 in it.
  thread_local u8 state = 0;
  if (state != 0) return state == 2;
  state = 1;
  if (!perfsw::sound_threads.on()) return false;
  using Set = HANDLE(WINAPI*)(const wchar_t*, DWORD*);
  static const Set set = [] {
    const HMODULE avrt = ::LoadLibraryExW(L"avrt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return avrt == nullptr ? Set{nullptr} : reinterpret_cast<Set>(::GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW"));
  }();
  DWORD task = 0;
  const HANDLE joined = set != nullptr ? set(L"Pro Audio", &task) : nullptr;
  if (joined != nullptr) state = 2;
  // The handle is the thread's for its life (the class ends with the thread).
  log_text(joined != nullptr ? Level::Info : Level::Warn, "larp_hle::sound",
           joined != nullptr
               ? std::format("sound threads: {} (thread {}) is in the Pro Audio class, at priority {} "
                             "(LARP_SOUND_THREADS)",
                             who, ::GetCurrentThreadId(), ::GetThreadPriority(::GetCurrentThread()))
               : std::format("sound threads: {} (thread {}) could not join the Pro Audio class (error {}); it runs "
                             "as before",
                             who, ::GetCurrentThreadId(), ::GetLastError()));
  return joined != nullptr;
}

}  // namespace larp::hle::sound_class

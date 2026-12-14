// refdiff's modes for larp-gpu's memory-management cluster (cardmem, hostmem,
// pager, finals, streamed, heapfeed, poolheap); tools/refdiff_gpu.cpp's
// gpu_run dispatches here (`gpu_mem_run`). Each mode draws its cases from a
// splitmix64 stream the Rust harness (refdiff-rs src/gpu_mem/, the file named
// at each mode) draws the same way, and prints the same lines.
#include <windows.h>

#include <array>
#include <map>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "larp/gpu/cardmem.h"
#include "larp/gpu/finals.h"
#include "larp/gpu/heapfeed.h"
#include "larp/gpu/hostmem.h"
#include "larp/gpu/pager.h"
#include "larp/gpu/poolheap.h"
#include "larp/gpu/streamed.h"
#include "larp/gpu/texheap.h"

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

// Bytes: nothing, a few steps of 256 MiB (equal ones meet), or anything
// under `most`.
u64 size(Mix& m, u64 most) {
  switch (m.below(4)) {
    case 0: return 0;
    case 1: return u64{m.below(8)} << 28;
    default: return m.next() % most;
  }
}

// `refdiff gpu-cardmem <n>` (refdiff-rs gpu_mem/cardmem.rs): the figures, the
// classes, where a heap lies, the account's sums and order, and both parts of
// the account's line.
int gpu_cardmem_cases(u64 n) {
  namespace cm = gpu::cardmem;
  namespace hm = gpu::hostmem;
  hm::set_hostmem_hooks({});
  Mix m{360};
  for (u64 c = 0; c < n; ++c) {
    const u64 system = m.below(16) == 0 ? m.next() : size(m, u64{24} << 30);
    const u64 used = size(m, (system % (u64{32} << 30)) + (u64{2} << 30));
    const u64 asked = m.below(3) == 0 ? size(m, u64{24} << 30) : 0;
    const cm::Figures f = cm::detail::figures_of(system, used, asked);
    const u64 grown = size(m, u64{2} << 30);
    const u64 bytes = size(m, u64{1} << 30);
    const u64 placed = size(m, u64{4} << 30);
    std::printf("%llu fig %llu %llu %llu %d%d%d", ull(c), ull(f.budget), ull(f.target()), ull(f.reserve()),
                cm::detail::may_grow_by(f, grown, bytes) ? 1 : 0, cm::detail::may_place_by(f, placed, bytes) ? 1 : 0,
                f.budget < cm::detail::kShareUnder ? 1 : 0);
    const i32 heap_type = static_cast<i32>(m.below(7));
    const i32 pref = static_cast<i32>(m.below(4));
    const hm::Pool pool = hm::kAll[m.below(13)];
    std::printf(" | at %llu %llu", ull(static_cast<usize>(hm::place_of(heap_type, pref))),
                ull(static_cast<usize>(cm::class_of(pool))));
    hm::Account a;
    for (auto& p : a.pools) {
      p[0] = size(m, u64{4} << 30);
      p[1] = size(m, u64{4} << 30);
    }
    a.free[0] = size(m, u64{2} << 30);
    a.free[1] = size(m, u64{2} << 30);
    a.streamed_free = size(m, u64{2} << 30);
    const u64 kept = size(m, u64{4} << 30);
    std::optional<std::array<u64, 3>> blocks;
    if (m.below(4) != 0) {
      const u64 count = m.below(200);
      const u64 all = count * gpu::texheap::kBlock + size(m, u64{1} << 30);
      blocks = std::array<u64, 3>{count, count * gpu::texheap::kBlock, all - (u64{m.below(2)} << 20)};
    }
    std::array<u64, cm::kCounts> counts{};
    for (usize i = 0; i < cm::kCounts; ++i)
      counts[i] = i == cm::kKeptDroppedBytes || i == cm::kPlacedSmallSaved ? size(m, u64{8} << 30) : m.below(5000);
    const std::optional<cm::Figures> figures = m.below(8) != 0 ? std::optional(f) : std::nullopt;
    const std::string card = cm::detail::line_text(figures, a, kept, blocks, counts);
    std::optional<hm::Groups> groups;
    if (m.below(5) != 0) {
      hm::Groups g{};
      g[0] = {system, used, m.next() % (u64{1} << 30), 0};
      g[1][0] = size(m, u64{64} << 30);
      g[1][1] = size(m, u64{8} << 30);
      groups = g;
    }
    const bool passed = m.below(4) == 0;
    std::optional<std::array<u64, 3>> wc_heap;
    if (m.below(3) != 0) {
      std::array<u64, 3> w{};
      w[0] = size(m, u64{2} << 30);
      w[1] = size(m, u64{2} << 30);
      w[2] = size(m, u64{1} << 28);
      wc_heap = w;
    }
    std::optional<hm::WcDemand> wc_demand;
    if (m.below(2) != 0) {
      hm::WcDemand d;
      d.counts[0] = size(m, u64{2} << 30);
      d.counts[1] = size(m, u64{2} << 30);
      d.counts[2] = m.below(100);
      d.counts[3] = m.below(4);
      for (f64& v : d.a_frame) {
        const f64 top = static_cast<f64>(m.below(2'000'000));
        v = top / static_cast<f64>(1 + m.below(4000));
      }
      wc_demand = d;
    }
    const u64 untagged = m.below(4) == 0 ? m.below(50) : 0;
    std::printf(" | tot %llu %llu | %s\n", ull(a.total(hm::Place::Card)), ull(a.total(hm::Place::Pc)),
                hm::detail::line_text(a, kept, groups, passed, wc_heap, wc_demand, untagged, card).c_str());
  }
  return 0;
}

void fold(u64& h, u64 v) { h = (h ^ v) * 0x0100'0000'01b3ull; }
constexpr u64 kFnv = 0xcbf2'9ce4'8422'2325ull;

// `refdiff gpu-finals <n>` (refdiff-rs gpu_mem/finals.rs): the table of final
// ranges with its bounds by class, the parts a host copy holds and the
// pager's windows.
int gpu_finals_cases(u64 n) {
  namespace fi = gpu::finals;
  namespace fd = gpu::finals::detail;
  constexpr usize kBase = 0x1'0000;
  Mix m{1630};
  for (u64 c = 0; c < n; ++c) {
    std::string out;
    char buf[160];
    fd::FinalsTable t;
    fi::Held held;
    u64 generation = 1;
    const u32 ops = 4 + m.below(14);
    for (u32 op = 0; op < ops; ++op) {
      const fi::Class cls = m.below(2) == 0 ? fi::Class::Streamed : fi::Class::WcHeap;
      const u32 what = m.below(9);
      if (what <= 3) {
        const usize start = kBase + usize{m.below(96)} * 0x800;
        const usize end = start + (1 + usize{m.below(8)}) * 0x800;
        const usize origin = kBase + usize{m.below(8)} * 0x1000;
        generation += 1;
        const auto gone = t.insert_replacing(std::make_shared<const fi::Final>(fi::Final{start, end, generation, cls, origin}));
        std::snprintf(buf, sizeof buf, " i%llu", ull(gone.size()));
        out += buf;
      } else if (what == 4) {
        const usize from = kBase + usize{m.below(104)} * 0x400;
        const usize to = from + usize{m.below(48)} * 0x400;
        const bool has = fd::has_overlapping(t.map, from, to);
        const auto gone = t.remove_overlapping(from, to);
        std::snprintf(buf, sizeof buf, " r%d%llu", has ? 1 : 0, ull(gone.size()));
        out += buf;
      } else if (what == 5) {
        const usize origin = kBase + usize{m.below(8)} * 0x1000;
        const auto gone = t.remove_origin(cls, origin);
        std::snprintf(buf, sizeof buf, " o%llu", ull(gone.size()));
        out += buf;
      } else {
        const usize from = kBase + usize{m.below(416)} * 0x100;
        const usize to = from + (1 + usize{m.below(160)}) * 0x100;
        const u32 keep = m.below(4);
        const auto finals = fd::overlapping(t.map, from, to);
        if (finals.empty()) {
          out += " f-";
          continue;
        }
        const fd::Plan p = fd::plan(held, finals, from, to);
        u64 hp = kFnv, hu = kFnv;
        for (const auto& [a, b] : p.plain) {
          fold(hp, a);
          fold(hp, b);
        }
        for (usize i = 0; i < p.upload.size(); ++i) {
          const auto& [part, f] = p.upload[i];
          const auto [a, b] = part;
          fold(hu, a);
          fold(hu, b);
          fold(hu, f->generation);
          // A copy that marks a part of what it took, some of the time.
          if (keep == 0 && i % 2 == 1) continue;
          held.mark(*f, a, keep == 1 ? a + (b - a) / 2 : b);
        }
        std::snprintf(buf, sizeof buf, " f%llu:%llx/%llu:%llx", ull(p.plain.size()), ull(hp), ull(p.upload.size()), ull(hu));
        out += buf;
      }
    }
    u64 h = kFnv;
    for (const auto& [start, f] : t.map) {
      fold(h, f->start);
      fold(h, f->end);
      fold(h, f->generation);
      fold(h, f->origin ^ static_cast<u64>(f->cls));
    }
    u64 hh = kFnv;
    for (const auto& [start, entry] : held.map) {
      fold(hh, start);
      fold(hh, entry.first);
      for (const auto& [a, b] : entry.second) {
        fold(hh, a);
        fold(hh, b);
      }
    }
    const fd::ClassBounds s = t.classes[0], w = t.classes[1];
    std::printf("%llu%s | %llu %llx s %llu %llx %llx w %llu %llx %llx held %llu %llx | parts", ull(c), out.c_str(),
                ull(t.map.size()), ull(h), ull(s.count), ull(s.min), ull(s.max), ull(w.count), ull(w.min), ull(w.max),
                ull(held.map.size()), ull(hh));
    // Parts merged in any order, and what a range lacks of them.
    std::vector<fi::Range> parts;
    const u32 merges = m.below(10);
    for (u32 i = 0; i < merges; ++i) {
      const usize a = usize{m.below(64)} * 16;
      const usize b = a + (1 + usize{m.below(8)}) * 16;
      fd::merge_interval(parts, a, b);
    }
    const usize a = usize{m.below(70)} * 16;
    const usize b = a + usize{m.below(40)} * 16;
    for (const auto& [x, y] : parts) std::printf(" %llu-%llu", ull(x), ull(y));
    std::printf(" lack %llu-%llu:", ull(a), ull(b));
    for (const auto& [x, y] : fd::missing(parts, a, b)) std::printf(" %llu-%llu", ull(x), ull(y));
    gpu::streamed::Windows win;
    win.cpu = usize{m.below(64)} * 0x1000;
    win.size = usize{m.below(32)} * 0x1000;
    win.gpu = m.below(8) == 0 ? ~usize{0} - 0xfffff : usize{m.below(64)} * 0x1000;
    // Two draws, in the Rust's order: the operands of a + are unsequenced in C++.
    const usize page = usize{m.below(100)} * 0x1000;
    const usize at = page + m.below(0x1000);
    std::printf(" | bound %llx\n", ull(win.bound(at)));
  }
  return 0;
}

// What the title keeps for its pager, and what stands in for the title's
// lock functions.
struct PagerTitle {
  int lock = 0;
  u64 used = 0;
  u64 budget = 0;
  u64 peak = 0;
  u8 starved = 0;
  u64 categories[10] = {};
};
PagerTitle g_pager_title;
usize g_pager_base = 0;
bool g_pager_busy = false;
u64 g_pager_told = 0;

void __stdcall pager_lock(usize) {}

// A chunk's size: small ones, the bounds of the shapes, blocks of a few pages.
u64 chunk_size(Mix& m) {
  switch (m.below(7)) {
    case 0: return m.below(3 * 4096);
    case 1: return 4096 * u64{m.below(17)};
    case 2: return 61440 + u64{m.below(4)};
    case 3: {
      const u64 pages = 65536 * u64{1 + m.below(5)};
      return pages - m.below(2);
    }
    case 4: return m.below(400'000);
    case 5: return 0;
    default: return 65536 + u64{m.below(2)};
  }
}

u64 few(Mix& m, u32 most) { return m.below(3) == 0 ? 0 : m.below(most); }

// `refdiff gpu-pager <n>` (refdiff-rs gpu_mem/pager.rs): the shapes'
// arithmetic, the refusals' sums and line, and the allocator over resource
// maps, on an arena reserved here; addresses are printed less its base.
int gpu_pager_cases(u64 n) {
  namespace pg = gpu::pager;
  namespace pd = gpu::pager::detail;
  constexpr usize kPage = pg::kPage;
  constexpr usize kArena = 64 * kPage;
  g_pager_base = reinterpret_cast<usize>(VirtualAlloc(nullptr, kArena, MEM_RESERVE, PAGE_NOACCESS));
  if (g_pager_base == 0) return 1;
  pg::PagerHooks hooks;
  hooks.pieces_released = [](usize address, usize len) {
    fold(g_pager_told, 1);
    fold(g_pager_told, address - g_pager_base);
    fold(g_pager_told, len);
  };
  pg::set_pager_hooks(hooks);
  pg::Title where;
  where.lock = reinterpret_cast<usize>(&g_pager_title.lock);
  where.lock_fn = where.unlock_fn = reinterpret_cast<usize>(&pager_lock);
  where.used = reinterpret_cast<usize>(&g_pager_title.used);
  where.budget = reinterpret_cast<usize>(&g_pager_title.budget);
  where.starved = reinterpret_cast<usize>(&g_pager_title.starved);
  where.peak = reinterpret_cast<usize>(&g_pager_title.peak);
  where.categories = reinterpret_cast<usize>(&g_pager_title.categories[0]);
  Mix m{1425};
  for (u64 c = 0; c < n; ++c) {
    std::string out;
    char buf[256];
    // The shapes.
    const u16 low = static_cast<u16>(m.next());
    const u16 used = static_cast<u16>(low | (m.below(4) == 0 ? 0xFF00 : 0));
    const u32 want = 1 + m.below(16);
    u64 bytes = 0;
    switch (m.below(3)) {
      case 0: bytes = m.below(1 << 20); break;
      case 1: {
        const u64 pages = u64{m.below(64)} * kPage;
        bytes = pages + m.below(2);
        break;
      }
      default: {
        const u64 v = m.next();
        bytes = v >> (16 + m.below(40));
        break;
      }
    }
    const auto [at, run] = pd::longest_free(used);
    const auto fit = pd::first_fit(used, want);
    std::snprintf(buf, sizeof buf, " shapes %04x %u+%u %u:%d %llu %llu %llu %u", used, at, run, want,
                  fit ? static_cast<int>(*fit) : -1, ull(bytes), ull(pd::order_for(bytes)), ull(pd::round64k(bytes)),
                  pd::slots_for(bytes));
    out += buf;
    const auto gib = [&]() -> u64 {
      switch (m.below(4)) {
        case 0: return 0;
        case 1: return u64{m.below(24)} << 30;
        default: return m.next() % (u64{24} << 30);
      }
    };
    const u64 asked = m.below(3) == 0 ? gib() : 0;
    const u64 process = gib();
    const u64 physical = gib();
    std::snprintf(buf, sizeof buf, " auto %llu | said", ull(pd::auto_stream_budget(asked, process, physical)));
    out += buf;
    // The refusals' sums and their line.
    pd::Refusals r;
    pd::Refusals::Clock::time_point now{};
    const u32 notes = 1 + m.below(6);
    for (u32 i = 0; i < notes; ++i) {
      const u64 steps = u64{m.below(4)} * 29'999;
      now += std::chrono::milliseconds(steps + m.below(3));
      pd::Refused refused;
      refused.budget = few(m, 40);
      refused.budget_bytes = few(m, 1 << 30);
      refused.room = few(m, 4);
      refused.room_bytes = m.below(16) == 0 ? ~u64{0} : few(m, 1 << 26);
      const bool held = r.held();
      const auto said = r.note(now, refused);
      std::snprintf(buf, sizeof buf, " %d%d", pd::must_note(refused, held) ? 1 : 0, r.held() ? 1 : 0);
      out += buf;
      if (said) {
        const u64 in_use = few(m, u32{1} << 31);
        const u64 budget = few(m, u32{1} << 31);
        out += " [" + pd::refusals_line(said->first, said->second, in_use, budget, pd::budget_from(static_cast<u8>(m.below(3)))) + "]";
      }
    }
    // The allocator over an arena of its own.
    const u32 pages = 4 + m.below(60);
    pd::reset();
    VirtualFree(reinterpret_cast<void*>(g_pager_base), kArena, MEM_DECOMMIT);
    g_pager_title = {};
    g_pager_title.budget = u64{1 + m.below(2 * pages)} * kPage;
    g_pager_told = kFnv;
    pg::install(where, [](usize from, usize len) {
      if (!g_pager_busy) return false;
      const usize first = (from - g_pager_base) / pg::kPage;
      for (usize p = first; p < first + len / pg::kPage; ++p)
        if (p % 3 == 0) return true;
      return false;
    }, std::nullopt);
    pg::open(g_pager_base, usize{pages} * kPage);
    std::vector<std::array<u8, 16 + 24 * 6>> live;
    std::snprintf(buf, sizeof buf, " | arena %u", pages);
    out += buf;
    const u32 ops = 6 + m.below(24);
    for (u32 op = 0; op < ops; ++op) {
      g_pager_busy = m.below(5) == 0;
      if (live.empty() || (live.size() < 10 && m.below(5) < 3)) {
        std::array<u8, 16 + 24 * 6> map{};
        map[0] = static_cast<u8>(m.below(4));
        map[1] = static_cast<u8>(m.below(4));
        const usize count = usize{map[0]} + map[1];
        for (usize i = 0; i < count; ++i) {
          const u64 size = chunk_size(m);
          std::memcpy(&map[16 + 24 * i + 16], &size, 8);
        }
        const bool ok = pg::alloc_map(map.data());
        out += ok ? " a1" : " a0";
        if (ok) {
          for (usize i = 0; i < count; ++i) {
            u64 to;
            std::memcpy(&to, &map[16 + 24 * i + 8], 8);
            std::snprintf(buf, sizeof buf, ",%llx", ull(to - g_pager_base));
            out += buf;
            // As the other side holds it: from an arena at 0.
          }
          u64 first;
          std::memcpy(&first, &map[8], 8);
          std::snprintf(buf, sizeof buf, "=%llx", ull(count != 0 ? first - g_pager_base : first));
          out += buf;
          live.push_back(map);
        }
      } else {
        const usize which = m.below(static_cast<u32>(live.size()));
        std::array<u8, 16 + 24 * 6> map = live[which];
        live[which] = live.back();
        live.pop_back();
        switch (m.below(8)) {
          // A page count: the last virtual chunk keeps its first slots.
          case 0:
          case 1: {
            const u16 kept = static_cast<u16>(m.below(20));
            std::memcpy(&map[2], &kept, 2);
            break;
          }
          // A release that does not match: an address moved, the processors swapped.
          case 2:
            if (map[0] + map[1] != 0) {
              static constexpr u64 kBy[3] = {4096, 65536, 100};
              u64 moved;
              std::memcpy(&moved, &map[24], 8);
              moved += kBy[m.below(3)];
              std::memcpy(&map[24], &moved, 8);
            }
            break;
          case 3: std::swap(map[0], map[1]); break;
          default: break;
        }
        pg::free_map(map.data());
        out += " f";
      }
    }
    const auto [counted, resting] = pd::counted_resting();
    std::printf("%llu%s | used %lld peak %llu starved %u counted %llu resting %llu committed %llu breaches %llu told %llx counts",
                ull(c), out.c_str(), static_cast<long long>(g_pager_title.used), ull(g_pager_title.peak),
                g_pager_title.starved, ull(counted), ull(resting), ull(pd::committed_bytes()), ull(pd::breaches()),
                ull(g_pager_told));
    const auto counts = pd::take_counts();
    for (usize i = 0; i < pd::kCounts; ++i)
      if (i != pd::kSystemNs && i != pd::kInFlightNs) std::printf(" %llu", ull(counts[i]));
    std::printf("\n");
  }
  return 0;
}

// `refdiff gpu-poolheap <n>` (refdiff-rs gpu_mem/poolheap.rs): the alias
// pool's layout: which members have pages under them, which share one, and
// where each is packed.
int gpu_poolheap_cases(u64 n) {
  namespace pd = gpu::poolheap::detail;
  constexpr usize kPage = pd::kPage;
  Mix m{490};
  for (u64 c = 0; c < n; ++c) {
    const usize base = 0x4000'0000;
    const usize from = base, to = base + 48 * kPage;
    // Members: ranges of a few pages, some past the reservation, some at one
    // address twice (the last is the member).
    std::map<usize, usize> members;
    const u32 count = m.below(14);
    for (u32 i = 0; i < count; ++i) {
      usize address = base + usize{m.below(52)} * kPage;
      address += m.below(6) == 0 ? 0x800 : 0;
      usize end = address + (1 + usize{m.below(6)}) * kPage;
      end -= m.below(4) == 0 ? 0x1000 : 0;
      members[address] = end;
    }
    // The pages that show a physical page: most addresses, few physical pages.
    const u32 physical = 3 + m.below(24);
    std::vector<gpu::poolheap::Page> pages;
    for (usize p = 0; p < 48; ++p)
      if (m.below(5) != 0) pages.push_back({base + p * kPage, {usize{m.below(physical)}, 0x77}});
    const bool one_heap = m.below(2) == 0;
    const u64 seed = m.next();
    std::vector<pd::Span> spans;
    for (auto it = members.lower_bound(from); it != members.end() && it->first < to; ++it)
      spans.push_back({it->first, it->second});
    // What the device says of the member at an address: from the case's seed.
    const pd::Packing packing =
        pd::pack(spans, pages, one_heap ? 1 : 3, [&](usize index) -> std::optional<pd::Size> {
          Mix d{seed ^ spans[index].address};
          if (d.below(9) == 0) return std::nullopt;
          u64 size = 0;
          switch (d.below(3)) {
            case 0: size = u64{1 + d.below(8)} * kPage; break;
            case 1: size = u64{1 + d.below(40)} * 4096; break;
            default: size = u64{1 + d.below(2'000'000)}; break;
          }
          const u64 alignment = u64{kPage} << d.below(3);
          const usize heap = d.below(3);
          return pd::Size{size, alignment, one_heap ? 0 : heap};
        });
    std::printf("%llu %llu of %llu", ull(c), ull(spans.size()), ull(members.size()));
    for (const pd::One& o : packing.ones)
      std::printf(" %llx@%llu+%llx", ull(spans[o.index].address - base), ull(o.heap), ull(o.offset));
    for (const auto& [bytes, alignment] : packing.heaps) std::printf(" | %llx/%llx", ull(bytes), ull(alignment));
    std::printf("\n");
  }
  return 0;
}

// `refdiff gpu-heapfeed <n>` (refdiff-rs gpu_mem/heapfeed.rs): the fed
// heap's arithmetic (outside, can_coalesce_span, cards_own's joining, lie,
// the words of both lines) and staging's arenas over upload buffers that are
// numbers.
u64 g_staging_finished = 0;
u32 g_staging_buffers = 0;

u64 fnv_text(const std::string& text) {
  u64 h = kFnv;
  for (const char ch : text) fold(h, static_cast<u8>(ch));
  return h;
}

// A length to cut: mostly small, some near the most an arena gives a piece,
// some past it.
u64 cut_len(Mix& m) {
  namespace st = gpu::staging;
  switch (m.below(8)) {
    case 0: return 0;
    case 1: return st::kArenaPieceMost - m.below(3);
    case 2: return st::kArenaPieceMost + 1 + m.below(1 << 20);
    case 3:
    case 4: return u64{1} + m.below(3 << 20);
    default: return u64{1} + m.below(5000);
  }
}

int gpu_heapfeed_cases(u64 n) {
  namespace hf = gpu::heapfeed;
  namespace hd = gpu::heapfeed::detail;
  namespace st = gpu::staging;
  using Range = std::pair<usize, usize>;
  constexpr u64 kMost = ~u64{0};
  st::StagingHooks hooks;
  hooks.host_finished = [] { return g_staging_finished; };
  // An upload buffer is its number: no object, a mapping that begins at the
  // number's 4 GiB.
  hooks.host_upload_buffer = [](u64, ID3D12Resource** buffer, u8** data) {
    *buffer = nullptr;
    *data = reinterpret_cast<u8*>(uptr{++g_staging_buffers} << 32);
    return true;
  };
  st::set_staging_hooks(hooks);
  const auto number_of = [](const u8* data) { return static_cast<u32>(reinterpret_cast<uptr>(data) >> 32); };
  Mix m{2166};
  for (u64 c = 0; c < n; ++c) {
    std::printf("%llu", ull(c));
    // outside: ranges sorted and apart, and a range over them.
    std::vector<Range> skip;
    usize cur = m.below(40);
    for (u32 i = 0, count = m.below(10); i < count; ++i) {
      const usize len = 1 + m.below(20);
      skip.emplace_back(cur, cur + len);
      cur += len + 1 + m.below(20);
    }
    const usize from = m.below(250);
    const usize to = from + m.below(200);
    const hd::OutsidePieces pieces = hd::outside(from, to, skip);
    for (usize i = 0; i < pieces.size(); ++i) std::printf(" %llu-%llu", ull(pieces[i].first), ull(pieces[i].second));
    std::printf(" (%llu spilled)", ull(pieces.spilled.size()));

    // can_coalesce_span: mostly a cut that touches the one before, sometimes not.
    const auto arena = [&]() -> std::optional<usize> {
      const u32 v = m.below(4);
      if (v == 0) return std::nullopt;
      return usize{v} - 1;
    };
    const std::optional<usize> prev_arena = arena();
    const std::optional<usize> this_arena = m.below(4) == 0 ? arena() : prev_arena;
    const bool distant = m.below(16) == 0;
    const u64 prev_offset = distant ? kMost - m.below(64) : u64{m.below(1 << 20)} * 16;
    const u64 prev_at = m.below(16) == 0 ? kMost - m.below(64) : m.next() >> 20;
    const u64 prev_len = m.below(12) == 0 ? kMost - m.below(4) : u64{1} + m.below(4096);
    const u32 prev_pieces = m.below(12) == 0 ? ~u32{0} - m.below(2) : 1 + m.below(9);
    const u64 offset = prev_offset + prev_len + (m.below(5) == 0 ? u64{m.below(3)} * 16 : 0);
    const u64 at = prev_at + prev_len + (m.below(5) == 0 ? u64{m.below(3)} * 8 : 0);
    const u64 len = m.below(12) == 0 ? kMost - m.below(4) : u64{1} + m.below(4096);
    if (const auto merged = hd::can_coalesce_span(prev_arena, prev_offset, prev_at, prev_len, prev_pieces, this_arena, offset, at, len))
      std::printf(" | %llx", ull(*merged));
    else
      std::printf(" | -");

    // cards_own: ranges in any order, some empty, some that touch or overlap.
    std::vector<Range> ranges;
    for (u32 i = 0, count = m.below(9); i < count; ++i) {
      const usize a = m.below(400);
      const usize b = a + m.below(60);
      if (m.below(8) == 0)
        ranges.emplace_back(b, a);
      else
        ranges.emplace_back(a, b);
    }
    std::printf(" |");
    for (const auto& [a, b] : hd::joined(ranges)) std::printf(" %llu-%llu", ull(a), ull(b));

    // lie: the copies of a send, each to a place of its own.
    std::vector<u64> starts;
    u64 reach = 0;
    for (u32 i = 0, count = m.below(12); i < count; ++i) {
      u64 step = 0;
      switch (m.below(4)) {
        case 0: step = 1; break;
        case 1: step = u64{1} + m.below(64); break;
        case 2: step = u64{1} + m.below(4200); break;
        default: step = u64{1} + m.below(20'000); break;
      }
      reach += step;
      starts.push_back(reach);
    }
    // Queued in another order than they lie.
    for (usize i = 0; i < starts.size(); ++i) {
      const usize j = i + m.below(static_cast<u32>(starts.size() - i));
      std::swap(starts[i], starts[j]);
    }
    struct Copy {
      u32 buffer;
      u64 offset, at, len;
    };
    std::vector<Copy> copies;
    for (usize i = 0; i < starts.size(); ++i) {
      const u64 start = starts[i];
      // Mostly as long as the way to the nearest copy after it, so that many touch.
      std::optional<u64> next;
      for (const u64 s : starts)
        if (s > start && (!next || s < *next)) next = s;
      const u32 pick = m.below(3);
      const u64 length = pick == 0 && next ? *next - start : u64{1} + m.below(6000);
      const u32 buffer = m.below(3);
      const u32 behind = m.below(2);
      const u64 piece = behind == 0 && i > 0 ? copies[i - 1].offset + copies[i - 1].len : u64{m.below(1 << 16)} * 16;
      copies.push_back({buffer, piece, start, length});
    }
    for (usize i = 0; i < copies.size(); ++i) {
      if (m.below(2) != 0) continue;
      for (const Copy& p : copies)
        if (p.at + p.len == copies[i].at) {
          copies[i].buffer = p.buffer;
          copies[i].offset = p.offset + p.len;
          break;
        }
    }
    std::vector<hf::Queued> queued;
    for (const Copy& q : copies)
      queued.push_back(hf::Queued{hf::Kept::adopt(reinterpret_cast<ID3D12Resource*>(uptr{q.buffer + 1} * 64)), q.offset,
                                  std::nullopt, q.at, q.len, 1});
    const std::array<u64, 10> lies = hd::lie(queued);
    // (The buffers are numbers: none is released.)
    for (hf::Queued& q : queued) (void)q.buffer.release();
    std::printf(" |");
    for (const u64 v : lies) std::printf(" %llu", ull(v));

    // The lines.
    const f64 frames = static_cast<f64>(1 + m.below(600)) / 2.0;
    std::array<u64, hd::kCounts> counts{};
    for (u64& v : counts) {
      switch (m.below(4)) {
        case 0: v = 0; break;
        case 1: v = m.below(1000); break;
        default: {
          const u64 bits = m.next();
          v = bits >> (20 + m.below(40));
          break;
        }
      }
    }
    const std::string line = hd::line_text(counts, frames);
    std::printf(" | %016llx", ull(fnv_text(line)));
    std::array<u64, 10> sums = lies;
    for (u64& v : sums) v *= m.below(50);
    const std::optional<std::string> lie_line = hd::lie_text(sums, frames);
    if (lie_line)
      std::printf(" %016llx", ull(fnv_text(*lie_line)));
    else
      std::printf(" -");
    // (One case in 64 with the words themselves.)
    if (c % 64 == 0) {
      std::printf(" %s", line.c_str());
      if (lie_line) std::printf(" %s", lie_line->c_str());
    }
    std::printf("\n");

    // staging: cuts, the pieces taken by submissions, submissions finishing, trims.
    st::Staging staging("refdiff", [](bool, u64) {});
    std::optional<st::Made> made;
    g_staging_finished = 0;
    g_staging_buffers = 0;
    u64 number = 1;
    u64 now = 0;
    std::vector<std::optional<usize>> waiting;
    std::printf("%llu staging", ull(c));
    for (u32 op = 0, ops = 4 + m.below(28); op < ops; ++op) {
      const u32 kind = m.below(10);
      if (kind <= 4) {
        u64 cut = cut_len(m);
        for (int tries = 0;;) {
          auto piece = staging.cut_from(cut, made);
          if (piece) {
            std::printf(" c%llx:%u+%llx", ull(cut), number_of(piece->data - piece->offset), ull(piece->offset));
            if (piece->arena)
              std::printf("@%llu", ull(*piece->arena));
            else
              std::printf("@-");
            waiting.push_back(piece->arena);
            break;
          }
          const st::Want want = piece.error();
          std::printf(" w%llx%s", ull(want.len), want.own ? "o" : "a");
          if (++tries > 3) break;
          // What was made for another range is dropped; this one's is made.
          made = want.make();
          // The range came out otherwise meanwhile, one time in four.
          if (m.below(4) == 0) cut = cut_len(m);
        }
        if (m.below(3) == 0) made.reset();
      } else if (kind <= 6) {
        // A submission takes what waits.
        const usize take = m.below(1 + static_cast<u32>(waiting.size()));
        for (usize i = 0; i < take; ++i) staging.taken(waiting[i], number);
        waiting.erase(waiting.begin(), waiting.begin() + static_cast<std::ptrdiff_t>(take));
        std::printf(" t%llu#%llu", ull(take), ull(number));
        ++number;
      } else if (kind == 7) {
        g_staging_finished = std::min(g_staging_finished + m.below(3), number);
        std::printf(" f%llu", ull(g_staging_finished));
      } else {
        now += u64{m.below(4)} * 2500;
        std::vector<u32> before;
        for (usize i = 0; i < staging.arenas(); ++i)
          before.push_back(staging.arena(i) != nullptr ? number_of(staging.arena(i)->data) : 0);
        const std::vector<st::Kept> released = staging.trim(g_staging_finished, now);
        std::printf(" r%llu:", ull(now));
        usize gone = 0;
        for (usize i = 0; i < before.size(); ++i)
          if (before[i] != 0 && staging.arena(i) == nullptr) {
            std::printf("%u,", before[i]);
            ++gone;
          }
        if (gone != released.size()) std::printf("!");
      }
    }
    std::printf(" =");
    for (usize i = 0; i < staging.arenas(); ++i) {
      const st::detail::Arena* const a = staging.arena(i);
      if (a == nullptr) {
        std::printf(" -");
        continue;
      }
      std::printf(" %u:%llx/%u/%llu", number_of(a->data), ull(a->used), a->usage.waiting, ull(a->usage.sent_in));
      if (a->usage.idle_since)
        std::printf("/%llu", ull(*a->usage.idle_since));
      else
        std::printf("/-");
    }
    if (staging.current())
      std::printf(" cur %llu\n", ull(*staging.current()));
    else
      std::printf(" cur -\n");
  }
  return 0;
}

}  // namespace

int gpu_mem_run(int argc, char** argv) {
  if (argc < 3) return -1;
  const u64 n = std::strtoull(argv[2], nullptr, 10);
  if (std::strcmp(argv[1], "gpu-cardmem") == 0) return gpu_cardmem_cases(n);
  if (std::strcmp(argv[1], "gpu-finals") == 0) return gpu_finals_cases(n);
  if (std::strcmp(argv[1], "gpu-heapfeed") == 0) return gpu_heapfeed_cases(n);
  if (std::strcmp(argv[1], "gpu-pager") == 0) return gpu_pager_cases(n);
  if (std::strcmp(argv[1], "gpu-poolheap") == 0) return gpu_poolheap_cases(n);
  return -1;
}

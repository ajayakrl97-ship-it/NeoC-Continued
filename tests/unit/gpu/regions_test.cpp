// regions.rs's own tests (the range sets, the owned index against a plain
// map, the snapshots against the slow paths, the three under threads), and
// the table itself: the alias pool's reservations, taken buffers, the heaps,
// the counts split at the reservations' borders.
#include <algorithm>
#include <atomic>
#include <barrier>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "larp/gpu/regions.h"

using namespace larp;
namespace rg = larp::gpu::regions;
namespace rd = larp::gpu::regions::detail;

#define CK(...) CHECK((__VA_ARGS__))

namespace {

constexpr usize kMax = ~usize{0};
constexpr u64 kGraphicsHeap = 0x27;
constexpr u32 kGpuExecuteRead = 0x8000;

using Ranges = std::vector<rg::Range>;
using Runs = std::vector<std::pair<u64, u64>>;

// What the index must say, from a plain map.
void check_all(const rd::OwnedIndex& idx, const rd::OwnedMap& reference) {
  static constexpr std::pair<usize, usize> kProbes[] = {
      {0x0000, 0x100}, {0x0FFF, 1},      {0x1000, 0},      {0x1000, 0x1000}, {0x1800, 0x1000}, {0x2000, 0},
      {0x2000, 0x1000}, {0x2800, 0x1000}, {0x3000, 0x1000}, {0x4000, 0x1000}, {0x4FFF, 1},      {0x5000, 0x1000},
      {0x5800, 0x0800}, {0x5800, 0x0801}, {0x6000, 0x1000}, {0x7000, 0x1000}, {0x8000, 0x1000}, {kMax - 0x10, 0x10},
      {kMax - 1, 1},    {kMax, 0},        {kMax, 1},
  };
  for (const auto& [at, len] : kProbes) {
    const usize end = rd::saturating_end(at, len > 1 ? len : 1);
    auto below = reference.upper_bound(at);
    const rd::OwnedMap::value_type* holder = below == reference.begin() ? nullptr : &*std::prev(below);
    const auto met = rd::meeting(reference, at, end);
    bool ref_touches_taken = false;
    std::vector<usize> ref_taken_meeting;
    for (const auto& r : met) {
      if (r.owner != rd::Owner::Taken) continue;
      ref_touches_taken = true;
      ref_taken_meeting.push_back(r.start);
    }
    const bool ref_owned = holder != nullptr && end <= holder->second.end;
    const bool ref_in_taken = ref_owned && holder->second.owner == rd::Owner::Taken;
    std::optional<rg::Range> ref_pool_of;
    if (holder != nullptr && holder->second.owner == rd::Owner::Pool && at < holder->second.end)
      ref_pool_of = rg::Range{holder->first, holder->second.end};
    CK(idx.owned(at, len) == ref_owned);
    CK(idx.touches_owned(at, len) == !met.empty());
    CK(idx.touches_taken(at, len) == ref_touches_taken);
    CK(idx.in_taken(at, len) == ref_in_taken);
    CK(idx.taken_meeting(at, len) == ref_taken_meeting);
    CK(idx.pool_range_of(at) == ref_pool_of);
  }
  Ranges ref_pools;
  for (const auto& [s, v] : reference)
    if (v.owner == rd::Owner::Pool) ref_pools.emplace_back(s, v.end);
  CK(idx.pool_ranges() == ref_pools);
}

// The hle layer's answer in these tests: every 64 KiB page of the range shows
// a page of its own; an empty range cannot be said now.
bool two_pages(usize from, usize to, std::vector<rg::MappedPage>& out) {
  if (from >= to) return false;
  for (usize at = from; at < to; at += 0x1'0000) out.push_back({at, {7, at >> 16}});
  return true;
}
bool no_pages(usize, usize, std::vector<rg::MappedPage>&) { return false; }

}  // namespace

TEST(gpu_regions_range_set_inline_and_overflow_contains_and_meets) {
  rd::RangeSet<2> set;
  CK(!set.contains(0x1000, 0x100));
  CK(!set.meets(0x1000, 0x100));

  CK(set.add(0x1000, 0x1000));
  // A range already covered is not added.
  CK(!set.add(0x1200, 0x400));
  CK(set.count.load() == 1);

  CK(set.contains(0x1000, 0x1000));
  CK(set.contains(0x1FFF, 0));
  CK(!set.contains(0x2000, 0));
  CK(!set.contains(0x1800, 0x1000));
  CK(set.meets(0x1800, 0x1000));
  CK(set.meets(0x0800, 0x0801));
  CK(!set.meets(0x0800, 0x0800));

  // The second slot, and a third that spills.
  CK(set.add(0x4000, 0x1000));
  CK(set.add(0x8000, 0x2000));
  CK(set.count.load() == 3);
  CK(!set.add(0x8100, 0x100));

  CK(set.contains(0x4000, 0x100));
  CK(set.contains(0x8000, 0x2000));
  CK(set.meets(0x9FFF, 0x100));
  CK(!set.meets(0xA000, 0x100));

  // Near the top of the address space the end saturates.
  CK(set.add(kMax - 0xFF, 0x100));
  CK(set.contains(kMax - 0xFF, 0xFF));
  CK(!set.contains(kMax - 0x100, 0x100));
}

TEST(gpu_regions_range_set_concurrent_publish_and_overflow_stress) {
  constexpr usize kRounds = 32;
  constexpr usize kWriters = 2;
  constexpr usize kReaders = 4;
  // More than the inline slots, so every round crosses into the overflow.
  constexpr usize kTotal = rd::kHeapInline * 3;
  constexpr usize kStride = 0x10'0000;
  constexpr usize kLen = 0x1000;

  std::atomic<u32> wrong{0};
  const auto must = [&wrong](bool ok) {
    if (!ok) wrong.fetch_add(1);
  };
  for (usize round = 0; round < kRounds; ++round) {
    rd::RangeSet<rd::kHeapInline> set;
    std::array<std::atomic<bool>, kTotal> published{};
    std::atomic<bool> done{false};
    std::atomic<usize> writers_done{0};
    std::barrier start(static_cast<std::ptrdiff_t>(kWriters + kReaders));
    std::vector<std::thread> threads;
    for (usize r = 0; r < kReaders; ++r) {
      threads.emplace_back([&, r] {
        std::array<bool, kTotal> seen{};
        start.arrive_and_wait();
        usize iter = 0;
        for (;;) {
          const bool finished = done.load(std::memory_order_acquire);
          // An address below every range catches a slot seen half written.
          must(!set.contains(0x1000, 0x100));
          must(!set.meets(0x1000, 0x100));
          for (usize k = 0; k < kTotal; ++k) {
            const usize base = (k + 1) * kStride;
            const usize gap = base + kLen + 0x1000;
            must(!set.contains(gap, 0x100));
            must(!set.meets(gap, 0x100));
            const bool was_published = published[k].load(std::memory_order_acquire);
            const bool has = set.contains(base, kLen);
            const bool touches = set.meets(base + kLen / 2, kLen);
            if (was_published) must(has && touches);
            if (seen[k]) must(has);
            if (has) {
              seen[k] = true;
              must(set.contains(base, 0));
              must(set.contains(base + kLen - 1, 0));
              must(!set.contains(base + kLen, 0));
              must(!set.meets(base - 0x100, 0x100));
            }
          }
          iter += 1;
          if (finished && iter > 2) break;
          if ((iter + r) % 8 == 0) std::this_thread::yield();
        }
        for (const bool ok : seen) must(ok);
      });
    }
    for (usize w = 0; w < kWriters; ++w) {
      threads.emplace_back([&, w] {
        start.arrive_and_wait();
        for (usize k = w; k < kTotal; k += kWriters) {
          const usize base = (k + 1) * kStride;
          must(set.add(base, kLen));
          must(!set.add(base + 0x100, 0x200));
          published[k].store(true, std::memory_order_release);
        }
        if (writers_done.fetch_add(1, std::memory_order_release) + 1 == kWriters) done.store(true, std::memory_order_release);
      });
    }
    for (auto& t : threads) t.join();

    CK(set.count.load() == kTotal);
    for (usize k = 0; k < kTotal; ++k) {
      const usize base = (k + 1) * kStride;
      CK(set.contains(base, kLen));
      CK(set.meets(base + kLen - 1, 0x100));
      CK(!set.contains(base + kLen, 1));
    }
  }
  CK(wrong.load() == 0);
}

TEST(gpu_regions_untake_clears_any_taken_when_last_buffer_released) {
  rd::reset();
  const usize base = 0x5555'0000'0000;
  CK(rg::take(base, 0x1000));
  CK(rd::any_taken());
  CK(rg::in_taken(base, 0x1000));
  CK(rg::touches_taken(base + 0x800, 0x1000));
  CK(rg::taken_now() == std::array<u64, 2>{1, 0x1000});
  CK(rg::untake(base));
  CK(!rg::in_taken(base, 0x1000));
  CK(!rg::touches_taken(base, 0x1000));
  CK(!rd::any_taken());
  CK(rg::taken_now() == std::array<u64, 2>{0, 0});
}

TEST(gpu_regions_owned_index_pool_taken_and_bounds_exactness) {
  rd::OwnedIndex idx;
  rd::OwnedMap reference;
  // 1. Nothing.
  check_all(idx, reference);

  // 2. One alias pool [0x5000, 0x8000).
  idx.table.map[0x5000] = {0x8000, rd::Owner::Pool};
  idx.table.recompute_bounds();
  idx.fast.publish(idx.table);
  reference[0x5000] = {0x8000, rd::Owner::Pool};
  check_all(idx, reference);

  // 3. One taken buffer [0x2000, 0x3000).
  CK(idx.table.insert_taken(0x2000, 0x3000));
  CK(!idx.table.insert_taken(0x2800, 0x3800));
  idx.fast.publish(idx.table);
  reference[0x2000] = {0x3000, rd::Owner::Taken};
  check_all(idx, reference);

  // 4. More taken buffers: one next to the pool, one at the top.
  for (const auto& [s, e] : {rg::Range{0x1000, 0x2000}, rg::Range{0x4000, 0x5000}, rg::Range{kMax - 0x10, kMax}}) {
    CK(idx.table.insert_taken(s, e));
    idx.fast.publish(idx.table);
    reference[s] = {e, rd::Owner::Taken};
    check_all(idx, reference);
  }

  // 5. The pool cut in the middle: two pool ranges.
  idx.table.map[0x5000] = {0x6000, rd::Owner::Pool};
  idx.table.map[0x7000] = {0x8000, rd::Owner::Pool};
  idx.table.recompute_bounds();
  idx.fast.publish(idx.table);
  reference[0x5000] = {0x6000, rd::Owner::Pool};
  reference[0x7000] = {0x8000, rd::Owner::Pool};
  check_all(idx, reference);

  // 6. Taken buffers removed lowest, highest, middle, last: the bounds follow.
  for (const usize start : {usize{0x1000}, kMax - 0x10, usize{0x2000}, usize{0x4000}}) {
    CK(idx.table.remove_taken(start).has_value());
    idx.fast.publish(idx.table);
    reference.erase(start);
    check_all(idx, reference);
  }
  // A pool's range is not removed as a taken buffer.
  CK(!idx.table.remove_taken(0x5000).has_value());
  CK(idx.table.taken_count == 0 && idx.table.taken_min == kMax && idx.table.taken_max == 0);
  check_all(idx, reference);
}

TEST(gpu_regions_owned_index_concurrent_seqlock_stress) {
  constexpr usize kReaders = 4;
  constexpr usize kIters = 2'000;
  constexpr usize kPoolBase = 0x5000'0000;
  constexpr usize kPoolEnd = 0x6000'0000;
  constexpr usize kGap = 0x3000'0000;

  rd::OwnedIndex idx;
  idx.table.map[kPoolBase] = {kPoolEnd, rd::Owner::Pool};
  idx.table.recompute_bounds();
  idx.fast.publish(idx.table);

  std::atomic<u32> wrong{0};
  const auto must = [&wrong](bool ok) {
    if (!ok) wrong.fetch_add(1);
  };
  std::atomic<bool> done{false};
  std::barrier start(static_cast<std::ptrdiff_t>(kReaders + 1));
  std::vector<std::thread> threads;
  for (usize r = 0; r < kReaders; ++r) {
    threads.emplace_back([&, r] {
      start.arrive_and_wait();
      usize n = 0;
      while (!done.load(std::memory_order_acquire) || n < 64) {
        // The pool never goes and never looks taken.
        must(idx.owned(kPoolBase + 0x1000, 0x1000));
        must(idx.touches_owned(kPoolEnd - 0x10, 0x100));
        must(idx.pool_range_of(kPoolBase + 0x2000) == rg::Range{kPoolBase, kPoolEnd});
        must(!idx.touches_taken(kPoolBase, 0x1000));
        must(!idx.in_taken(kPoolBase, 0x1000));
        // The gap between the taken buffers and the pool stays nobody's.
        must(!idx.owned(kGap, 0x1000));
        must(!idx.touches_owned(kGap, 0x1000));
        must(!idx.touches_taken(kGap, 0x1000));
        must(!idx.pool_range_of(kGap).has_value());
        const usize addr = 0x1000'0000 + ((n + r) & 31) * 0x1'0000;
        if (idx.in_taken(addr, 0x1000)) must(!idx.pool_range_of(addr).has_value());
        n += 1;
      }
    });
  }
  threads.emplace_back([&] {
    start.arrive_and_wait();
    for (usize step = 0; step < kIters; ++step) {
      const usize base = 0x1000'0000 + (step & 31) * 0x1'0000;
      const std::unique_lock guard(idx.lock);
      if (idx.table.map.contains(base))
        must(idx.table.remove_taken(base).has_value());
      else
        must(idx.table.insert_taken(base, base + 0x4000));
      idx.fast.publish(idx.table);
    }
    done.store(true, std::memory_order_release);
  });
  for (auto& t : threads) t.join();
  CK(wrong.load() == 0);
}

TEST(gpu_regions_exec_read_and_graphics_heap_snapshots_match_slow_path) {
  // 1. An execute-read reservation with nothing smaller over it, inside a
  // larger placeholder of the graphics heap.
  std::vector<rd::Region> regions;
  regions.emplace_back(usize{0x1000'0000}, usize{0x1000'0000}, 0u, kGraphicsHeap, 0x2004u);
  regions.emplace_back(usize{0x1200'0000}, usize{0x0100'0000}, 0u, kGraphicsHeap, kGpuExecuteRead | 0x404u);
  regions.emplace_back(usize{0x2000'0000}, usize{0x0400'0000}, 0u, kGraphicsHeap, 0x2004u);  // touches the first
  regions.emplace_back(usize{0x3000'0000}, usize{0x0200'0000}, 0u, kGraphicsHeap, 0x2004u);  // a run of its own
  regions.emplace_back(usize{0x4000'0000}, usize{0x0200'0000}, 0u, u64{0x183}, 0x22004u);    // not the graphics heap
  rd::RangeSnapshot<rd::kHeapInline> exec_snap;
  rd::RangeSnapshot<rd::kHeapInline> gfx_snap;
  rd::publish_exec_read(exec_snap, regions);
  rd::publish_graphics_heap(gfx_snap, regions);

  CK(exec_snap.count.load() == 1);
  CK(gfx_snap.copy_u64() == Runs{{0x1000'0000, 0x2400'0000}, {0x3000'0000, 0x3200'0000}});

  static constexpr std::pair<usize, usize> kProbes[] = {
      {0x0FFF'FFFF, 1},          {0x1000'0000, 0x100}, {0x11FF'FFFF, 2},      {0x1200'0000, 0},
      {0x1200'0000, 0x0100'0000}, {0x1200'0000, 0x0100'0001}, {0x12FF'FFFF, 0}, {0x1300'0000, 0},
      {0x1FFF'F000, 0x2000},     {0x23FF'F000, 0x2000}, {0x3000'0000, 0x0200'0000}, {0x4000'0000, 0x1000},
      {kMax, 1},
  };
  for (const auto& [at, len] : kProbes) {
    const usize end = rd::saturating_end(at, len > 1 ? len : 1);
    CK(exec_snap.contains_range(at, end, true) == std::optional<bool>(rd::in_execute_read_slow(regions, at, end)));
    Ranges gh;
    for (const auto& r : regions)
      if (r.flags == kGraphicsHeap) gh.emplace_back(r.base, r.len);
    std::sort(gh.begin(), gh.end());
    usize reached = at;
    for (const auto& [b, n] : gh)
      if (b <= reached && rd::saturating_end(b, n) > reached) reached = rd::saturating_end(b, n);
    const bool slow_gfx = reached >= end;
    const bool fast_gfx = at >= end ? true : gfx_snap.contains_range(at, end, false).value_or(!slow_gfx);
    CK(fast_gfx == slow_gfx);
  }

  // 2. A smaller reservation that is not execute-read inside it: overflow.
  regions.emplace_back(usize{0x1210'0000}, usize{0x0010'0000}, 0u, kGraphicsHeap, 0x2004u);
  rd::publish_exec_read(exec_snap, regions);
  CK(exec_snap.count.load() == kMax);
  CK(!exec_snap.contains_range(0x1200'0000, 0x1200'0100, true).has_value());

  // 3. One of the same length over it: overflow too.
  std::vector<rd::Region> equal_overlap;
  equal_overlap.emplace_back(usize{0x5000'0000}, usize{0x1000}, 0u, kGraphicsHeap, kGpuExecuteRead);
  equal_overlap.emplace_back(usize{0x5000'0800}, usize{0x1000}, 0u, kGraphicsHeap, 0x2004u);
  rd::publish_exec_read(exec_snap, equal_overlap);
  CK(exec_snap.count.load() == kMax);
  equal_overlap.pop_back();
  rd::publish_exec_read(exec_snap, equal_overlap);
  CK(exec_snap.count.load() == 1);
  CK(exec_snap.contains_range(0x5000'0000, 0x5000'1000, true) == std::optional<bool>(true));

  // 4. More runs of the graphics heap than slots: overflow.
  std::vector<rd::Region> many_gfx;
  for (usize i = 0; i <= rd::kHeapInline; ++i)
    many_gfx.emplace_back((i + 1) * usize{0x1000'0000}, usize{0x1000}, 0u, kGraphicsHeap, 0x2004u);
  rd::publish_graphics_heap(gfx_snap, many_gfx);
  CK(gfx_snap.count.load() == kMax);
  CK(!gfx_snap.contains_range(0x1000'0000, 0x1000'0100, false).has_value());
  CK(!gfx_snap.copy_u64().has_value());
}

TEST(gpu_regions_range_snapshot_concurrent_publish_never_tears) {
  constexpr usize kReaders = 4;
  rd::RangeSnapshot<4> snap;
  static constexpr rg::Range kA[] = {{0x1000, 0x2000}, {0x3000, 0x4000}};
  static constexpr rg::Range kB[] = {{0x5000, 0x6000}, {0x7000, 0x8000}, {0x9000, 0xA000}};
  const Runs runs_a{{0x1000, 0x2000}, {0x3000, 0x4000}};
  const Runs runs_b{{0x5000, 0x6000}, {0x7000, 0x8000}, {0x9000, 0xA000}};
  snap.publish(kA, 2);

  std::atomic<u32> wrong{0};
  std::atomic<bool> done{false};
  std::barrier start(static_cast<std::ptrdiff_t>(kReaders + 1));
  std::vector<std::thread> threads;
  for (usize r = 0; r < kReaders; ++r) {
    threads.emplace_back([&] {
      start.arrive_and_wait();
      while (!done.load(std::memory_order_acquire)) {
        if (const auto runs = snap.copy_u64(); runs && *runs != runs_a && *runs != runs_b) wrong.fetch_add(1);
        if (const auto hit_gap = snap.contains_range(0x2400, 0x2500, true); hit_gap && *hit_gap) wrong.fetch_add(1);
      }
    });
  }
  threads.emplace_back([&] {
    start.arrive_and_wait();
    for (usize i = 0; i < 5'000; ++i) {
      switch (i % 3) {
        case 0: snap.publish(kA, 2); break;
        case 1: snap.publish(kB, 3); break;
        default: snap.publish(nullptr, 0); break;
      }
    }
    snap.publish(kA, 2);
    done.store(true, std::memory_order_release);
  });
  for (auto& t : threads) t.join();
  CK(wrong.load() == 0);
  CK(snap.copy_u64() == runs_a);
}

// The table itself: what a reservation's labels make of it.
TEST(gpu_regions_reservations_pool_heaps_and_counts) {
  rd::reset();
  constexpr usize kPoolAt = 0x7000'0000;
  constexpr usize kPoolLen = 0x800'0000;
  // The alias pool: the GPU's from its reservation on.
  rg::reserved(kPoolAt, kPoolLen, 0x2040'2000, 0x23, 0x2404, false);
  CK(rg::told() == 1 && rg::pool_placements() == 1);
  CK(rg::owned(kPoolAt, kPoolLen) && rg::owned(kPoolAt + kPoolLen - 1, 0) && !rg::owned(kPoolAt + kPoolLen, 0));
  CK(rg::touches_owned(kPoolAt - 0x10, 0x11) && !rg::touches_owned(kPoolAt - 0x10, 0x10));
  CK(rg::pool_ranges() == Ranges{{kPoolAt, kPoolAt + kPoolLen}});
  CK(rg::pool_range_of(kPoolAt + 5) == rg::Range{kPoolAt, kPoolAt + kPoolLen});
  CK(!rg::in_wc_heap(kPoolAt, 1) && !rg::in_coherent(kPoolAt, 1) && !rg::in_committed_heap(kPoolAt, 1));
  // A reservation the title placed itself inside it changes nothing; one we
  // placed over a part of it cuts that part out.
  rg::reserved(kPoolAt + 0x10'0000, 0x10'0000, 0x1000, 0x23, 0x2004, true);
  CK(rg::owned(kPoolAt, kPoolLen));
  rg::reserved(kPoolAt + 0x10'0000, 0x10'0000, 0x1000, 0x23, 0x2004, false);
  CK(rg::pool_ranges() == Ranges{{kPoolAt, kPoolAt + 0x10'0000}, {kPoolAt + 0x20'0000, kPoolAt + kPoolLen}});
  CK(!rg::owned(kPoolAt, kPoolLen) && rg::owned(kPoolAt + 0x20'0000, 0x1000) && !rg::owned(kPoolAt + 0x10'0000, 1));
  CK(rg::pool_range_of(kPoolAt + 0x18'0000) == std::nullopt);
  // The next pool elsewhere: the earlier one's ranges are gone.
  rg::reserved(0x9000'0000, kPoolLen, 0x2040'2000, 0x23, 0x2404, false);
  CK(rg::pool_placements() == 2);
  CK(rg::pool_ranges() == Ranges{{0x9000'0000, 0x9000'0000 + kPoolLen}});
  CK(!rg::touches_owned(kPoolAt, kPoolLen));

  // The write-combined heap: committed read-write at its reservation.
  constexpr usize kWc = 0x2'0000'0000;
  CK(rg::is_wc_heap(0x2000'3000, 0x283, 0x2404) && !rg::is_wc_heap(0x2000'3000, 0x283, 0x2004));
  rg::reserved(kWc, 0x4000'0000, 0x2000'3000, 0x283, 0x2404, false);
  CK(rg::in_wc_heap(kWc, 0x4000'0000) && !rg::in_wc_heap(kWc, 0x4000'0001) && rg::meets_wc_heap(kWc - 1, 2));
  CK(!rg::meets_wc_heap(kWc - 2, 2) && rg::in_committed_heap(kWc + 0x1000, 0x1000) && !rg::in_coherent(kWc, 1));
  // A coherent heap, committed; and one only reserved.
  rg::reserved(0x3'0000'0000, 0x20'0000, 0x2000'3000, 0x183, 0x22004, false);
  rg::reserved(0x3'1000'0000, 0x20'0000, 0x2000'2000, 0x183, 0x22004, false);
  CK(rg::in_coherent(0x3'0000'0000, 0x20'0000) && rg::in_committed_heap(0x3'0000'0000, 0x20'0000));
  CK(rg::in_coherent(0x3'1000'0000, 0x20'0000) && !rg::in_committed_heap(0x3'1000'0000, 1));

  // Taken buffers of the write-combined heap.
  CK(!rg::take(kWc, 0) && !rg::take(kMax - 4, 8));
  CK(rg::take(kWc + 0x1000, 0x2000) && rg::take(kWc + 0x8000, 0x1000));
  CK(!rg::take(kWc + 0x2000, 0x10) && !rg::take(0x9000'0000 + 0x10, 0x10));
  CK(rg::taken_now() == std::array<u64, 2>{2, 0x3000});
  CK(rg::in_taken(kWc + 0x1000, 0x2000) && !rg::in_taken(kWc + 0x1000, 0x2001) && rg::touches_taken(kWc + 0x2fff, 0x100));
  CK(!rg::touches_taken(kWc + 0x3000, 0x5000) && !rg::in_taken(0x9000'0000, 1) && rg::owned(kWc + 0x8000, 0x1000));
  CK(rg::taken_meeting(kWc, 0x1'0000) == std::vector<usize>{kWc + 0x8000, kWc + 0x1000});
  // Lowest first in the line, each with the frame it was taken in.
  const std::string met = rd::taken_met(kWc, 0x1'0000);
  CK(met.starts_with("0x200001000+0x2000 taken in frame ") && met.find(", 0x200008000+0x1000 taken in frame ") != std::string::npos);
  CK(!rg::untake(kWc) && !rg::untake(0x9000'0000) && rg::untake(kWc + 0x1000) && !rg::untake(kWc + 0x1000));
  CK(rd::any_taken() && rg::untake(kWc + 0x8000) && !rd::any_taken());

  // The graphics heap: runs of reservations that touch; an execute-read
  // reservation in it.
  rg::reserved(0x1000'0000, 0x100'0000, 0x2000, kGraphicsHeap, 0x2404, false);
  rg::reserved(0x1100'0000, 0x100'0000, 0x2000, kGraphicsHeap, kGpuExecuteRead | 0x404, false);
  rg::reserved(0x1400'0000, 0x100'0000, 0x2000, kGraphicsHeap, 0x2404, false);
  CK(rg::graphics_heap() == Runs{{0x1000'0000, 0x1200'0000}, {0x1400'0000, 0x1500'0000}});
  CK(rg::in_graphics_heap(0x10ff'ff00, 0x1100'0100) && !rg::in_graphics_heap(0x11ff'ff00, 0x1200'0001));
  CK(rg::in_graphics_heap(5, 5) && rg::with_flags(kGraphicsHeap).size() == 3);
  CK(rg::in_execute_read(0x1100'0000, 0x100'0000) && !rg::in_execute_read(0x1100'0000, 0x100'0001));
  CK(!rg::in_execute_read(0x1000'0000, 1));
  // The same reservation told again takes the new labels.
  rg::reserved(0x1100'0000, 0x100'0000, 0x2000, kGraphicsHeap, 0x2404, false);
  CK(!rg::in_execute_read(0x1100'0000, 1) && rg::with_flags(kGraphicsHeap).size() == 3);

  // Counts: bytes split at the borders, the event where the range starts.
  rg::read(0x10ff'fff0, 0x1100'0010);
  rg::why(0x10ff'fff0, 0x1100'0010, rg::Why::Written);
  rg::refreshed(0x1000'0000, 0x40, 7);
  rg::compared(0x1200'0000 - 8, 16, 3);
  const auto first = rd::counts_of(0x1000'0000, 0x100'0000);
  const auto second = rd::counts_of(0x1100'0000, 0x100'0000);
  const auto outside = rd::counts_of(0, 0);
  CK(first[3] == 1 && first[4] == 0x10 && second[3] == 0 && second[4] == 0x10 && first[12] == 0x10 && second[12] == 0x10);
  CK(first[0] == 1 && first[1] == 0x40 && first[2] == 7);
  CK(second[7] == 1 && second[8] == 8 && second[9] == 3 && outside[7] == 0 && outside[8] == 8);
  // In memory the GPU owns.
  rg::kept(0x9000'0000, 0x100);
  rg::on_card(0x1000'0000, 0x9000'0000, 0x20);
  rg::into(0x9000'0000 - 0x10, 0x20);
  const auto pool = rd::counts_of(0x9000'0000, kPoolLen);
  CK(pool[16] == 1 && pool[17] == 0x100 && pool[20] == 1 && pool[21] == 0x20 && pool[22] == 0x10);

  // What went through title memory there, and stale reads by reader.
  rg::refused(rg::Refused::Copy, 0x9000'0000, 4);
  rg::refused(rg::Refused::Copy, 0x9000'0000, 4);
  CK(rg::refused_count(rg::Refused::Copy) == 2 && rg::refused_count(rg::Refused::Rects) == 0);
  rg::window_over_taken(1, 2, 3, 4);
  CK(rg::refused_count(rg::Refused::WindowPart) == 1);
  rg::ask_reaches_taken(1, 2, 3, 4);
  CK(rg::window_reads_taken() == 1);
  for (int i = 0; i < 3; ++i) rg::stale_read(0x100, 0x10);
  rg::stale_read(0x100, 0x100);
  const auto readers = rg::stale_readers();
  CK(readers.size() == 2 && readers[0].reads == 1 && readers[0].bytes == 0x100 && readers[1].reads == 3);
  CK(readers[0].at.find("regions_test.cpp:") != std::string::npos);
  CK(rg::stale() == std::array<u64, 4>{4, 0x130, 4, 0x130});
  CK(rg::stale(true)[2] == 4 && rg::stale()[2] == 0 && rg::stale()[0] == 4);

  CK(rd::words(0x23, 0x2404) == "reached by both, CPU read-write, write-combined, GPU read-write");
  CK(rd::words(0x183, 0x22004) == "reached by both, CPU read-write, GPU read-write, GPU coherent");
  CK(rd::words(0, 0x8801) == "reached by neither, CPU no access, GPU no access, GPU execute-read");

  // The pages under the pool come from the hle layer, once it says how.
  CK(!rg::pool_pages(0, 0x1'0000).has_value());
  rg::mapped_pages_from(&two_pages);
  rg::mapped_pages_from(&no_pages);  // the first one given stays
  const auto pages = rg::pool_pages(0x1'0000, 0x3'0000);
  CK(pages && *pages == std::vector<rg::MappedPage>{{0x1'0000, {7, 1}}, {0x2'0000, {7, 2}}});
  CK(!rg::pool_pages(0x3'0000, 0x1'0000).has_value());
  rg::log(1.0);
  CK(rd::counts_of(0x1000'0000, 0x100'0000)[4] == 0);
  rd::reset();
  CK(rg::told() == 0 && rg::pool_ranges().empty() && !rg::in_wc_heap(kWc, 1) && rg::graphics_heap().empty());
}

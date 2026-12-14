// finals.rs's own tests (the table of final ranges, its bounds by class under
// a seqlock, the parts a host copy holds) and streamed.rs's events over it.
#include <algorithm>
#include <atomic>
#include <barrier>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "larp/gpu/finals.h"
#include "larp/gpu/mips.h"
#include "larp/gpu/streamed.h"
#include "larp/gpu/texevents.h"

using namespace larp;
namespace fi = larp::gpu::finals;
namespace fd = larp::gpu::finals::detail;
namespace st = larp::gpu::streamed;
using fi::Class;

namespace {

fi::FinalRef make_final(Class cls, usize start, usize end, usize origin, u64 generation) {
  return std::make_shared<const fi::Final>(fi::Final{start, end, generation, cls, origin});
}

std::array<fd::ClassBounds, 2> exact_bounds(const fd::Map& map) {
  std::array<fd::ClassBounds, 2> out{};
  for (const auto& [start, f] : map) {
    fd::ClassBounds& c = out[static_cast<usize>(f->cls)];
    c.count += 1;
    c.min = std::min(c.min, f->start);
    c.max = std::max(c.max, f->end);
  }
  return out;
}

bool same(const fd::ClassBounds& a, usize count, usize min, usize max) {
  return a.count == count && a.min == min && a.max == max;
}

// The published bounds are the map's, and the lock-free answers never say no
// where the map has a range.
void bounds_exact(const fd::FinalsIndex& idx) {
  const auto snap = idx.fast.snapshot();
  REQUIRE(snap.has_value());
  const auto expected = exact_bounds(idx.table.map);
  for (usize c = 0; c < 2; ++c) CHECK(same((*snap)[c], expected[c].count, expected[c].min, expected[c].max));
  for (const auto& [start, f] : idx.table.map) {
    CHECK(idx.may_meet(f->start, f->end));
    CHECK(idx.may_meet_class(f->cls, f->start, f->end));
    CHECK(idx.may_meet(f->start, f->start + 1));
    CHECK(idx.may_meet(f->end - 1, f->end));
  }
  for (const usize probe_base : {usize{0x0800}, usize{0x1'0000}})
    for (usize slot = 0; slot < 16; ++slot) {
      const usize from = probe_base + slot * 0x4000, to = from + 0x2800;
      const auto hits = fd::overlapping(idx.table.map, from, to);
      if (hits.empty()) continue;
      CHECK(idx.may_meet(from, to));
      for (const auto& f : hits) CHECK(idx.may_meet_class(f->cls, from, to));
    }
}

}  // namespace

TEST(gpu_finals_model_based_remove_overlapping_and_bounds_match_full_recomputation) {
  fd::FinalsIndex idx;
  u64 gen = 1;
  // 1. The only range of a class, removed: its bounds are empty again.
  idx.insert_replacing(make_final(Class::WcHeap, 0x2000, 0x3000, 0x2000, gen++));
  bounds_exact(idx);
  idx.remove_overlapping(0x2000, 0x3000);
  bounds_exact(idx);
  CHECK((*idx.fast.snapshot())[1].count == 0);

  // 2. The first range, then the last of the same class.
  idx.insert_replacing(make_final(Class::Streamed, 0x1000, 0x2000, 0x1000, gen++));
  idx.insert_replacing(make_final(Class::Streamed, 0x3000, 0x4000, 0x3000, gen++));
  idx.insert_replacing(make_final(Class::Streamed, 0x5000, 0x6000, 0x5000, gen++));
  bounds_exact(idx);
  idx.remove_overlapping(0x1000, 0x2000);
  bounds_exact(idx);
  idx.remove_overlapping(0x5000, 0x6000);
  bounds_exact(idx);
  idx.remove_overlapping(0x3000, 0x4000);
  bounds_exact(idx);

  // 3. Several ranges in one removal, the first and the last of different classes.
  idx.insert_replacing(make_final(Class::WcHeap, 0x1000, 0x2000, 0x1000, gen++));
  idx.insert_replacing(make_final(Class::Streamed, 0x2000, 0x3000, 0x2000, gen++));
  idx.insert_replacing(make_final(Class::WcHeap, 0x3000, 0x4000, 0x3000, gen++));
  idx.insert_replacing(make_final(Class::Streamed, 0x4000, 0x5000, 0x4000, gen++));
  idx.insert_replacing(make_final(Class::WcHeap, 0x6000, 0x7000, 0x6000, gen++));
  idx.insert_replacing(make_final(Class::Streamed, 0x7000, 0x8000, 0x7000, gen++));
  bounds_exact(idx);
  CHECK(idx.remove_overlapping(0x1000, 0x5000).size() == 4);
  bounds_exact(idx);
  idx.insert_replacing(make_final(Class::Streamed, 0x5000, 0x6000, 0x5000, gen++));
  CHECK(idx.remove_overlapping(0x5000, 0x7000).size() == 2);
  bounds_exact(idx);
  idx.remove_overlapping(0x7000, 0x8000);
  bounds_exact(idx);

  // 4. 1,000 steps over both classes, the published bounds against the map's after each.
  u64 seed = 0xA1B2'C3D4'E5F6'0718ull;
  const auto next = [&] {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
  };
  for (usize step = 0; step < 1000; ++step) {
    const u64 op = next() % 10;
    const Class cls = (next() & 1) == 0 ? Class::Streamed : Class::WcHeap;
    if (op < 5) {
      const usize slot = next() % 64;
      const usize width = 1 + next() % 4;
      const usize start = 0x1'0000 + slot * 0x1000;
      const usize end = start + width * 0x1000;
      const usize origin = 0x1'0000 + (next() % 8) * 0x1000;
      if (step % 4 != 0 && fd::has_overlapping(idx.table.map, start, end)) continue;
      idx.insert_replacing(make_final(cls, start, end, origin, gen++));
    } else if (op < 8) {
      const usize slot = next() % 64;
      const usize width = 1 + next() % 12;
      const usize from = 0x1'0000 + slot * 0x1000;
      idx.remove_overlapping(from, from + width * 0x1000);
    } else {
      idx.remove_origin(cls, 0x1'0000 + (next() % 8) * 0x1000);
    }
    bounds_exact(idx);
  }
}

TEST(gpu_finals_index_per_class_bounds_and_inter_heap_gap_exactness) {
  fd::FinalsIndex idx;
  fd::Map reference;
  u64 gen = 1;
  const auto check = [&] {
    static constexpr std::pair<usize, usize> kProbes[] = {{0x1000, 0x1800}, {0x2000, 0x3000}, {0x2800, 0x3800},
                                                          {0x3000, 0x4000}, {0x5000, 0x6000}, {0x8000, 0x9000},
                                                          {0x8800, 0x9800}, {0xA000, 0xB000}, {0xC000, 0xD000}};
    for (const auto& [from, to] : kProbes) {
      const bool ref_any = !fd::overlapping(reference, from, to).empty();
      if (ref_any) CHECK(idx.may_meet(from, to));
      CHECK(fd::has_overlapping(idx.table.map, from, to) == ref_any);
      for (const Class cls : {Class::Streamed, Class::WcHeap}) {
        bool ref_in = false;
        for (const auto& f : fd::overlapping(reference, from, from + 1)) ref_in |= f->cls == cls;
        CHECK(idx.in_class(cls, from) == ref_in);
      }
    }
    const auto expected = exact_bounds(reference);
    for (usize c = 0; c < 2; ++c) CHECK(same(idx.table.classes[c], expected[c].count, expected[c].min, expected[c].max));
  };
  // 1. Empty.
  check();
  CHECK(!idx.may_meet(0x2000, 0x3000));
  CHECK(!idx.may_meet(0x3000, 0x3000));
  // 2. The write-combined heap's in [0x2000, 0x4000) and streamed ones in
  // [0x8000, 0xB000): the space between is refused with no lock.
  struct Row {
    Class cls;
    usize s, e, origin;
  };
  for (const Row& r : {Row{Class::WcHeap, 0x2000, 0x3000, 0x2000}, Row{Class::WcHeap, 0x3000, 0x4000, 0x2000},
                       Row{Class::Streamed, 0x8000, 0x9000, 0x8000}, Row{Class::Streamed, 0xA000, 0xB000, 0xA000}}) {
    const auto f = make_final(r.cls, r.s, r.e, r.origin, ++gen);
    CHECK(idx.insert_replacing(f).empty());
    reference[r.s] = f;
    check();
  }
  CHECK(!idx.may_meet(0x4000, 0x8000));
  CHECK(!idx.may_meet_class(Class::Streamed, 0x2000, 0x4000));
  CHECK(!idx.may_meet_class(Class::WcHeap, 0x8000, 0xB000));
  // 3. A wider streamed range in place of two.
  const auto wide = make_final(Class::Streamed, 0x8800, 0xA800, 0x8800, ++gen);
  CHECK(idx.insert_replacing(wide).size() == 2);
  reference.erase(0x8000);
  reference.erase(0xA000);
  reference[0x8800] = wide;
  check();
  // 4. Both ranges of origin 0x2000 go by their origin.
  CHECK(idx.remove_origin(Class::WcHeap, 0x2000).size() == 2);
  reference.erase(0x2000);
  reference.erase(0x3000);
  check();
  CHECK(!idx.may_meet_class(Class::WcHeap, 0x2000, 0x4000));
  // 5. The streamed class emptied.
  CHECK(idx.remove_overlapping(0x8000, 0xB000).size() == 1);
  reference.erase(0x8800);
  check();
  CHECK(!idx.may_meet(0, ~usize{0}));
}

TEST(gpu_finals_merge_interval_matches_sort_and_coalesce_reference) {
  const auto ref_merge = [](std::vector<fi::Range>& parts, usize a, usize b) {
    parts.emplace_back(a, b);
    std::sort(parts.begin(), parts.end());
    std::vector<fi::Range> joined;
    for (const auto& [x, y] : parts) {
      if (!joined.empty() && x <= joined.back().second)
        joined.back().second = std::max(joined.back().second, y);
      else
        joined.emplace_back(x, y);
    }
    parts = joined;
  };
  u32 rng = 0x51a7'3c91u;
  const auto next = [&] {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return static_cast<usize>(rng);
  };
  for (int round = 0; round < 100; ++round) {
    std::vector<fi::Range> fast, slow;
    for (int i = 0; i < 40; ++i) {
      const usize a = (next() % 64) * 16;
      const usize b = a + (1 + next() % 8) * 16;
      fd::merge_interval(fast, a, b);
      ref_merge(slow, a, b);
      CHECK(fast == slow);
    }
  }
  // What a range lacks of the parts.
  const std::vector<fi::Range> parts = {{16, 32}, {48, 64}};
  CHECK((fd::missing(parts, 0, 80) == std::vector<fi::Range>{{0, 16}, {32, 48}, {64, 80}}));
  CHECK(fd::missing(parts, 20, 30).empty());
  CHECK((fd::missing(parts, 20, 50) == std::vector<fi::Range>{{32, 48}}));
  CHECK((fd::missing({}, 5, 9) == std::vector<fi::Range>{{5, 9}}));
}

TEST(gpu_finals_index_concurrent_seqlock_stress) {
  constexpr usize kReaders = 4, kIters = 2000;
  fd::FinalsIndex idx;
  idx.insert_replacing(make_final(Class::WcHeap, 0x1000'0000, 0x1010'0000, 0x1000'0000, 1));
  idx.insert_replacing(make_final(Class::Streamed, 0x8000'0000, 0x8010'0000, 0x8000'0000, 2));
  std::atomic<bool> done{false};
  std::atomic<usize> expanding_published{0};
  std::atomic<usize> wrong{0};
  std::barrier start(kReaders + 1);
  {
    std::vector<std::jthread> threads;
    for (usize r = 0; r < kReaders; ++r)
      threads.emplace_back([&, r] {
        start.arrive_and_wait();
        usize n = 0;
        while (!done.load(std::memory_order_acquire) || n < 64) {
          // The lasting ranges of both classes stay seen, the space between clear.
          if (!idx.in_class(Class::WcHeap, 0x1000'1000) || !idx.in_class(Class::Streamed, 0x8000'1000) ||
              idx.in_class(Class::Streamed, 0x1000'1000) || idx.in_class(Class::WcHeap, 0x7000'0000) ||
              idx.in_class(Class::Streamed, 0x7000'0000))
            wrong.fetch_add(1);
          // A range put in beyond the bounds published before is never refused.
          if (const usize k = expanding_published.load(std::memory_order_acquire); k > 0) {
            const usize latest = 0x5000'0000 + (k - 1) * 0x2000;
            if (!idx.may_meet(latest, latest + 0x1000) || !idx.may_meet_class(Class::WcHeap, latest, latest + 0x1000))
              wrong.fetch_add(1);
          }
          (void)idx.may_meet(0x2000'0000 + ((n + r) & 31) * 0x1'0000, 0x2000'1000 + ((n + r) & 31) * 0x1'0000);
          n += 1;
        }
      });
    threads.emplace_back([&] {
      start.arrive_and_wait();
      for (usize step = 0; step < kIters; ++step) {
        if (step % 4 == 0) {
          const usize k = step / 4;
          const usize base = 0x5000'0000 + k * 0x2000;
          idx.insert_replacing(make_final(Class::WcHeap, base, base + 0x1000, base, 10'000 + k));
          expanding_published.store(k + 1, std::memory_order_release);
        }
        const usize base = 0x2000'0000 + (step & 31) * 0x1'0000;
        if (idx.remove_overlapping(base, base + 0x4000).empty())
          idx.insert_replacing(make_final(Class::WcHeap, base, base + 0x4000, base, 10 + step));
      }
      done.store(true, std::memory_order_release);
    });
  }
  CHECK(wrong.load() == 0);
}

TEST(gpu_finals_remove_origin_handles_adjacent_origins_and_classes) {
  fd::FinalsIndex idx;
  idx.insert_replacing(make_final(Class::Streamed, 0x1000, 0x2000, 0x1000, 1));
  idx.insert_replacing(make_final(Class::WcHeap, 0x2000, 0x3000, 0x2000, 2));
  idx.insert_replacing(make_final(Class::WcHeap, 0x3000, 0x4000, 0x2000, 3));
  idx.insert_replacing(make_final(Class::WcHeap, 0x4000, 0x5000, 0x2000, 4));
  idx.insert_replacing(make_final(Class::WcHeap, 0x5000, 0x6000, 0x5000, 5));
  idx.insert_replacing(make_final(Class::Streamed, 0x6000, 0x7000, 0x6000, 6));
  // The other class at origin 0x2000, and origins there are none of: nothing.
  CHECK(idx.remove_origin(Class::Streamed, 0x2000).empty());
  CHECK(idx.remove_origin(Class::WcHeap, 0x0800).empty());
  CHECK(idx.remove_origin(Class::WcHeap, 0x9000).empty());
  // The three of (WcHeap, 0x2000) go; their neighbours stay.
  CHECK(idx.remove_origin(Class::WcHeap, 0x2000).size() == 3);
  auto snap = *idx.fast.snapshot();
  CHECK(same(snap[1], 1, 0x5000, 0x6000));
  CHECK(same(snap[0], 2, 0x1000, 0x7000));
  CHECK(!idx.may_meet_class(Class::WcHeap, 0x2000, 0x5000));
  CHECK(idx.may_meet_class(Class::WcHeap, 0x5000, 0x6000));
  CHECK(idx.remove_origin(Class::WcHeap, 0x5000).size() == 1);
  snap = *idx.fast.snapshot();
  CHECK(same(snap[1], 0, ~usize{0}, 0));
  CHECK(same(snap[0], 2, 0x1000, 0x7000));
}

// The module's own table: ranges made, replaced and ended, and a host copy
// brought up to date once per generation.
TEST(gpu_finals_a_copy_takes_a_final_range_once_per_generation) {
  constexpr usize kAt = usize{0x7a10} << 32;
  CHECK(!fi::touches(kAt, kAt + 0x10000));
  const u64 g1 = fi::make(Class::WcHeap, kAt + 0x1000, kAt + 0x3000, kAt + 0x1000, "a test");
  CHECK(fi::touches(kAt, kAt + 0x10000) && fi::in_class(Class::WcHeap, kAt + 0x1000));
  CHECK(!fi::in_class(Class::Streamed, kAt + 0x1000) && !fi::in_class(Class::WcHeap, kAt + 0x3000));
  fi::Held held;
  std::vector<fi::Range> copies;
  const auto copy = [&](usize a, usize b) {
    copies.emplace_back(a, b);
    return b - a;
  };
  auto r = fi::refresh(held, kAt, kAt + 0x4000, fi::Path::Refresh, copy);
  REQUIRE(r.has_value());
  CHECK((r->first == std::vector<fi::Range>{{kAt, kAt + 0x1000}, {kAt + 0x3000, kAt + 0x4000}}) && r->second == 0x2000);
  CHECK((copies == std::vector<fi::Range>{{kAt + 0x1000, kAt + 0x3000}}));
  // Again: held, nothing copied.
  copies.clear();
  r = fi::refresh(held, kAt + 0x1800, kAt + 0x2800, fi::Path::BySize, copy);
  REQUIRE(r.has_value());
  CHECK(r->first.empty() && r->second == 0 && copies.empty());
  // A new event over a part of it: a new generation, copied again; the old
  // range is gone whole.
  const u64 g2 = fi::make(Class::WcHeap, kAt + 0x2000, kAt + 0x2800, kAt + 0x1000, "a test");
  CHECK(g2 > g1);
  r = fi::refresh(held, kAt, kAt + 0x4000, fi::Path::Refresh, copy);
  REQUIRE(r.has_value());
  CHECK((copies == std::vector<fi::Range>{{kAt + 0x2000, kAt + 0x2800}}));
  CHECK((r->first == std::vector<fi::Range>{{kAt, kAt + 0x2000}, {kAt + 0x2800, kAt + 0x4000}}));
  CHECK(held.map.size() == 1 && held.map.begin()->second.first == g2);
  // A write of ours ends it; then no final range meets the copy.
  fi::written(kAt + 0x27ff, 1, false);
  CHECK(!fi::refresh(held, kAt, kAt + 0x4000, fi::Path::Refresh, copy).has_value());
  CHECK(!fi::touches(kAt, kAt + 0x10000));
  // By origin.
  fi::make(Class::WcHeap, kAt + 0x1000, kAt + 0x1100, kAt + 0x1000, "a test");
  fi::make(Class::WcHeap, kAt + 0x1100, kAt + 0x1200, kAt + 0x1000, "a test");
  fi::end_origin(Class::Streamed, kAt + 0x1000, fi::Ended::BufferReleased);
  CHECK(fi::in_class(Class::WcHeap, kAt + 0x1100));
  fi::end_origin(Class::WcHeap, kAt + 0x1000, fi::Ended::BufferReleased);
  CHECK(!fi::touches(kAt, kAt + 0x10000));
  fi::written(kAt, 0, true);
  fi::remapped(kAt, 0x1000);
}

// streamed.rs: a placed chunk is final at its window-B address until its
// release, a placement over it, or a write of ours at either address.
TEST(gpu_streamed_chunks_are_final_from_their_placement_to_their_release) {
  constexpr usize kA = usize{0x7a20} << 32, kB = usize{0x7a30} << 32;
  const st::StreamedHooks before = st::streamed_hooks();
  st::detail::reset();
  CHECK(!st::alias(kA + 5).has_value());
  const st::Windows w{kA, 0x100'0000, kB};
  CHECK(w.bound(kA) == kB && w.bound(kA + 0xff'ffff) == kB + 0xff'ffff && w.bound(kA + 0x100'0000) == kA + 0x100'0000 &&
        w.bound(kA - 1) == kA - 1);
  const std::pair<usize, usize> chunks[] = {{kA + 0x10000, 0x8000}, {0, 0x1000}, {kA + 0x40000, 0}, {kA + 0x20000, 0x800}};
  st::placed(w, chunks);
  CHECK(st::alias(kA + 0x10000) == kB + 0x10000 && !st::alias(kB + 0x10000).has_value());
  CHECK(fi::in_class(Class::Streamed, kB + 0x10000) && fi::in_class(Class::Streamed, kB + 0x17fff));
  CHECK(!fi::in_class(Class::Streamed, kB + 0x18000) && !fi::in_class(Class::Streamed, kA + 0x10000));
  CHECK(fi::in_class(Class::Streamed, kB + 0x20000) && !fi::in_class(Class::WcHeap, kB + 0x20000));
  CHECK(!fi::in_class(Class::Streamed, kB + 0x40000));
  // The tiny slab hands a part of the range to another resource.
  const std::pair<usize, usize> tiny[] = {{kA + 0x10400, 0x400}};
  st::placed(w, tiny);
  CHECK(fi::in_class(Class::Streamed, kB + 0x10400) && !fi::in_class(Class::Streamed, kB + 0x10000));
  // A write of ours in window A meets the range at its window-B address.
  fi::written(kA + 0x10500, 16, true);
  CHECK(!fi::in_class(Class::Streamed, kB + 0x10400));
  // A release ends it, of a size of 0 too.
  st::released(w, kA + 0x20000, 0, st::Release::InMap);
  CHECK(!fi::in_class(Class::Streamed, kB + 0x20000));
  st::placed(w, chunks);
  st::released(w, kA + 0x10000, 0x8000, st::Release::Chunk);
  st::released(w, kA + 0x20000, 0x800, st::Release::Chunk);
  CHECK(!fi::touches(kB, kB + 0x100'0000));

  // filled: the buffer's bytes go to its piece.
  static usize told[2];
  told[0] = told[1] = 0;
  st::StreamedHooks hooks;
  hooks.pieces_filled = [](usize memory, usize len) {
    told[0] = memory;
    told[1] = len;
  };
  st::set_streamed_hooks(hooks);
  st::filled(w, 0, 64);
  st::filled(w, kA + 64, 0);
  CHECK(told[0] == 0);
  st::filled(w, kA + 64, 128);
  CHECK(told[0] == kA + 64 && told[1] == 128);
  st::set_streamed_hooks(before);

  // install() puts these behind the registry's and the mips' tables.
  const gpu::texevents::TexeventsHooks tex_before = gpu::texevents::texevents_hooks();
  const gpu::mips::MipsHooks mips_before = gpu::mips::mips_hooks();
  st::install();
  CHECK(gpu::texevents::texevents_hooks().streamed_alias(kA + 0x123) == kB + 0x123);
  CHECK(gpu::texevents::texevents_hooks().streamed_alias(kB + 0x123) == 0);
  st::placed(w, tiny);
  CHECK(gpu::mips::mips_hooks().finals_in_streamed(kB + 0x10400) && !gpu::mips::mips_hooks().finals_in_streamed(kB + 0x10800));
  st::released(w, kA + 0x10400, 0x400, st::Release::Chunk);
  gpu::texevents::set_texevents_hooks(tex_before);
  gpu::mips::set_mips_hooks(mips_before);
  st::detail::reset();
}

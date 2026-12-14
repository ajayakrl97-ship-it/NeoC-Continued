// bufobj.rs's own tests (the index against a plain map, the two under
// threads, the sequence count's litmus, the scratch list kept), and the
// registry through its public functions: the class's rule, creations,
// releases, leaving the class, write locks and the counts.
#include <algorithm>
#include <atomic>
#include <barrier>
#include <thread>
#include <vector>

#include "check.h"
#include "larp/gpu/bufobj.h"
#include "larp/gpu/descriptor_stage.h"
#include "larp/gpu/regions.h"

using namespace larp;
namespace bo = larp::gpu::bufobj;
namespace bd = larp::gpu::bufobj::detail;

#define CK(...) CHECK((__VA_ARGS__))

namespace {

bo::ObjectRef make_obj(usize start, usize len, bo::Heap heap, bool borrowed) {
  return bo::Object::make(start, len, 0, 0, heap, false, borrowed);
}

// What the index must say, from a plain map; and its bounds from the map.
void same_as(const bd::ObjectIndex& idx, const bd::ObjectMap& reference) {
  static constexpr std::pair<usize, usize> kProbes[] = {
      {0x1000, 0x100},  {0x2000, 0},      {0x2000, 0x1000}, {0x2800, 0x0800}, {0x2800, 0x0801}, {0x3000, 0x1000},
      {0x4000, 0x1000},  // the gap between the two heaps
      {0x6000, 0x1000}, {0x6800, 0x1000}, {0x7000, 0x1000}, {0x8000, 0x1000}, {0x9000, 0x1000},
  };
  for (const auto& [at, len] : kProbes) {
    const usize end = at + (len > 1 ? len : 1);
    const auto exact = reference.find(at);
    const bo::Object* ref_at = exact != reference.end() ? exact->second.get() : nullptr;
    auto below = reference.upper_bound(at);
    const bo::Object* holder = below == reference.begin() ? nullptr : std::prev(below)->second.get();
    const bo::Object* ref_holding = holder != nullptr && at < holder->end() ? holder : nullptr;
    const bool ref_in_one = holder != nullptr && at < holder->end() && holder->in_class() && end <= holder->end();
    CK(idx.at(at).get() == ref_at);
    CK(idx.holding(at).get() == ref_holding);
    CK(idx.in_one(at, len) == ref_in_one);
    CK(idx.meets(at, len) == !bd::meeting(reference, at, end).empty());
  }
  for (const bo::Heap heap : {bo::Heap::WcHeap, bo::Heap::Coherent}) {
    bd::HeapBounds want;
    for (const auto& [start, o] : reference) {
      if (o->heap() != heap) continue;
      want.count += 1;
      want.min = std::min(want.min, o->start);
      want.max = std::max(want.max, o->end());
    }
    CK(idx.table.heaps[static_cast<usize>(heap)] == want);
  }
}

}  // namespace

TEST(gpu_bufobj_index_per_heap_bounds_and_queries_match_reference) {
  bd::ObjectIndex idx;
  bd::ObjectMap reference;
  // 1. Nothing.
  same_as(idx, reference);
  CK(idx.remove_key(0x2000, false) == nullptr);
  CK(idx.allocated_over(0x2000, 0x1000).empty());

  // 2. Objects of both heaps with the gap [0x4000, 0x6000) between them.
  const auto wc1 = make_obj(0x2000, 0x1000, bo::Heap::WcHeap, false);
  const auto wc2 = make_obj(0x3000, 0x1000, bo::Heap::WcHeap, true);
  const auto coh1 = make_obj(0x6000, 0x1000, bo::Heap::Coherent, false);
  const auto coh2 = make_obj(0x8000, 0x1000, bo::Heap::Coherent, false);
  CK(idx.insert_replacing(wc1).empty());
  reference[wc1->start] = wc1;
  // The same object again is not counted twice.
  CK(idx.insert_replacing(wc1).empty());
  same_as(idx, reference);

  // On borrowed memory: not over another, in when apart.
  const auto wc_overlap = make_obj(0x2800, 0x1000, bo::Heap::WcHeap, true);
  CK(!idx.insert_borrowed(wc_overlap));
  CK(idx.insert_borrowed(wc2));
  reference[wc2->start] = wc2;
  CK(idx.insert_replacing(coh1).empty());
  CK(idx.insert_replacing(coh2).empty());
  reference[coh1->start] = coh1;
  reference[coh2->start] = coh2;
  same_as(idx, reference);

  // The gap between the heaps is answered from the bounds alone.
  CK(!idx.may_meet(0x4000, 0x5000));
  CK(!idx.may_hold_addr(0x4500));
  CK(!idx.may_hold_key(0x4500));
  CK(!idx.may_contain(0x4000, 0x5000));

  // 3. The wrong kind of release does not take the entry.
  CK(idx.remove_key(wc2->start, false) == nullptr);
  CK(idx.remove_key(wc1->start, true) == nullptr);
  CK(idx.remove_key(wc2->start, true) != nullptr);
  reference.erase(wc2->start);
  same_as(idx, reference);

  // 4. An object of no length replaced by another of the other heap.
  const auto zero = make_obj(0x7000, 0, bo::Heap::WcHeap, false);
  CK(idx.insert_replacing(zero).empty());
  reference[zero->start] = zero;
  same_as(idx, reference);
  CK(idx.at(0x7000) != nullptr);
  const auto repl = make_obj(0x7000, 0x400, bo::Heap::Coherent, false);
  CK(idx.insert_replacing(repl).empty());
  reference[repl->start] = repl;
  same_as(idx, reference);

  // 5. Several objects leave the class and stay registered.
  idx.leave_over(0x6000, 0x2500, bo::Leave::CopyDest);
  CK(!coh1->in_class() && !repl->in_class() && !coh2->in_class() && wc1->in_class());
  CK(coh1->left() == bo::Leave::CopyDest && !wc1->left().has_value());
  same_as(idx, reference);

  // 6. A creation over them takes them out.
  CK(idx.allocated_over(0x6000, 0x2500).size() == 3);
  reference.erase(coh1->start);
  reference.erase(repl->start);
  reference.erase(coh2->start);
  same_as(idx, reference);

  // 7. The last object of a heap gone: its bounds are empty.
  CK(idx.remove_key(wc1->start, false) != nullptr);
  reference.erase(wc1->start);
  same_as(idx, reference);
}

TEST(gpu_bufobj_index_concurrent_seqlock_and_release_stress) {
  constexpr usize kReaders = 4;
  constexpr usize kIters = 2'000;
  bd::ObjectIndex idx;
  idx.insert_replacing(make_obj(0x1000'0000, 0x10'0000, bo::Heap::WcHeap, false));
  idx.insert_replacing(make_obj(0x6000'0000, 0x10'0000, bo::Heap::Coherent, false));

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
        // The two that stay are always found.
        must(idx.in_one(0x1000'1000, 0x1000));
        must(idx.in_one(0x6000'1000, 0x1000));
        must(idx.meets(0x1000'0000, 0x100));
        // The gap between the heaps and what lies above both never match.
        must(!idx.meets(0x4000'0000, 0x1000));
        must(!idx.in_one(0x4000'0000, 0x1000));
        must(idx.holding(0x9000'0000) == nullptr);
        must(idx.remove_key(0x4000'0000 + ((n + r) & 0xFF) * 0x100, false) == nullptr);
        n += 1;
      }
    });
  }
  threads.emplace_back([&] {
    start.arrive_and_wait();
    for (usize step = 0; step < kIters; ++step) {
      const usize base = 0x2000'0000 + (step & 31) * 0x1'0000;
      if (idx.remove_key(base, false) == nullptr) idx.insert_replacing(make_obj(base, 0x4000, bo::Heap::WcHeap, false));
    }
    done.store(true, std::memory_order_release);
  });
  for (auto& t : threads) t.join();
  CK(wrong.load() == 0);
}

TEST(gpu_bufobj_index_concurrent_min_max_removal_cross_heap_replace_and_rescan_rate) {
  constexpr usize kReaders = 4;
  constexpr usize kIters = 1'500;
  bd::ObjectIndex idx;
  // One in each heap that is never removed.
  idx.insert_replacing(make_obj(0x2000'0000, 0x10'0000, bo::Heap::WcHeap, false));
  idx.insert_replacing(make_obj(0x6000'0000, 0x10'0000, bo::Heap::Coherent, false));

  std::atomic<u32> wrong{0};
  const auto must = [&wrong](bool ok) {
    if (!ok) wrong.fetch_add(1);
  };
  std::atomic<bool> done{false};
  std::barrier start(static_cast<std::ptrdiff_t>(kReaders + 1));
  std::vector<std::thread> threads;
  for (usize r = 0; r < kReaders; ++r) {
    threads.emplace_back([&] {
      start.arrive_and_wait();
      u64 checks = 0;
      while (!done.load(std::memory_order_acquire) || checks < 64) {
        must(idx.in_one(0x2000'1000, 0x2000));
        must(idx.in_one(0x6000'1000, 0x2000));
        // Whatever bounds are seen cover the two that stay.
        if (const auto snap = idx.fast.snapshot()) {
          const auto& [wc, coh] = *snap;
          must(wc.count >= 1 && wc.min <= 0x2000'0000 && wc.max >= 0x2010'0000);
          must(coh.count >= 1 && coh.min <= 0x6000'0000 && coh.max >= 0x6010'0000);
        }
        must(!idx.in_one(0x0100'0000, 0x1000));
        must(!idx.in_one(0x9000'0000, 0x1000));
        checks += 1;
      }
    });
  }
  threads.emplace_back([&] {
    start.arrive_and_wait();
    for (usize step = 0; step < kIters; ++step) {
      // 1. The lowest and highest of both heaps come and go.
      idx.insert_replacing(make_obj(0x1000'0000, 0x1'0000, bo::Heap::WcHeap, false));
      idx.insert_replacing(make_obj(0x3000'0000, 0x1'0000, bo::Heap::WcHeap, false));
      idx.insert_replacing(make_obj(0x5000'0000, 0x1'0000, bo::Heap::Coherent, false));
      idx.insert_replacing(make_obj(0x7000'0000, 0x1'0000, bo::Heap::Coherent, false));
      for (const usize at : {usize{0x1000'0000}, usize{0x3000'0000}, usize{0x5000'0000}, usize{0x7000'0000}})
        must(idx.remove_key(at, false) != nullptr);
      // 2. One of each heap side by side, replaced or taken out together.
      idx.insert_replacing(make_obj(0x3F00'0000, 0x1'0000, bo::Heap::WcHeap, false));
      idx.insert_replacing(make_obj(0x3F01'0000, 0x1'0000, bo::Heap::Coherent, false));
      if ((step & 1) == 0) {
        const auto repl = make_obj(0x3F00'0000, 0x2'0000, bo::Heap::WcHeap, false);
        must(idx.insert_replacing(repl).size() == 2);
        must(idx.remove_key(repl->start, false) != nullptr);
      } else {
        must(idx.allocated_over(0x3F00'0000, 0x2'0000).size() == 2);
      }
    }
    done.store(true, std::memory_order_release);
  });
  for (auto& t : threads) t.join();
  CK(wrong.load() == 0);

  // The bounds published at the end are the map's.
  const auto snap = idx.fast.snapshot();
  REQUIRE(snap.has_value());
  CK((*snap)[0] == bd::HeapBounds{1, 0x2000'0000, 0x2010'0000});
  CK((*snap)[1] == bd::HeapBounds{1, 0x6000'0000, 0x6010'0000});

  // How often an end is looked for again: 512 objects, 2,000 changes.
  bd::ObjectIndex churn;
  for (usize i = 0; i < 256; ++i) {
    churn.insert_replacing(make_obj(0x2'0000'0000 + i * 0x2'0000, 0x1'0000, bo::Heap::WcHeap, false));
    churn.insert_replacing(make_obj(0x6'0000'0000 + i * 0x2'0000, 0x1'0000, bo::Heap::Coherent, false));
  }
  CK(churn.table.boundary_rescans == 0);
  u64 seed = 0x517C'C1B7'2722'0A95;
  const auto next = [&seed] {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
  };
  constexpr usize kMutations = 2'000;
  for (usize i = 0; i < kMutations; ++i) {
    const usize slot = static_cast<usize>(next() % 256);
    const bo::Heap heap = (next() & 1) == 0 ? bo::Heap::WcHeap : bo::Heap::Coherent;
    const usize base = (heap == bo::Heap::WcHeap ? usize{0x2'0000'0000} : usize{0x6'0000'0000}) + slot * 0x2'0000;
    if (churn.remove_key(base, false) == nullptr) churn.insert_replacing(make_obj(base, 0x1'0000, heap, false));
  }
  // At most 2 in 256 removals: well under 2% of the changes.
  CK(churn.table.boundary_rescans * 50 < kMutations);
}

TEST(gpu_bufobj_fast_seqlock_litmus_never_accepts_mixed_generation) {
  bd::ObjectsFast fast;
  // Generation `g` in all six fields.
  const auto bounds_of = [](usize g) {
    return std::array<bd::HeapBounds, 2>{bd::HeapBounds{g, g << 12, (g << 12) + 0x1000},
                                        bd::HeapBounds{g + 1, 0x8000'0000 + (g << 12), 0x8000'1000 + (g << 12)}};
  };
  const auto publish_gen = [&](usize g) {
    bd::ObjectsTable table;
    table.heaps = bounds_of(g);
    fast.publish(table);
  };

  // 1. A publish under way (an odd count) gives nothing; its end gives the bounds.
  publish_gen(1);
  CK(fast.snapshot().has_value());
  const u64 even_seq = fast.seq.load();
  CK((even_seq & 1) == 0);
  fast.seq.store(even_seq + 1);
  CK(!fast.snapshot().has_value());
  fast.seq.store(even_seq);
  const auto whole = fast.snapshot();
  REQUIRE(whole.has_value());
  CK((*whole)[0].count == 1 && (*whole)[1].count == 2);

  // 2. Under a writer every snapshot taken is of one generation, and they
  // do not go back.
  constexpr usize kReaders = 4;
  constexpr usize kGens = 10'000;
  std::atomic<u32> wrong{0};
  std::atomic<u32> none{0};
  std::atomic<bool> done{false};
  std::barrier start(static_cast<std::ptrdiff_t>(kReaders + 1));
  std::vector<std::thread> threads;
  for (usize r = 0; r < kReaders; ++r) {
    threads.emplace_back([&] {
      start.arrive_and_wait();
      u64 accepted = 0;
      usize last_g = 0;
      while (!done.load(std::memory_order_acquire) || accepted == 0) {
        if (const auto snap = fast.snapshot()) {
          const usize g = (*snap)[0].count;
          if (g < last_g || *snap != bounds_of(g)) wrong.fetch_add(1);
          last_g = g;
          accepted += 1;
        }
      }
      if (accepted == 0) none.fetch_add(1);
    });
  }
  threads.emplace_back([&] {
    start.arrive_and_wait();
    for (usize g = 2; g <= kGens; ++g) publish_gen(g);
    done.store(true, std::memory_order_release);
  });
  for (auto& t : threads) t.join();
  CK(wrong.load() == 0 && none.load() == 0);
}

TEST(gpu_bufobj_table_reuses_meeting_scratch_for_removals_and_replacements) {
  bd::ObjectsTable table;
  const auto first = make_obj(0x1000, 0x1000, bo::Heap::WcHeap, false);
  CK(table.insert_if_disjoint(first));
  CK(table.remove_meeting(0x1000, 0x2000).size() == 1);
  const usize capacity = table.meeting_scratch.capacity();
  CK(capacity > 0);

  const auto second = make_obj(0x3000, 0x1000, bo::Heap::WcHeap, false);
  CK(table.insert_if_disjoint(second));
  const auto replacement = make_obj(0x3000, 0x1000, bo::Heap::WcHeap, false);
  const auto [stale, changed] = table.insert_replacing(replacement);
  CK(changed);
  CK(stale.size() == 1 && stale[0] == second);
  CK(table.meeting_scratch.capacity() >= capacity);
  CK(table.map.find(0x3000)->second == replacement);
}

// The registry through its public functions.
TEST(gpu_bufobj_registry_class_rule_locks_and_counts) {
  namespace rg = larp::gpu::regions;
  namespace st = larp::gpu::descriptor::stage;
  rg::detail::reset();
  bd::reset();
  constexpr usize kWc = 0x2'0000'0000;
  constexpr usize kCoh = 0x3'0000'0000;
  rg::reserved(kWc, 0x100'0000, 0x2000'3000, 0x283, 0x2404, false);
  rg::reserved(kCoh, 0x100'0000, 0x2000'3000, 0x183, 0x22004, false);

  // The class's rule.
  CK(bo::decide(0x1, 0, kWc + 0x1000, 0x1000) == bo::Heap::WcHeap);
  CK(bo::decide(0x1, 0, kCoh, 0x100'0000) == bo::Heap::Coherent);
  CK(bo::decide(0x81, 0, kWc, 0x10) == std::unexpected(bo::Out::GpuWrite));
  CK(bo::decide(0x104, 0, kWc, 0x10) == std::unexpected(bo::Out::GpuWrite));
  CK(bo::decide(0x108, 0, kWc, 0x10) == std::unexpected(bo::Out::GpuWrite));
  CK(bo::decide(0x1, 0x10, kWc, 0x10) == std::unexpected(bo::Out::Readback));
  CK(bo::decide(0x1, 0x8, kWc + 0x100'0000 - 8, 0x10) == std::unexpected(bo::Out::Elsewhere));
  CK(!bo::any() && bo::at(kWc) == nullptr && !bo::meets(kWc, 0x1000));

  // Creations, one of them over another whose release was not seen.
  const auto a = bo::Object::make(kWc + 0x1000, 0x1000, 1, 0, bo::Heap::WcHeap, true, false);
  const auto b = bo::Object::make(kCoh, 0x800, 1, 0, bo::Heap::Coherent, false, false);
  CK(bo::created(a).empty() && bo::created(b).empty() && bo::any());
  CK(bo::at(kWc + 0x1000) == a && bo::holding(kWc + 0x1fff) == a && bo::holding(kWc + 0x2000) == nullptr);
  CK(bo::in_one(kWc + 0x1800, 0x800) && !bo::in_one(kWc + 0x1800, 0x801) && bo::meets(kWc + 0x1fff, 0x10));
  const auto over = bo::Object::make(kWc + 0x1800, 0x1000, 1, 0, bo::Heap::WcHeap, false, false);
  CK(bo::created(over) == std::vector<bo::ObjectRef>{a});
  CK(bo::at(kWc + 0x1000) == nullptr && bo::holding(kWc + 0x1800) == over);
  // On borrowed memory: refused over a live owner; its release is its own.
  const auto lent = bo::Object::make(kWc + 0x4000, 0x100, 1, 0, bo::Heap::WcHeap, false, true);
  CK(!bo::created_borrowed(bo::Object::make(kWc + 0x2000, 0x100, 1, 0, bo::Heap::WcHeap, false, true)));
  CK(bo::created_borrowed(lent));
  CK(bo::released(kWc + 0x4000) == nullptr && bo::released_borrowed(kWc + 0x1800) == nullptr);
  CK(bo::released_borrowed(kWc + 0x4000) == lent && bo::released_borrowed(kWc + 0x4000) == nullptr);
  bo::left_out(bo::Out::Readback);
  bo::borrowed_out(bo::Out::Over);

  // Write locks: the count of openings, a close seen open or not.
  CK(bo::opened() == 0 && !over->lock_open());
  bo::lock_opened(*over);
  bo::lock_opened(*over);
  CK(bo::opened() == 2 && over->lock_open() && over->events() == 2);
  CK(bo::lock_closing(*over) && bo::lock_closing(*over) && !over->lock_open() && !bo::lock_closing(*over));
  bo::closed(*over, bo::Closed::Sent);
  bo::closed(*over, bo::Closed::BeforeUse);
  const u8 bytes[24] = {};
  bo::sent(*over, bo::Sent::First, bytes);
  bo::sent(*over, bo::Sent::Close, std::span(bytes, 8));
  bo::lock_event(*over);
  CK(over->events() == 6);
  bo::sent_at_submission(100);
  bo::no_upload();
  bo::upload_memory(true, 1 << 20);
  bo::upload_memory(false, 4096);
  bo::directory_declared();
  bo::registered_over(kWc, 16);
  bo::registered_over(kWc, 16);

  // Leaving the class: the first reason stays, the staged views are told.
  const u64 told = st::seq();
  bo::layer_writes(kWc + 0x2000, 0x10);
  CK(!over->in_class() && over->left() == bo::Leave::LayerWrite && b->in_class());
  bo::destination(kWc + 0x2000, 0x10);
  over->leave(bo::Leave::ReadLock);
  CK(over->left() == bo::Leave::LayerWrite && st::seq() == told + 1);
  CK(!bo::in_one(kWc + 0x1800, 0x10) && bo::holding(kWc + 0x1800) == over);
  bo::leave_over(kCoh + 0x7ff, 0, bo::Leave::ShaderWrites);
  CK(b->in_class());
  bo::destination(kCoh + 0x7ff, 2);
  CK(b->left() == bo::Leave::CopyDest);

  // A creation outside the class over it, and a plain release.
  CK(bo::allocated_over(kCoh, 0).empty() && bo::allocated_over(kCoh + 0x400, 0x10) == std::vector<bo::ObjectRef>{b});
  CK(bo::released(kWc + 0x1800) == over && bo::released(kWc + 0x1800) == nullptr && bo::any());

  const auto c = bd::counts();
  CK(c[bd::kCreated] == 2 && c[bd::kCreated + 1] == 1 && c[bd::kCreatedBytes] == 0x2000 && c[bd::kCreatedBytes + 1] == 0x800);
  CK(c[bd::kByApi] == 1 && c[bd::kAtReturn] == 2 && c[bd::kStale] == 2 && c[bd::kReleased] == 1);
  CK(c[bd::kOut + 1] == 1 && c[bd::kBorrowedOut + 3] == 1 && c[bd::kBorrowedIn] == 1 && c[bd::kBorrowedInBytes] == 0x100);
  CK(c[bd::kBorrowedReleased] == 1 && c[bd::kLocks] == 2 && c[bd::kClosesUnseen] == 1 && c[bd::kClosesBeforeUse] == 1);
  CK(c[bd::kFirstUses] == 1 && c[bd::kFirstBytes] == 24 && c[bd::kCloses] == 1 && c[bd::kCloseBytes] == 8);
  CK(c[bd::kLeft + 3] == 1 && c[bd::kLeft + 2] == 1 && c[bd::kLeft] == 0 && c[bd::kLeft + 1] == 0);
  CK(c[bd::kAtSubmit] == 1 && c[bd::kAtSubmitBytes] == 100 && c[bd::kNoUpload] == 1 && c[bd::kArenas] == 1);
  CK(c[bd::kArenaBytes] == (1u << 20) && c[bd::kOwnUploads] == 1 && c[bd::kOwnUploadBytes] == 4096);
  CK(c[bd::kDirectory] == 1 && c[bd::kOverlaid] == 2 && bd::kCountsN == 53);
  bd::reset();
  rg::detail::reset();
  CK(!bo::any() && bo::opened() == 0 && bd::counts()[bd::kLocks] == 0);
}

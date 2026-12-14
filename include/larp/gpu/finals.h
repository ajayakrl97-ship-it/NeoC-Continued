// Final ranges of title memory (finals.rs): bytes the title said, through
// one of its own calls, it will not write until a later call of its own says
// otherwise. Host copies take them once per generation and then neither ask
// the write watch or the guards about them nor copy them again.
//
// Each class of final range has its own title events (the front end's
// detours); the mechanism is this one:
//
// - Class::Streamed (gpu/streamed.h): a streamed resource's physical chunks,
//   from their placement to their release.
// - Class::WcHeap (wcheap): a buffer of the title's write-combined heap, from
//   the end of a write lock (or its creation with initial data) to the next
//   lock, its release, or a fresh allocation over it.
//
// A final range has a generation no other range has had. A new event over a
// final range replaces it; the class's own ends end it. A host copy of title
// memory takes the bytes of a final range from title memory once per
// generation (refresh). The layer's own writes into title memory end what is
// final there before they are made (written).
//
// The release's diagnostics builds count all of it and check the title's
// statement; those parts are not in the release build and not here.
#pragma once

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <utility>
#include <vector>

#include "larp/core/base.h"

namespace larp::gpu::finals {

// The classes of final ranges.
enum class Class : u8 {
  // A streamed resource's physical chunk (gpu/streamed.h).
  Streamed = 0,
  // A buffer of the write-combined heap.
  WcHeap = 1,
};

// A final range: title addresses [start, end) (for a streamed chunk the
// address the GPU is given).
struct Final {
  usize start = 0;
  usize end = 0;
  // No other range has had it.
  u64 generation = 0;
  Class cls = Class::Streamed;
  // Where the class's title calls name it: a streamed chunk's address in
  // window A; a write-combined buffer's memory (its allocation, which a
  // release names).
  usize origin = 0;
};
using FinalRef = std::shared_ptr<const Final>;
using Range = std::pair<usize, usize>;

// Why final ranges stopped being final.
enum class Ended : u8 {
  // An event of the title's over them.
  Replaced,
  // The stream's free of a single chunk.
  Released,
  // A map's release: a tiny chunk, or a map going back whole.
  ReleasedInMap,
  // A write of ours that puts what shaders wrote back into title memory.
  CopiedBack,
  // Any other write of ours: a storage read, a title copy carried out in
  // title memory.
  Written,
  // A write lock of the title's opened over them.
  LockOpened,
  // The buffer's memory went back to the heap.
  BufferReleased,
  // A buffer's fresh allocation over them.
  Allocated,
};

// Whether [from, to) may share a byte with a final range. No lock.
[[nodiscard]] bool touches(usize from, usize to) noexcept;
// Whether the byte at `at` lies in a final range of `cls`.
[[nodiscard]] bool in_class(Class cls, usize at);
// Ends the final ranges sharing a byte with [from, to); the write lock only
// if there are any.
void end(usize from, usize to, Ended why);
// Ends the final ranges of `cls` whose origin is `origin`, from `origin` on
// in address order (a buffer's: they lie in its allocation, which starts at
// its origin and holds no other buffer's).
void end_origin(Class cls, usize origin, Ended why);
// [start, end) is final from now on, of `cls`, with a new generation, in
// place of any final range it overlaps. `how` names the title event. Returns
// the range's generation.
u64 make(Class cls, usize start, usize end, usize origin, const char* how);
// A write of ours into title memory [at, at + len) is about to be made;
// `copy_back`: it puts what shaders wrote back. What is final there stops
// being so. Addresses in the streaming pager's window A are found at their
// window-B address too.
void written(usize at, usize len, bool copy_back);
// The runtime changed what title memory [at, at + len) shows: nothing final
// changes (the pager unmaps a chunk's pages only after its release, and the
// runtime's own remapping maps the same pages again).
void remapped(usize at, usize len) noexcept;

// What a host copy holds of final ranges: per range (by start), its
// generation and the parts of it copied at that generation, in order and
// apart.
class Held {
 public:
  using Map = std::map<usize, std::pair<u64, std::vector<Range>>>;
  // [a, b) of `f` is in the copy now, at `f`'s generation.
  void mark(const Final& f, usize a, usize b);
  mutable std::mutex lock;
  Map map;
};

// Which reader brings a host copy up to date (refresh).
enum class Path : u8 {
  // A refresh of a buffer's host copy at submission.
  Refresh,
  // A root view taken by the engine's size.
  BySize,
};

namespace detail {

struct ClassBounds {
  usize count = 0;
  usize min = ~usize{0};
  usize max = 0;
};

using Map = std::map<usize, FinalRef>;

// Whether `map` holds a final range sharing a byte with [from, to).
[[nodiscard]] bool has_overlapping(const Map& map, usize from, usize to);
// The final ranges sharing a byte with [from, to), in address order.
[[nodiscard]] std::vector<FinalRef> overlapping(const Map& map, usize from, usize to);

// Final ranges by start (they never overlap), with each class's live
// [min, max) kept up in O(1) amortized.
struct FinalsTable {
  Map map;
  std::array<ClassBounds, 2> classes{};

  void recompute_bounds();
  // The bounds after `gone` left `map`: searches of the map from the removed
  // boundary on, so that one class's update never walks the other's entries
  // outside its span.
  void note_removed(const std::vector<FinalRef>& gone);
  std::vector<FinalRef> remove_overlapping(usize from, usize to);
  std::vector<FinalRef> insert_replacing(FinalRef entry);
  // Removes the ranges of `cls` with `origin` from `origin` on.
  std::vector<FinalRef> remove_origin(Class cls, usize origin);
};

// A seqlock's summary of the table's bounds by class: the streaming arena
// and the write-combined heap lie apart, so a question about the graphics
// heap, the coherent heap, the alias pool or the space between is answered
// with no lock.
struct alignas(64) FinalsFast {
  std::atomic<u64> seq{0};
  std::atomic<usize> streamed_count{0};
  std::atomic<usize> streamed_min{~usize{0}};
  std::atomic<usize> streamed_max{0};
  std::atomic<usize> wc_count{0};
  std::atomic<usize> wc_min{~usize{0}};
  std::atomic<usize> wc_max{0};

  // A write is in progress (odd seq) before any change of the table; the
  // caller holds the table's write lock.
  u64 begin_publish() noexcept;
  void end_publish(u64 s, const FinalsTable& table) noexcept;
  [[nodiscard]] std::optional<std::array<ClassBounds, 2>> snapshot() const noexcept;
};

struct FinalsIndex {
  mutable std::shared_mutex lock;
  FinalsTable table;
  FinalsFast fast;

  [[nodiscard]] bool may_meet(usize from, usize to) const noexcept;
  [[nodiscard]] bool may_meet_class(Class cls, usize from, usize to) const noexcept;
  [[nodiscard]] bool may_have_origin_at_or_after(Class cls, usize origin) const noexcept;
  [[nodiscard]] bool in_class(Class cls, usize at) const;
  std::vector<FinalRef> insert_replacing(FinalRef entry);
  std::vector<FinalRef> remove_overlapping(usize from, usize to);
  std::vector<FinalRef> remove_origin(Class cls, usize origin);
};

// Inserts [a, b) into a sorted list of ranges apart and joins what touches
// or overlaps, in place.
void merge_interval(std::vector<Range>& parts, usize a, usize b);
// [a, b) without `parts` (in order, apart).
[[nodiscard]] std::vector<Range> missing(const std::vector<Range>& parts, usize a, usize b);

struct Plan {
  // The parts outside final ranges, in order.
  std::vector<Range> plain;
  // The parts of final ranges the copy does not hold at their generation.
  std::vector<std::pair<Range, FinalRef>> upload;
};
// refresh's first half over the final ranges `finals` that meet [from, to)
// (in address order): `held` loses its entries of ranges no longer final
// inside what is asked, and says what is missing.
[[nodiscard]] Plan plan(Held& held, const std::vector<FinalRef>& finals, usize from, usize to);
// The final ranges meeting [from, to); none: no final range does.
[[nodiscard]] std::vector<FinalRef> meeting(usize from, usize to);

}  // namespace detail

// Brings [from, to) of a host copy up to date as far as final ranges go: the
// parts of final ranges the copy does not hold at their current generation
// are copied with `copy(a, b)` (from title memory into the copy, returning
// the bytes it counts) and noted in `held`; the parts it holds are left
// alone, nothing asked. Returns the parts outside final ranges, in order,
// for the caller to bring up to date as before, and what `copy` returned in
// all. None if no final range meets [from, to): nothing was done.
template <class Copy>
[[nodiscard]] std::optional<std::pair<std::vector<Range>, usize>> refresh(Held& held, usize from, usize to, Path,
                                                                          Copy&& copy) {
  if (!touches(from, to)) return std::nullopt;
  const std::vector<FinalRef> finals = detail::meeting(from, to);
  if (finals.empty()) return std::nullopt;
  detail::Plan p = detail::plan(held, finals, from, to);
  usize copied = 0;
  for (const auto& [part, f] : p.upload) {
    copied += copy(part.first, part.second);
    held.mark(*f, part.first, part.second);
  }
  return std::pair(std::move(p.plain), copied);
}

}  // namespace larp::gpu::finals

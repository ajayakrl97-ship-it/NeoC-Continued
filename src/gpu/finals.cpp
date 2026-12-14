#include "larp/gpu/finals.h"

#include <algorithm>

#include "larp/gpu/streamed.h"

namespace larp::gpu::finals {
namespace detail {

bool has_overlapping(const Map& map, usize from, usize to) {
  const auto it = map.lower_bound(to);
  return it != map.begin() && std::prev(it)->second->end > from;
}

std::vector<FinalRef> overlapping(const Map& map, usize from, usize to) {
  // Ranges do not overlap, so their ends rise with their starts.
  std::vector<FinalRef> v;
  for (auto it = map.lower_bound(to); it != map.begin();) {
    --it;
    if (it->second->end <= from) break;
    v.push_back(it->second);
  }
  std::reverse(v.begin(), v.end());
  return v;
}

void FinalsTable::recompute_bounds() {
  classes = {};
  for (const auto& [start, f] : map) {
    ClassBounds& c = classes[static_cast<usize>(f->cls)];
    c.count += 1;
    c.min = std::min(c.min, f->start);
    c.max = std::max(c.max, f->end);
  }
}

void FinalsTable::note_removed(const std::vector<FinalRef>& gone) {
  usize removed_count[2] = {};
  std::optional<usize> min_removed_start[2];
  std::optional<usize> max_removed_start[2];
  for (const FinalRef& f : gone) {
    const usize idx = static_cast<usize>(f->cls);
    const ClassBounds c = classes[idx];
    removed_count[idx] += 1;
    if (f->start == c.min) min_removed_start[idx] = f->start;
    if (f->end == c.max) max_removed_start[idx] = f->start;
  }
  for (const Class cls : {Class::Streamed, Class::WcHeap}) {
    const usize idx = static_cast<usize>(cls);
    const usize n = removed_count[idx];
    if (n == 0) continue;
    ClassBounds& c = classes[idx];
    c.count -= n;
    if (c.count == 0) {
      c = ClassBounds{};
      continue;
    }
    // Ranges do not overlap, so starts and ends rise in key order: nothing
    // of the class lies below the old least start or above the old
    // greatest's.
    if (min_removed_start[idx]) {
      c.min = ~usize{0};
      for (auto it = map.lower_bound(*min_removed_start[idx]); it != map.end(); ++it)
        if (it->second->cls == cls) {
          c.min = it->second->start;
          break;
        }
    }
    if (max_removed_start[idx]) {
      c.max = 0;
      for (auto it = map.lower_bound(*max_removed_start[idx]); it != map.begin();) {
        --it;
        if (it->second->cls == cls) {
          c.max = it->second->end;
          break;
        }
      }
    }
  }
}

std::vector<FinalRef> FinalsTable::remove_overlapping(usize from, usize to) {
  std::vector<FinalRef> gone = overlapping(map, from, to);
  if (gone.empty()) return gone;
  for (const FinalRef& f : gone) map.erase(f->start);
  note_removed(gone);
  return gone;
}

std::vector<FinalRef> FinalsTable::insert_replacing(FinalRef entry) {
  std::vector<FinalRef> gone = remove_overlapping(entry->start, entry->end);
  const Class cls = entry->cls;
  const usize start = entry->start, end = entry->end;
  const auto [it, fresh] = map.insert_or_assign(start, std::move(entry));
  (void)it;
  if (!fresh) {
    recompute_bounds();
  } else {
    ClassBounds& c = classes[static_cast<usize>(cls)];
    c.count += 1;
    c.min = std::min(c.min, start);
    c.max = std::max(c.max, end);
  }
  return gone;
}

std::vector<FinalRef> FinalsTable::remove_origin(Class cls, usize origin) {
  std::vector<FinalRef> gone;
  auto it = map.lower_bound(origin);
  while (it != map.end() && it->second->cls == cls && it->second->origin == origin) {
    gone.push_back(std::move(it->second));
    it = map.erase(it);
  }
  if (!gone.empty()) note_removed(gone);
  return gone;
}

u64 FinalsFast::begin_publish() noexcept {
  const u64 s = seq.load(std::memory_order_relaxed);
  seq.store(s + 1, std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_release);
  return s;
}

void FinalsFast::end_publish(u64 s, const FinalsTable& table) noexcept {
  const ClassBounds streamed = table.classes[0], wc = table.classes[1];
  streamed_count.store(streamed.count, std::memory_order_relaxed);
  streamed_min.store(streamed.min, std::memory_order_relaxed);
  streamed_max.store(streamed.max, std::memory_order_relaxed);
  wc_count.store(wc.count, std::memory_order_relaxed);
  wc_min.store(wc.min, std::memory_order_relaxed);
  wc_max.store(wc.max, std::memory_order_relaxed);
  seq.store(s + 2, std::memory_order_release);
}

std::optional<std::array<ClassBounds, 2>> FinalsFast::snapshot() const noexcept {
  const u64 s1 = seq.load(std::memory_order_acquire);
  if ((s1 & 1) != 0) return std::nullopt;
  // The payload's loads are relaxed; the fence pairs with begin_publish's
  // before the count is read again.
  const ClassBounds streamed{streamed_count.load(std::memory_order_relaxed), streamed_min.load(std::memory_order_relaxed),
                             streamed_max.load(std::memory_order_relaxed)};
  const ClassBounds wc{wc_count.load(std::memory_order_relaxed), wc_min.load(std::memory_order_relaxed),
                       wc_max.load(std::memory_order_relaxed)};
  std::atomic_thread_fence(std::memory_order_acquire);
  if (seq.load(std::memory_order_acquire) != s1) return std::nullopt;
  return std::array<ClassBounds, 2>{streamed, wc};
}

bool FinalsIndex::may_meet(usize from, usize to) const noexcept {
  if (from >= to) return false;
  const auto snap = fast.snapshot();
  if (!snap) return true;
  const ClassBounds streamed = (*snap)[0], wc = (*snap)[1];
  return (streamed.count > 0 && from < streamed.max && to > streamed.min) ||
         (wc.count > 0 && from < wc.max && to > wc.min);
}

bool FinalsIndex::may_meet_class(Class cls, usize from, usize to) const noexcept {
  if (from >= to) return false;
  const auto snap = fast.snapshot();
  if (!snap) return true;
  const ClassBounds c = (*snap)[static_cast<usize>(cls)];
  return c.count > 0 && from < c.max && to > c.min;
}

bool FinalsIndex::may_have_origin_at_or_after(Class cls, usize origin) const noexcept {
  const auto snap = fast.snapshot();
  if (!snap) return true;
  const ClassBounds c = (*snap)[static_cast<usize>(cls)];
  return c.count > 0 && origin <= c.max;
}

bool FinalsIndex::in_class(Class cls, usize at) const {
  const usize to = at == ~usize{0} ? at : at + 1;
  if (!may_meet_class(cls, at, to)) return false;
  const std::shared_lock guard(lock);
  const auto it = table.map.upper_bound(at);
  if (it == table.map.begin()) return false;
  const Final& f = *std::prev(it)->second;
  return at < f.end && f.cls == cls;
}

std::vector<FinalRef> FinalsIndex::insert_replacing(FinalRef entry) {
  const std::unique_lock guard(lock);
  const u64 s = fast.begin_publish();
  std::vector<FinalRef> gone = table.insert_replacing(std::move(entry));
  fast.end_publish(s, table);
  return gone;
}

std::vector<FinalRef> FinalsIndex::remove_overlapping(usize from, usize to) {
  const std::unique_lock guard(lock);
  if (!has_overlapping(table.map, from, to)) return {};
  const u64 s = fast.begin_publish();
  std::vector<FinalRef> gone = table.remove_overlapping(from, to);
  fast.end_publish(s, table);
  return gone;
}

std::vector<FinalRef> FinalsIndex::remove_origin(Class cls, usize origin) {
  if (!may_have_origin_at_or_after(cls, origin)) return {};
  // Each (class, origin) owns a chunk [origin, origin + len) of its own and
  // the classes lie apart, so its entries are the map's from the first key
  // at or above `origin` on, with no other between.
  const auto first_is = [&] {
    const auto it = table.map.lower_bound(origin);
    return it != table.map.end() && it->second->cls == cls && it->second->origin == origin;
  };
  {
    const std::shared_lock guard(lock);
    if (!first_is()) return {};
  }
  const std::unique_lock guard(lock);
  if (!first_is()) return {};
  const u64 s = fast.begin_publish();
  std::vector<FinalRef> gone = table.remove_origin(cls, origin);
  fast.end_publish(s, table);
  return gone;
}

void merge_interval(std::vector<Range>& parts, usize a, usize b) {
  if (parts.empty()) {
    parts.emplace_back(a, b);
    return;
  }
  // The common case: at or past the last one.
  if (Range& last = parts.back(); a >= last.first) {
    if (a <= last.second)
      last.second = std::max(last.second, b);
    else
      parts.emplace_back(a, b);
    return;
  }
  parts.emplace_back(a, b);
  std::sort(parts.begin(), parts.end());
  usize write = 0;
  for (usize read = 1; read < parts.size(); ++read) {
    const auto [x, y] = parts[read];
    if (x <= parts[write].second) {
      parts[write].second = std::max(parts[write].second, y);
    } else {
      write += 1;
      parts[write] = {x, y};
    }
  }
  parts.resize(write + 1);
}

std::vector<Range> missing(const std::vector<Range>& parts, usize a, usize b) {
  std::vector<Range> out;
  usize at = a;
  for (const auto& [x, y] : parts) {
    if (y <= at) continue;
    if (x >= b) break;
    if (x > at) out.emplace_back(at, x);
    at = std::max(at, y);
    if (at >= b) break;
  }
  if (at < b) out.emplace_back(at, b);
  return out;
}

Plan plan(Held& held, const std::vector<FinalRef>& finals, usize from, usize to) {
  Plan p;
  const std::lock_guard guard(held.lock);
  Held::Map& h = held.map;
  // Entries of ranges no longer final, inside what is asked: gone.
  for (auto it = h.lower_bound(from); it != h.end() && it->first < to;) {
    const usize start = it->first;
    const u64 generation = it->second.first;
    const bool is = std::any_of(finals.begin(), finals.end(),
                                [&](const FinalRef& f) { return f->start == start && f->generation == generation; });
    it = is ? std::next(it) : h.erase(it);
  }
  usize at = from;
  for (const FinalRef& f : finals) {
    const usize a = std::max(f->start, from), b = std::min(f->end, to);
    if (at < a) p.plain.emplace_back(at, a);
    auto& entry = h.try_emplace(f->start, f->generation, std::vector<Range>{}).first->second;
    if (entry.first != f->generation) entry = {f->generation, {}};
    for (const Range& r : missing(entry.second, a, b)) p.upload.emplace_back(r, f);
    at = b;
  }
  if (at < to) p.plain.emplace_back(at, to);
  return p;
}

}  // namespace detail

namespace {

// Final ranges by start; they never overlap.
detail::FinalsIndex g_finals;
std::atomic<u64> g_generation{1};

constexpr usize add_sat(usize a, usize b) noexcept { return a + b < a ? ~usize{0} : a + b; }

bool any_meeting(usize from, usize to) {
  const std::shared_lock guard(g_finals.lock);
  return detail::has_overlapping(g_finals.table.map, from, to);
}

}  // namespace

namespace detail {
std::vector<FinalRef> meeting(usize from, usize to) {
  const std::shared_lock guard(g_finals.lock);
  return overlapping(g_finals.table.map, from, to);
}
}  // namespace detail

void Held::mark(const Final& f, usize a, usize b) {
  const std::lock_guard guard(lock);
  auto& entry = map.try_emplace(f.start, f.generation, std::vector<Range>{}).first->second;
  // Another generation took the entry meanwhile: what was copied here is not
  // its bytes.
  if (entry.first != f.generation) return;
  detail::merge_interval(entry.second, a, b);
}

bool touches(usize from, usize to) noexcept { return g_finals.may_meet(from, to); }

bool in_class(Class cls, usize at) { return g_finals.in_class(cls, at); }

void end(usize from, usize to, Ended) {
  if (!touches(from, to)) return;
  if (!any_meeting(from, to)) return;
  (void)g_finals.remove_overlapping(from, to);
}

void end_origin(Class cls, usize origin, Ended) { (void)g_finals.remove_origin(cls, origin); }

u64 make(Class cls, usize start, usize end_, usize origin, const char*) {
  const u64 generation = g_generation.fetch_add(1, std::memory_order_relaxed);
  (void)g_finals.insert_replacing(std::make_shared<const Final>(Final{start, end_, generation, cls, origin}));
  return generation;
}

void written(usize at, usize len, bool copy_back) {
  if (len == 0) return;
  const Ended why = copy_back ? Ended::CopiedBack : Ended::Written;
  end(at, add_sat(at, len), why);
  if (const auto bound = streamed::alias(at)) end(*bound, add_sat(*bound, len), why);
}

void remapped(usize, usize) noexcept {}

}  // namespace larp::gpu::finals

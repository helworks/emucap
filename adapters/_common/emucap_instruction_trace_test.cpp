#include <atomic>
#include <cassert>
#include <cstdlib>
#include <limits>
#include <new>
#include <thread>
#include "emucap_instruction_trace.h"

static std::atomic<bool> reject_allocations{false};
void* operator new(std::size_t size) {
  if (reject_allocations.load()) throw std::bad_alloc();
  if (void* p = std::malloc(size ? size : 1)) return p;
  throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
using namespace emucap_trace;
static Point point(uint64_t actor, uint64_t issue, Kind kind) {
  Point p;
  p.kind = kind; p.request = 17; p.actor = actor; p.birth = 4;
  p.issue = issue; p.pc = 0x1000 + issue * 4;
  p.has_actor = p.has_issue = p.has_pc = true;
  return p;
}
int main() {
  Buffer<3> trace;
  assert(trace.record(point(1, 1, Kind::instruction_begin)).state == RecordState::disabled);
  assert(trace.read(3).events.empty());
  assert(trace.configure(true));
  Point a = point(1, 7, Kind::instruction_begin);
  a.has_native_sequence = true; a.native_sequence = 91;
  const auto first = trace.record(a);
  assert(first.sequence == 1 && first.epoch == 1);
  Point b = point(2, 5, Kind::instruction_complete);
  b.has_cause = true; b.cause = 0x1234;
  assert(trace.record(b).sequence == 2);
  auto s = trace.read(3);
  assert(s.epoch == 1 && s.total == 2 && s.overwritten == 0 && s.omitted == 0);
  assert(s.events[0].point.native_sequence == 91 && s.events[1].point.cause == 0x1234);
  assert(!s.events[1].point.has_native_sequence); // Never synthesize native ordering.
  assert(s.events[0].point.kind == Kind::instruction_begin); // Begin is not retirement.
  assert(trace.configure(false));
  assert(trace.record(a).state == RecordState::disabled);
  s = trace.read(1);
  assert(!s.enabled && s.total == 2 && s.events[0].sequence == 2 && s.omitted == 1);
  assert(trace.configure(true));
  assert(trace.read(3).epoch == 2 && trace.read(3).events.empty());
  // Configuring and recording cannot allocate, even when the ring wraps.
  reject_allocations = true;
  assert(trace.configure(true));
  for (uint64_t i = 1; i <= 7; ++i) {
    auto result = trace.record(point(1, i, Kind::instruction_complete));
    assert(result.sequence == i && result.epoch == 3 && result.history_lost == (i > 3));
  }
  reject_allocations = false;
  s = trace.read(std::numeric_limits<size_t>::max());
  assert(s.epoch == 3 && s.total == 7 && s.overwritten == 4 && s.omitted == 4);
  assert(s.events.size() == 3 && s.events.front().sequence == 5 && s.events.back().sequence == 7);
  s = trace.read(2);
  assert(s.events.size() == 2 && s.events.front().sequence == 6 && s.omitted == 5);
  auto metadata = trace.read(0);
  assert(metadata.events.empty() && metadata.omitted == 7 && metadata.total == 7);
  // Failure while building an observation must preserve the complete prior history.
  bool failed = false;
  reject_allocations = true;
  try { (void)trace.read(3); } catch (const std::bad_alloc&) { failed = true; }
  reject_allocations = false;
  assert(failed && trace.read(3).events.front().sequence == 5);
  Point unknown;
  unknown.kind = Kind::fault;
  trace.record(unknown);
  s = trace.read(1);
  assert(!s.events[0].point.has_actor && !s.events[0].point.has_pc && !s.events[0].point.has_issue);
  // Multiple real host writers: sequence uniqueness is storage consistency, not guest causality.
  Buffer<512> concurrent;
  assert(concurrent.configure(true));
  std::array<std::thread, 4> threads;
  for (uint64_t actor = 1; actor <= 4; ++actor)
    threads[actor - 1] = std::thread([&, actor] {
      for (uint64_t issue = 1; issue <= 100; ++issue)
        assert(concurrent.record(point(actor, issue, Kind::instruction_begin)).state == RecordState::recorded);
    });
  for (auto& thread : threads) thread.join();
  s = concurrent.read(512);
  assert(s.total == 400 && s.events.size() == 400 && s.overwritten == 0);
  std::array<uint64_t, 4> last{};
  for (size_t i = 0; i < s.events.size(); ++i) {
    const auto& e = s.events[i];
    assert(e.sequence == i + 1 && e.point.actor >= 1 && e.point.actor <= 4);
    assert(e.point.issue == ++last[e.point.actor - 1]);
    assert(e.point.birth == 4 && e.point.request == 17);
  }
  for (auto count : last) assert(count == 100);
  return 0;
}

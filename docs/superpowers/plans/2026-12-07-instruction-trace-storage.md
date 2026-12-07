# Instruction Trace Storage Implementation Plan

> **For agentic workers:** Use superpowers:subagent-driven-development for native adapter tasks; root owns shared storage and Producer integration. No adapter edits shared files.

**Goal:** Provide bounded, allocation-free-on-append storage for native instruction observations without inventing retirement or causal authority.

**Architecture:** Native hooks supply actor birth, issue identity, PC and causal metadata. A short storage mutex makes snapshots coherent; it never spans guest callbacks or scheduler waits. Existing public methods remain unchanged until native integrations pass their own gates.

**Tech Stack:** C++17 header-only helper, native C++ tests, Linux c++ and sanitizers.

## Isolated first increment

- [x] Copy only the test below into a new Linux scratch directory and compile it before the new header exists. Preserve the expected missing-header failure; this is new-feature RED, not a reproduced Guest defect.
- [x] Add the exact header below; run `c++ -std=c++17 -pthread -Wall -Wextra -Werror emucap_instruction_trace_test.cpp -o trace-test && ./trace-test`. Expected exit 0, all assertions enabled.
- [x] Run the same test with `-fsanitize=undefined -fno-omit-frame-pointer`. Expected exit 0; preserve stdout/stderr and input hashes.
- [x] Review event semantics against the approved design and native adapters. No empty/native metadata fabrication; no trace capability promotion.
- [x] Integrate only the new header/test/runner after review, preserving current Producer CPP/header and qualified native binaries. A subsequent native integration plan must bind actual hooks and deferred ACK; it is not replaced by this storage test.

Production target: `/home/helena/dev/helworks-emu/emucap/adapters/_common/emucap_instruction_trace.h`.
Test target: `/home/helena/dev/helworks-emu/emucap/adapters/_common/emucap_instruction_trace_test.cpp`.

## Exact production source

```cpp
// Bounded observation storage. Native hooks supply all execution authority.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <type_traits>
#include <vector>

namespace emucap_trace {
enum class Kind : uint8_t {
  instruction_begin, instruction_complete, blocked, woken,
  actor_created, actor_retired, fault, cancel_requested, cancelled,
  stop_requested, stop_ack
};
// IDs are native, process-local identities, not guest snapshot data. A ring sequence
// is observation order only: it does not invent retirement or a causal dependency.
struct Point {
  Kind kind = Kind::instruction_begin;
  uint64_t request = 0, actor = 0, birth = 0, issue = 0, pc = 0;
  uint64_t native_sequence = 0, cause = 0;
  bool has_actor = false, has_issue = false, has_pc = false;
  bool has_native_sequence = false, has_cause = false;
};
struct Event { uint64_t sequence = 0; Point point; };
static_assert(std::is_trivially_copyable<Event>::value, "hot-path records must not allocate");
enum class RecordState { disabled, recorded, sequence_exhausted };
struct Recorded {
  RecordState state = RecordState::disabled;
  uint64_t epoch = 0, sequence = 0;
  bool history_lost = false;
};
struct Snapshot {
  bool enabled = false, sequence_exhausted = false;
  uint64_t epoch = 0, total = 0, overwritten = 0, omitted = 0;
  std::vector<Event> events;
};

// No callbacks, native waits or allocations occur while appending. The short
// lock protects observation storage only; callers must not use it as a guest gate.
template <size_t Capacity> class Buffer {
  static_assert(Capacity > 0, "trace capacity must be positive");
public:
  bool configure(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!enabled) { enabled_ = false; return true; }
    if (epoch_ == std::numeric_limits<uint64_t>::max()) return false;
    ++epoch_;
    head_ = size_ = 0;
    total_ = overwritten_ = 0;
    exhausted_ = false;
    enabled_ = true;
    return true;
  }
  Recorded record(const Point& point) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (exhausted_) return {RecordState::sequence_exhausted, epoch_, 0, true};
    if (!enabled_) return {RecordState::disabled, epoch_, 0, false};
    if (total_ == std::numeric_limits<uint64_t>::max()) {
      enabled_ = false;
      exhausted_ = true;
      return {RecordState::sequence_exhausted, epoch_, 0, true};
    }
    if (size_ == Capacity) {
      head_ = (head_ + 1) % Capacity;
      --size_;
      ++overwritten_;
    }
    const uint64_t sequence = ++total_;
    entries_[(head_ + size_) % Capacity] = {sequence, point};
    ++size_;
    return {RecordState::recorded, epoch_, sequence, overwritten_ != 0};
  }
  Snapshot read(size_t wanted) const {
    Snapshot result;
    // Allocate before taking the storage lock. Native append never waits on allocation.
    result.events.reserve(std::min(wanted, Capacity));
    std::lock_guard<std::mutex> lock(mutex_);
    result.enabled = enabled_;
    result.sequence_exhausted = exhausted_;
    result.epoch = epoch_;
    result.total = total_;
    result.overwritten = overwritten_;
    wanted = std::min(wanted, size_);
    result.omitted = total_ - wanted;
    for (size_t i = size_ - wanted; i < size_; ++i)
      result.events.push_back(entries_[(head_ + i) % Capacity]);
    return result;
  }
private:
  mutable std::mutex mutex_;
  std::array<Event, Capacity> entries_{};
  size_t head_ = 0, size_ = 0;
  uint64_t epoch_ = 0, total_ = 0, overwritten_ = 0;
  bool enabled_ = false, exhausted_ = false;
};
} // namespace emucap_trace
```

## Exact test source

```cpp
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
```

Verification: normal and UBSan exit 0; independent review approved storage scope. Integrated header SHA-256 `aa570dee533fe8ee17499daf74bbed3259b99c65af5c62bb7009ea49e2760247`; test `ab3fc255a0350576b901ad3f419161002537c76a236f39d10ec686d7abb3777b`. UINT64 exhaustion guards are source-reviewed, not dynamically exercised. Producer integration remains a separate pending increment.

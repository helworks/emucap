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

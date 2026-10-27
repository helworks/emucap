// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <algorithm>
#include <condition_variable>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <optional>
namespace emucap_rpcs3 {
// Development-only contract. Not included by the active native bridge.
class DeterministicScheduler {
public:
  using Id = uint64_t;
  struct Position { uint64_t tick; Id actor; uint64_t sequence; };
  struct DeviceEvent { uint64_t domain, id, deadline; };
  using SemanticWords = std::vector<std::pair<std::string, uint64_t>>;
  enum class Wake { deadline, signal, cancelled };
  enum class Tick { running, handoff, cancelled };
  static constexpr uint64_t forever = std::numeric_limits<uint64_t>::max();
  explicit DeterministicScheduler(uint64_t quantum = 4) : quantum_(quantum) {
    if (!quantum) { cancelled_ = true; error_ = "zero quantum"; }
  }
  // Creation is a causal guest operation. Reserve before starting its host thread;
  // once started, only the currently scheduled actor may create another actor.
  bool reserve(Id id, int priority = 1001, bool runnable = true) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!id || actors_.count(id)) return fail("invalid or duplicate actor ID");
    if (started_ && !owned(active_)) return fail("creation outside scheduled actor");
    auto it = actors_.emplace(id, Actor{priority}).first;
    if (!runnable) it->second.phase = Phase::dormant;
    ++sequence_;
    return true;
  }
  bool make_runnable(Id id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (started_ && now_ && !owned(active_) && (!active_ || actors_.at(active_).thread != std::thread::id{}))
      return fail("native wake outside scheduled actor");
    auto it = actors_.find(id);
    if (it == actors_.end()) return fail("unknown native runnable actor");
    if (it->second.phase == Phase::dormant || it->second.phase == Phase::blocked) {
      if (it->second.join_target && actors_.at(it->second.join_target).phase != Phase::done) return true;
      it->second.phase = Phase::ready;
      it->second.deadline = forever;
      it->second.reason = Wake::signal;
      ++sequence_;
    }
    return true;
  }
  bool is_owner(Id id) const { std::lock_guard<std::mutex> lock(mutex_); return !cancelled_ && owned(id); }
  bool requires_handoff(Id id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto actor = actors_.find(id);
    return !cancelled_ && actor != actors_.end() && native_admission_ && !actor->second.cleanup &&
      std::find(native_window_.begin(), native_window_.end(), id) == native_window_.end();
  }
  Position position() const { std::lock_guard<std::mutex> lock(mutex_); return {now_, active_, sequence_}; }
  SemanticWords semantic_words() const {
    std::lock_guard<std::mutex> lock(mutex_);
    SemanticWords words;
    auto put = [&](std::string key, uint64_t value) { words.emplace_back(std::move(key), value); };
    put("scheduler.format", 1); put("scheduler.tick", now_); put("scheduler.actor", active_);
    put("scheduler.sequence", sequence_); put("scheduler.quantum", quantum_);
    put("scheduler.started", started_); put("scheduler.cancelled", cancelled_);
    put("scheduler.transaction.actor", transition_); put("scheduler.native_admission", native_admission_);
    put("scheduler.native_queue.count", native_queue_.size());
    for (size_t i = 0; i < native_queue_.size(); ++i) put("scheduler.native_queue." + std::to_string(i), native_queue_[i]);
    put("scheduler.native_window.count", native_window_.size());
    for (size_t i = 0; i < native_window_.size(); ++i) put("scheduler.native_window." + std::to_string(i), native_window_[i]);
    put("scheduler.pending_deadlines.count", due_.size());
    for (size_t i = 0; i < due_.size(); ++i) put("scheduler.pending_deadlines." + std::to_string(i), due_[i]);
    auto device_words = [&](const std::string& prefix, const auto& events) {
      put(prefix + ".count", events.size());
      size_t i = 0;
      for (const auto& event : events) {
        const auto key = prefix + "." + std::to_string(i++);
        put(key + ".domain", event.domain); put(key + ".id", event.id); put(key + ".deadline", event.deadline);
      }
    };
    std::vector<DeviceEvent> programmed;
    for (const auto& event : devices_) programmed.push_back(event.second);
    device_words("scheduler.device_events", programmed);
    device_words("scheduler.pending_device_events", due_devices_);
    device_words("scheduler.delivering_device_events", delivering_devices_);
    put("scheduler.device_delegate.source", delegate_source_);
    put("scheduler.device_delegate.phase", delegate_phase_);
    put("scheduler.device_delegate.domain", delegate_event_.domain);
    put("scheduler.device_delegate.id", delegate_event_.id);
    put("scheduler.device_delegate.deadline", delegate_event_.deadline);
    put("scheduler.actors.count", actors_.size());
    for (const auto& item : actors_) {
      const auto prefix = "scheduler.actor." + std::to_string(item.first) + ".";
      const auto& actor = item.second;
      put(prefix + "id", item.first); put(prefix + "priority", static_cast<uint64_t>(static_cast<int64_t>(actor.priority)));
      put(prefix + "phase", static_cast<uint64_t>(actor.phase)); put(prefix + "remaining", actor.remaining);
      put(prefix + "deadline", actor.deadline); put(prefix + "wake_result", static_cast<uint64_t>(actor.reason));
      put(prefix + "join_target", actor.join_target); put(prefix + "cleanup", actor.cleanup);
    }
    put("scheduler.error.length", error_.size());
    for (size_t i = 0; i < error_.size(); ++i) put("scheduler.error." + std::to_string(i), static_cast<unsigned char>(error_[i]));
    return words;
  }
  // Native LV2 owns the physical two-PPE admission window. Publish it under
  // g_mutex, without waiting here or calling native code under this mutex.
  bool native_window(const std::vector<Id>& ids) {
    if (ids.size() > 2) { std::lock_guard<std::mutex> lock(mutex_); return fail("native PPE window exceeds two slots"); }
    return native_run_queue(ids);
  }
  bool native_run_queue(const std::vector<Id>& ids) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (started_ && now_ && !owned(active_) && (!active_ || actors_.at(active_).thread != std::thread::id{}))
      return fail("native queue mutation outside scheduled actor");
    for (size_t i = 0; i < ids.size(); ++i) {
      if (!actors_.count(ids[i])) return fail("unknown actor in native PPE window");
      if (std::find(ids.begin(), ids.begin() + i, ids[i]) != ids.begin() + i) return fail("duplicate native PPE slot");
    }
    native_queue_ = ids;
    native_window_.assign(ids.begin(), ids.begin() + std::min<size_t>(2, ids.size()));
    native_admission_ = true;
    ++sequence_;
    return true;
  }
  // Native integration splits the transaction: charge while the CPU actor is
  // active, rotate/unregister native CPU state, commit handoff, then declare its
  // logical SafeWait. await() itself does not mutate emulated scheduler state.
  Tick charge(Id id, uint64_t ticks = 1) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return Tick::cancelled;
    if (!owned(id)) { fail("instruction outside scheduled actor"); return Tick::cancelled; }
    if (ticks > forever - now_) { fail("emulated clock overflow"); return Tick::cancelled; }
    now_ += ticks;
    ++sequence_;
    expire();
    auto& actor = actors_.at(id);
    if (ticks < actor.remaining) { actor.remaining -= ticks; return Tick::running; }
    actor.remaining = 0;
    return Tick::handoff;
  }
  bool begin_handoff(Id id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(id)) return fail("handoff outside scheduled actor");
    actors_.at(id).phase = Phase::ready;
    ++sequence_;
    dispatch(id);
    return true;
  }
  bool await(Id id) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    auto it = actors_.find(id);
    if (it == actors_.end() || it->second.thread != std::this_thread::get_id())
      return fail("native wait outside actor thread");
    return await_turn(id, lock);
  }
  // Native sleep registration has finished and host locks are released. Keep
  // the current actor's transaction lease while delivering any newly due LV2
  // wakeups, then commit_wait before declaring a cooperative SafeWait.
  bool prepare_wait(Id id, uint64_t deadline = forever) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(id) || transition_) return fail("invalid native wait transaction");
    transition_ = id;
    auto& actor = actors_.at(id);
    actor.phase = Phase::blocked;
    actor.deadline = deadline;
    actor.reason = Wake::cancelled;
    ++sequence_;
    advance_idle_clock();
    expire();
    return true;
  }
  // Device deadlines are guest operations. The actual native owner services
  // callbacks outside this mutex while retaining its transaction lease.
  bool set_device_event(Id source, DeviceEvent event) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(source) || !event.domain || !event.id || event.deadline == forever)
      return fail("invalid logical device event registration");
    const auto key = std::make_pair(event.domain, event.id);
    const auto found = devices_.find(key);
    if (found != devices_.end() && found->second.deadline == event.deadline) return true;
    devices_[key] = event; ++sequence_; expire_devices(); return true;
  }
  std::vector<DeviceEvent> device_events(uint64_t domain) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<DeviceEvent> result;
    for (const auto& item : devices_) if (item.second.domain == domain) result.push_back(item.second);
    return result;
  }
  bool cancel_device_event(Id source, uint64_t domain, uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(source)) return fail("logical device cancellation outside owner");
    bool changed = devices_.erase({domain, id}) != 0;
    const auto size = due_devices_.size();
    due_devices_.erase(std::remove_if(due_devices_.begin(), due_devices_.end(),
      [&](const DeviceEvent& e) { return e.domain == domain && e.id == id; }), due_devices_.end());
    if (changed || size != due_devices_.size()) ++sequence_;
    // A native callback already taken for delivery remains represented until
    // its real completion. Cancellation never fabricates an acknowledgement.
    return true;
  }
  bool drain_device_events(Id source, std::vector<DeviceEvent>& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(source) || !delivering_devices_.empty()) return fail("invalid logical device delivery transaction");
    delivering_devices_ = std::move(due_devices_); due_devices_.clear();
    out = delivering_devices_;
    if (!out.empty()) ++sequence_;
    return true;
  }
  bool complete_device_event(Id source, const DeviceEvent& event) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(source) || delivering_devices_.empty()) return fail("logical device completion without delivery");
    const auto& expected = delivering_devices_.front();
    if (expected.domain != event.domain || expected.id != event.id || expected.deadline != event.deadline)
      return fail("logical device completion order mismatch");
    if (delegate_phase_ && (delegate_source_ != source || delegate_phase_ != 3))
      return fail("logical device completed before actual auxiliary owner returned");
    delegate_source_ = 0; delegate_phase_ = 0; delegate_event_ = {}; delegate_thread_ = {};
    delivering_devices_.erase(delivering_devices_.begin()); ++sequence_; return true;
  }
  bool delegate_device_event(Id source, const DeviceEvent& event) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(source) || delegate_phase_ || delivering_devices_.empty() || !same_event(delivering_devices_.front(), event))
      return fail("invalid auxiliary device delegation");
    delegate_source_ = source; delegate_event_ = event; delegate_phase_ = 1; ++sequence_; return true;
  }
  bool enter_device_delegate(Id source, const DeviceEvent& event) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (active_ != source || delegate_source_ != source || delegate_phase_ != 1 ||
        !same_event(delegate_event_, event) || actors_.at(source).thread == std::this_thread::get_id())
      return fail("invalid actual auxiliary device entry");
    delegate_thread_ = std::this_thread::get_id(); delegate_phase_ = 2; ++sequence_; return true;
  }
  bool leave_device_delegate(Id source, const DeviceEvent& event) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(source) || delegate_source_ != source || delegate_phase_ != 2 || !same_event(delegate_event_, event))
      return fail("invalid actual auxiliary device return");
    delegate_thread_ = {}; delegate_phase_ = 3; ++sequence_; return true;
  }
  struct ActualDelegate {
    Id source;
    DeviceEvent event;
    uint64_t tick,sequence;
  };
  // Trusted, observational query of the REAL current physical delegate. Never
  // reconstruct an event from the caller's expected native task descriptor.
  std::optional<ActualDelegate> actual_device_delegate() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if(cancelled_||delegate_phase_!=2||!owned(delegate_source_))return {};
    return ActualDelegate{delegate_source_,delegate_event_,now_,sequence_};
  }
  bool advance_device_wait(Id source, bool& ready) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(source) || transition_ != source || !delivering_devices_.empty())
      return fail("logical device idle advance outside wait transaction");
    advance_idle_clock(); expire(); ready = has_ready_actor(); return true;
  }
  bool drain_deadlines(Id source, std::vector<Id>& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(source)) return fail("native deadline delivery outside actor transaction");
    out = std::move(due_);
    due_.clear();
    if (!out.empty()) ++sequence_;
    return true;
  }
  bool commit_wait(Id id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(id) || transition_ != id) return fail("invalid native wait commit");
    if (!due_devices_.empty() || !delivering_devices_.empty()) return fail("native wait committed with unserviced logical devices");
    transition_ = 0;
    ++sequence_;
    dispatch(id);
    return true;
  }
  Wake wake_reason(Id id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = actors_.find(id);
    return !cancelled_ && owned(id) && it != actors_.end() ? it->second.reason : Wake::cancelled;
  }
  bool cleanup_actor(Id id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(id)) return fail("cleanup registration outside actor");
    actors_.at(id).cleanup = true;
    ++sequence_;
    return true;
  }
  bool prepare_join(Id id, Id target) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (cancelled_) return false;
      if (!owned(id) || id == target || !actors_.count(target)) return fail("invalid native join dependency");
      actors_.at(id).join_target = target;
    }
    if (!prepare_wait(id)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (actors_.at(target).phase == Phase::done) {
      auto& actor = actors_.at(id);
      actor.join_target = 0;
      actor.phase = Phase::ready;
      actor.reason = Wake::signal;
    }
    return true;
  }
  bool start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (started_ || actors_.empty()) return fail("invalid scheduler start");
    started_ = true;
    ++sequence_;
    dispatch(0);
    return true;
  }
  // Run only on the actor's native thread, after releasing creator/IDM locks.
  bool enter(Id id) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    auto it = actors_.find(id);
    if (it == actors_.end() || it->second.phase == Phase::done) return fail("unknown actor entry");
    auto& actor = it->second;
    if (actor.thread != std::thread::id{} && actor.thread != std::this_thread::get_id())
      return fail("actor entered by another native thread");
    actor.thread = std::this_thread::get_id();
    return await_turn(id, lock);
  }
  bool step(Id id, uint64_t ticks = 1) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(id)) return fail("instruction outside scheduled actor");
    if (ticks > forever - now_) return fail("emulated clock overflow");
    now_ += ticks;
    ++sequence_;
    expire();
    auto& actor = actors_.at(id);
    if (ticks < actor.remaining) { actor.remaining -= ticks; return true; }
    actor.phase = Phase::ready;
    dispatch(id);
    return await_turn(id, lock);
  }
  bool finish(Id id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(id)) return fail("retirement outside scheduled actor");
    actors_.at(id).phase = Phase::done;
    for (auto& item : actors_) {
      if (item.second.join_target == id) {
        item.second.join_target = 0;
        item.second.phase = Phase::ready;
        item.second.reason = Wake::signal;
      }
    }
    ++sequence_;
    dispatch(id);
    return true;
  }
  // The caller registers its logical waiter and releases host locks before this
  // handoff. It must not inspect/consume the result until wait returns permission.
  Wake wait(Id id, uint64_t deadline = forever) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (cancelled_) return Wake::cancelled;
    if (!owned(id)) { fail("wait outside scheduled actor"); return Wake::cancelled; }
    if (deadline != forever && deadline <= now_) return Wake::deadline;
    auto& actor = actors_.at(id);
    actor.phase = Phase::blocked;
    actor.deadline = deadline;
    actor.reason = Wake::cancelled;
    ++sequence_;
    dispatch(id);
    if (!await_turn(id, lock)) return Wake::cancelled;
    return actor.reason;
  }
  bool wake(Id source, Id target) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return false;
    if (!owned(source)) return fail("signal outside scheduled actor");
    auto it = actors_.find(target);
    if (it == actors_.end()) return fail("unknown signal target");
    auto& actor = it->second;
    if (actor.phase != Phase::blocked) return false;
    if (actor.join_target && actors_.at(actor.join_target).phase != Phase::done) return true;
    actor.phase = Phase::ready;
    actor.reason = Wake::signal;
    actor.deadline = forever;
    ++sequence_;
    return true;
  }
  void cancel() {
    std::lock_guard<std::mutex> lock(mutex_);
    cancelled_ = true;
    active_ = 0;
    cv_.notify_all();
  }
  uint64_t now() const { std::lock_guard<std::mutex> lock(mutex_); return now_; }
  std::string error() const { std::lock_guard<std::mutex> lock(mutex_); return error_; }
private:
  enum class Phase : uint64_t { dormant = 0, ready = 1, running = 2, blocked = 3, done = 4 };
  struct Actor {
    explicit Actor(int p) : priority(p) {}
    int priority;
    Phase phase = Phase::ready;
    std::thread::id thread;
    uint64_t deadline = forever, remaining = 0;
    Id join_target = 0;
    bool cleanup = false;
    Wake reason = Wake::cancelled;
  };
  bool owned(Id id) const {
    auto it = actors_.find(id);
    const bool physical = delegate_phase_ == 2 && delegate_source_ == id
      ? delegate_thread_ == std::this_thread::get_id()
      : it != actors_.end() && it->second.thread == std::this_thread::get_id();
    return started_ && active_ == id && it != actors_.end() &&
        (it->second.phase == Phase::running || transition_ == id) && physical;
  }
  static bool same_event(const DeviceEvent& a, const DeviceEvent& b) {
    return a.domain == b.domain && a.id == b.id && a.deadline == b.deadline;
  }
  bool fail(const char* error) {
    error_ = error;
    cancelled_ = true;
    active_ = 0;
    cv_.notify_all();
    return false;
  }
  bool await_turn(Id id, std::unique_lock<std::mutex>& lock) {
    cv_.wait(lock, [&] { return cancelled_ || (started_ && active_ == id); });
    return !cancelled_;
  }
  void expire() {
    expire_devices();
    std::vector<std::pair<uint64_t, Id>> expired;
    for (const auto& item : actors_) {
      const auto& actor = item.second;
      if (actor.phase == Phase::blocked && actor.deadline != forever && actor.deadline <= now_) {
        expired.emplace_back(actor.deadline, item.first);
      }
    }
    std::sort(expired.begin(), expired.end());
    for (const auto& item : expired) {
      auto& actor = actors_.at(item.second);
      actor.phase = Phase::ready;
      actor.deadline = forever;
      actor.reason = Wake::deadline;
      due_.push_back(item.second);
    }
  }
  bool has_ready_actor() const {
    for (const auto& item : actors_) {
      if (item.second.phase != Phase::ready) continue;
      if (!native_admission_ || item.second.cleanup ||
          std::find(native_window_.begin(), native_window_.end(), item.first) != native_window_.end()) return true;
    }
    return false;
  }
  void advance_idle_clock() {
    if (has_ready_actor() || !due_devices_.empty() || !delivering_devices_.empty()) return;
    uint64_t next = forever;
    for (const auto& item : actors_)
      if (item.second.phase == Phase::blocked) next = std::min(next, item.second.deadline);
    for (const auto& item : devices_) next = std::min(next, item.second.deadline);
    if (next != forever) now_ = std::max(now_, next);
  }
  void expire_devices() {
    for (auto it = devices_.begin(); it != devices_.end();) {
      if (it->second.deadline <= now_) { due_devices_.push_back(it->second); it = devices_.erase(it); }
      else ++it;
    }
    std::sort(due_devices_.begin(), due_devices_.end(), [](const DeviceEvent& a, const DeviceEvent& b) {
      if (a.deadline != b.deadline) return a.deadline < b.deadline;
      if (a.domain != b.domain) return a.domain < b.domain;
      return a.id < b.id;
    });
  }
  void dispatch(Id cursor) {
    active_ = 0;
    auto first = actors_.end(), next = actors_.end();
    auto choose = [&] {
      if (native_admission_) {
        for (auto it = actors_.begin(); it != actors_.end(); ++it) {
          if (it->second.cleanup && it->second.phase == Phase::ready) {
            first = next = it;
            return;
          }
        }
        // Preserve LV2 FIFO/priority order. A ready actor outside these slots
        // remains natively suspended and cannot own a guest-execution token.
        for (Id id : native_window_) {
          auto it = actors_.find(id);
          if (it->second.phase != Phase::ready) continue;
          if (first == actors_.end()) first = it;
          if (id != cursor && next == actors_.end()) next = it;
        }
        return;
      }
      int priority = std::numeric_limits<int>::max();
      for (auto it = actors_.begin(); it != actors_.end(); ++it) {
        if (it->second.phase != Phase::ready) continue;
        if (first == actors_.end() || it->second.priority < priority) {
          first = next = actors_.end();
          priority = it->second.priority;
        }
        if (it->second.priority != priority) continue;
        if (first == actors_.end()) first = it;
        if (next == actors_.end() && it->first > cursor) next = it;
      }
    };
    choose();
    if (first == actors_.end()) {
      uint64_t deadline = forever;
      for (const auto& item : actors_)
        if (item.second.phase == Phase::blocked && item.second.deadline < deadline)
          deadline = item.second.deadline;
      if (deadline != forever) {
        now_ = deadline;
        expire();
        choose();
      }
    }
    auto selected = next != actors_.end() ? next : first;
    if (selected != actors_.end()) {
      active_ = selected->first;
      selected->second.phase = Phase::running;
      selected->second.remaining = quantum_;
    }
    cv_.notify_all();
  }
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::map<Id, Actor> actors_;
  std::vector<Id> native_window_;
  std::vector<Id> native_queue_;
  std::vector<Id> due_;
  std::map<std::pair<uint64_t, uint64_t>, DeviceEvent> devices_;
  std::vector<DeviceEvent> due_devices_, delivering_devices_;
  Id delegate_source_ = 0;
  uint64_t delegate_phase_ = 0;
  DeviceEvent delegate_event_{};
  std::thread::id delegate_thread_{}; // Binding only; never guest semantic words.
  uint64_t quantum_, now_ = 0, sequence_ = 0;
  Id active_ = 0, transition_ = 0;
  bool started_ = false, cancelled_ = false, native_admission_ = false;
  std::string error_;
};
}

// Cooperative quiescence, independent of upstream cpu_flag::wait and host deadlines.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace emucap_rpcs3 {

// Opt in only around audited logical waits after registration and lock release.
// The low-level native sleep may then acknowledge safety; surrounding code stays active.
class LogicalWait {
public:
  LogicalWait() { ++depth_; }
  ~LogicalWait() { --depth_; }
  LogicalWait(const LogicalWait&) = delete;
  LogicalWait& operator=(const LogicalWait&) = delete;
  static bool active() { return depth_ != 0; }
private:
  inline static thread_local unsigned depth_ = 0;
};

// Actors must cover every guest-visible mutation. Register before beginning work, checkpoint
// only after releasing host locks, and keep the Actor alive until all such work has ended.
// A safe wait may be declared ONLY after waiter registration/cleanup and releasing host locks.
// end_safe_wait must run before consuming a signal, timeout or writing guest state. Host I/O
// that writes guest buffers is active work; merely entering an OS wait does not make it safe.
class PauseCoordinator {
  enum class State { running, parked, safe_wait };
public:
  class Actor {
  public:
    explicit Actor(PauseCoordinator& pause) : pause_(pause), owner_(std::this_thread::get_id()) {
      std::unique_lock<std::mutex> lock(pause_.mutex_);
      pause_.actors_.emplace(this, State::parked);
      pause_.cv_.notify_all();
      allowed_ = activate(lock);
    }
    ~Actor() {
      std::lock_guard<std::mutex> lock(pause_.mutex_);
      pause_.actors_.erase(this);
      pause_.cv_.notify_all();
    }
    Actor(const Actor&) = delete;
    Actor& operator=(const Actor&) = delete;
    explicit operator bool() const { return allowed_; }

    bool checkpoint() {
      if (!owned()) return false;
      std::unique_lock<std::mutex> lock(pause_.mutex_);
      if (pause_.actors_.at(this) != State::running) return false;
      pause_.actors_.at(this) = State::parked;
      pause_.cv_.notify_all();
      return activate(lock);
    }
    bool begin_safe_wait() {
      if (!owned()) return false;
      std::lock_guard<std::mutex> lock(pause_.mutex_);
      if (pause_.cancelled_ || pause_.actors_.at(this) != State::running) return false;
      pause_.actors_.at(this) = State::safe_wait;
      pause_.cv_.notify_all();
      return true;
    }
    bool end_safe_wait() {
      if (!owned()) return false;
      std::unique_lock<std::mutex> lock(pause_.mutex_);
      if (pause_.actors_.at(this) != State::safe_wait) return false;
      return activate(lock);
    }
  private:
    bool owned() const { return owner_ == std::this_thread::get_id(); }
    bool activate(std::unique_lock<std::mutex>& lock) {
      pause_.cv_.wait(lock, [&] { return !pause_.paused_ || pause_.cancelled_; });
      if (pause_.cancelled_) {
        allowed_ = false;
        return false;
      }
      pause_.actors_.at(this) = State::running;
      return true;
    }
    PauseCoordinator& pause_;
    const std::thread::id owner_;
    bool allowed_ = false;
  };

  uint64_t request_pause() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) return 0;
    if (!paused_) {
      paused_ = true;
      ++generation_;
    }
    cv_.notify_all();
    return generation_;
  }
  bool wait_until_quiescent(uint64_t generation) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [&] {
      return cancelled_ || !paused_ || generation != generation_ || quiescent();
    });
    return valid_generation(generation) && quiescent();
  }
  bool is_quiescent(uint64_t generation) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return valid_generation(generation) && quiescent();
  }
  size_t actor_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return actors_.size();
  }
  bool resume(uint64_t generation) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!valid_generation(generation)) return false;
    paused_ = false;
    cv_.notify_all();
    return true;
  }
  void cancel() {
    std::lock_guard<std::mutex> lock(mutex_);
    cancelled_ = true;
    cv_.notify_all();
  }
private:
  bool valid_generation(uint64_t generation) const {
    return !cancelled_ && paused_ && generation == generation_;
  }
  bool quiescent() const {
    for (const auto& actor : actors_)
      if (actor.second == State::running) return false;
    return true;
  }
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::map<const Actor*, State> actors_;
  uint64_t generation_ = 0;
  bool paused_ = false, cancelled_ = false;
};
// Thread-local bridge for individually audited upstream checkpoint/wait sites. The scope
// belongs in the actor entry function, never a constructor called under an IDM/host lock.
class ThreadActor {
public:
  explicit ThreadActor(PauseCoordinator* pause, bool auxiliary = false)
      : previous_(current_), auxiliary_(auxiliary) {
    if (pause) actor_ = std::make_unique<PauseCoordinator::Actor>(*pause);
    current_ = this;
  }
  ~ThreadActor() { current_ = previous_; }
  ThreadActor(const ThreadActor&) = delete;
  ThreadActor& operator=(const ThreadActor&) = delete;
  explicit operator bool() const { return !actor_ || bool(*actor_); }
  static bool checkpoint() {
    return !current_ || !current_->actor_ || current_->actor_->checkpoint();
  }
  static bool checkpoint_auxiliary() {
    return !current_ || !current_->auxiliary_ || checkpoint();
  }
private:
  friend class SafeWait;
  inline static thread_local ThreadActor* current_ = nullptr;
  ThreadActor* previous_;
  bool auxiliary_;
  std::unique_ptr<PauseCoordinator::Actor> actor_;
};

// Only use at a verified logical/debug wait after registration and lock release. The
// native wait itself must not consume a signal or mutate guest state. finish() reacquires
// run permission before the caller examines its result, including spurious wakeups.
class SafeWait {
public:
  SafeWait() : actor_(ThreadActor::current_ ? ThreadActor::current_->actor_.get() : nullptr),
      permitted_(!actor_ || actor_->begin_safe_wait()) {}
  ~SafeWait() { finish(); }
  SafeWait(const SafeWait&) = delete;
  SafeWait& operator=(const SafeWait&) = delete;
  explicit operator bool() const { return permitted_; }
  bool finish() {
    if (!finished_) {
      finished_ = true;
      if (actor_ && permitted_) permitted_ = actor_->end_safe_wait();
    }
    return permitted_;
  }
private:
  PauseCoordinator::Actor* actor_;
  bool permitted_, finished_ = false;
};
} // namespace emucap_rpcs3

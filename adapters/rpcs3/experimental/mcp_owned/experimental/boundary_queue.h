// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "../host/emucap_rpcs3_replay.h"
#include "emucap_producer.h"
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace emucap_rpcs3 {
class BoundaryQueue {
public:
  using Position = emucap_rpcs3_replay::Position;
  class Outcome {
    bool ok_=false,committed_=false;
    emucap_producer::InputReceipt receipt_;
    std::shared_ptr<void> retained_; // Lifetime storage only, NEVER admission authority.
  public:
    Outcome(bool ok=false):ok_(ok){}
    bool ok()const noexcept{return ok_;}
    bool is_committed()const noexcept{return committed_;}
    static Outcome committed(const emucap_producer::InputReceipt& actual){
      Outcome result;
      if(actual.status==emucap_producer::InputStatus::committed&&actual.serial&&actual.target.storage&&
         actual.target.producer&&actual.target.backend&&actual.target.session){
        result.ok_=true;result.committed_=true;result.receipt_=actual;
      }
      return result;
    }
    template<class Lease> static Outcome committed(const emucap_producer::InputReceipt& actual,
                                                    std::shared_ptr<Lease> held) {
      auto result=committed(actual);
      if(result.is_committed())result.retained_=std::move(held);
      return result;
    }
    const emucap_producer::InputReceipt& receipt()const noexcept{return receipt_;}
  };
  using Action = std::function<Outcome(Position, std::string&)>;
  class Ticket {
  public:
    bool wait(Position& position, std::string& error) {
      std::unique_lock<std::mutex> lock(mutex_);
      condition_.wait(lock, [&] { return done_; });
      if (ok_) position = position_;
      error = error_;
      return ok_;
    }
    bool finished() const { std::lock_guard<std::mutex> lock(mutex_); return done_; }
  private:
    friend class BoundaryQueue;
    void finish(bool ok, Position position, std::string error) {
      std::lock_guard<std::mutex> lock(mutex_);
      ok_ = ok; position_ = position; error_ = std::move(error); done_ = true;
      condition_.notify_all();
    }
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    bool done_ = false, ok_ = false;
    Position position_{};
    std::string error_;
  };
  std::shared_ptr<Ticket> enqueue(Action action) {
    auto ticket = std::make_shared<Ticket>();
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_) ticket->finish(false, {}, "RPC boundary queue cancelled");
    else if (!action) ticket->finish(false, {}, "RPC boundary action is empty");
    else pending_.push_back({std::move(action), ticket});
    return ticket;
  }
  bool has_pending() const { std::lock_guard<std::mutex> lock(mutex_); return !pending_.empty(); }
  // The native scheduler owner calls this outside native/core/IDM locks. Requests
  // arriving during this batch wait for the next boundary. A rejected operation
  // fails its own ticket; it does not abort unrelated operations or guest work.
  bool execute(Position position, std::string& error) {
    size_t count;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (executing_) { error = "concurrent RPC boundary executor"; return false; }
      if (cancelled_) { error = "RPC boundary queue cancelled"; return false; }
      executing_ = true;
      count = pending_.size();
    }
    for (size_t index = 0; index < count; ++index) {
      Request request;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (cancelled_ || pending_.empty()) break;
        request = std::move(pending_.front()); pending_.pop_front();
      }
      std::string failure;
      Outcome outcome;
      try { outcome = request.action(position, failure); }
      catch (const std::exception& e) { failure = e.what(); }
      catch (...) { failure = "RPC boundary action threw an unknown exception"; }
      {
        std::lock_guard<std::mutex> lock(mutex_);
        // Cancellation never publishes completion while the callback still
        // owns its frozen lease or borrowed backend resources.
        bool ok=outcome.ok();
        if (cancelled_&&!outcome.is_committed()) { ok = false; failure = "RPC boundary queue cancelled"; }
        if (!ok && failure.empty()) failure = "RPC boundary action failed";
        request.ticket->finish(ok, position, std::move(failure));
      }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    executing_ = false;
    error.clear();
    return true;
  }
  void cancel() {
    std::lock_guard<std::mutex> lock(mutex_);
    cancelled_ = true;
    for (auto& request : pending_) request.ticket->finish(false, {}, "RPC boundary queue cancelled");
    pending_.clear();
  }
private:
  struct Request { Action action; std::shared_ptr<Ticket> ticket; };
  mutable std::mutex mutex_;
  std::deque<Request> pending_;
  bool executing_ = false, cancelled_ = false;
};
}

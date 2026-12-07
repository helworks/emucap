// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <mutex>
#include <tuple>
#include <thread>
#include <stdexcept>

namespace emucap_vita {
// Cooperative guest execution arbiter. Host condition variables only transport events;
// no host clock or timed wait participates in selecting guest outcomes.
class Scheduler {
    struct Entry {
        int priority = 0;
        uint64_t turn = 0;
        uint64_t deadline = UINT64_MAX;
        bool waiting = false;
        bool runnable = false;
        bool timed_out = false;
    };
    std::mutex mutex_;
    std::condition_variable cv_;
    std::map<int, Entry> entries_;
    int owner_ = 0;
    std::thread::id owner_host_;
    unsigned depth_ = 0;
    unsigned external_ = 0;
    uint64_t sequence_ = 0;
    std::atomic<uint64_t> cycles_{0};
    bool enabled_;

    int next_locked() {
        if (external_) return 0;
        auto pick = [&]() {
            int best = 0;
            for (auto &[id,e] : entries_)
                if (e.runnable && (!best ||
                    std::tie(e.priority,e.turn,id) < std::tie(entries_.at(best).priority,entries_.at(best).turn,best))) best=id;
            return best;
        };
        auto expire = [&]() {
            for (auto &[id,e] : entries_)
                if (!e.runnable && e.deadline != UINT64_MAX && e.deadline <= now_us()) {
                    e.runnable=true; e.timed_out=true; e.deadline=UINT64_MAX;
                }
        };
        expire();
        if (int best=pick()) return best;
        uint64_t earliest=UINT64_MAX;
        for (auto &[id,e] : entries_) earliest=std::min(earliest,e.deadline);
        if (earliest!=UINT64_MAX) {
            cycles_.store(std::max(cycles_.load(),earliest*333));
            expire();
        }
        return pick();
    }
public:
    explicit Scheduler(bool enabled) : enabled_(enabled) {}
    bool enabled() const { return enabled_; }
    uint64_t now_us() const { return cycles_.load()/333; }
    void add_ticks(uint64_t ticks) { if(enabled_) cycles_.fetch_add(ticks); }
    void ready(int id,int priority) {
        if(!enabled_) return;
        std::lock_guard lock(mutex_);
        auto &e=entries_[id]; e.priority=priority; e.runnable=true; e.waiting=false; e.deadline=UINT64_MAX;
        cv_.notify_all();
    }
    void priority(int id,int priority) {
        if(!enabled_) return;
        std::lock_guard lock(mutex_); entries_[id].priority=priority;
    }
    void enter(int id) {
        if(!enabled_) return;
        std::unique_lock lock(mutex_);
        // A logical UID is not physical ownership: callbacks may arrive on another host.
        // Only the actual owner host may recurse before releasing the guest token.
        cv_.wait(lock,[&] { return (owner_==id && owner_host_==std::this_thread::get_id())
            || (!owner_ && next_locked()==id); });
        owner_=id; owner_host_=std::this_thread::get_id(); ++depth_; entries_[id].waiting=false;
    }
    void leave(int id) {
        if(!enabled_) return;
        std::lock_guard lock(mutex_); assert(owner_==id && depth_);
        if(!--depth_) { owner_=0; entries_[id].turn=++sequence_; cv_.notify_all(); }
    }
    unsigned block(int id,uint64_t deadline=UINT64_MAX) {
        if(!enabled_) return 0;
        std::lock_guard lock(mutex_);
        auto &e=entries_[id]; e.runnable=false; e.waiting=true; e.deadline=deadline; e.timed_out=false;
        unsigned saved=owner_==id ? depth_ : 0;
        if(saved) { owner_=0; depth_=0; }
        cv_.notify_all(); return saved;
    }
    void wake(int id) {
        if(!enabled_) return;
        std::lock_guard lock(mutex_);
        auto &e=entries_[id];
        if (!e.waiting) return;
        e.runnable=true; e.deadline=UINT64_MAX;
        cv_.notify_all();
    }
    void restore(int id,unsigned saved) {
        if(!enabled_ || !saved) return;
        enter(id);
        std::lock_guard lock(mutex_); depth_=saved;
    }
    bool expired(int id) {
        if(!enabled_) return false;
        std::lock_guard lock(mutex_); return entries_.at(id).timed_out;
    }
    int current() {
        if(!enabled_) return 0;
        std::lock_guard lock(mutex_);
        return owner_ && owner_host_==std::this_thread::get_id() ? owner_ : 0;
    }
    unsigned begin_external(int id) {
        if(!enabled_ || !id) return 0;
        std::lock_guard lock(mutex_);
        assert(owner_==id && depth_);
        ++external_;
        unsigned saved=depth_;
        owner_=0; depth_=0;
        entries_[id].runnable=false;
        return saved;
    }
    void end_external(int id,unsigned saved) {
        if(!enabled_ || !saved) return;
        {
            std::lock_guard lock(mutex_);
            assert(external_); --external_;
            entries_[id].runnable=true;
            cv_.notify_all();
        }
        restore(id,saved);
    }
    void retire(int id) {
        if(!enabled_) return;
        std::lock_guard lock(mutex_); entries_[id].runnable=false; entries_[id].waiting=false; entries_[id].deadline=UINT64_MAX;
        cv_.notify_all();
    }
};
inline bool requested() {
    const char *v=std::getenv("EMUCAP_VITA3K_DETERMINISTIC");
    return v && *v=='1';
}
inline Scheduler &scheduler() { static Scheduler s(requested()); return s; }
inline auto now() {
    if (!scheduler().enabled()) return std::chrono::steady_clock::now();
    return std::chrono::steady_clock::time_point(std::chrono::microseconds(scheduler().now_us()));
}
inline uint64_t clock_us() {
    if(scheduler().enabled()) return scheduler().now_us();
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::high_resolution_clock::now().time_since_epoch()).count();
}
inline uint64_t deadline_us(std::chrono::steady_clock::time_point deadline) {
    if(deadline==std::chrono::steady_clock::time_point::max()) return UINT64_MAX;
    auto n=std::chrono::duration_cast<std::chrono::microseconds>(deadline.time_since_epoch()).count();
    return n>0 ? uint64_t(n) : 0;
}
// Renderer tickets acknowledge the entire submitted batch, including its final RAM write
// and command-pool cleanup. Completing an individual command is not a batch acknowledgement.
inline std::mutex render_mutex;
inline std::condition_variable render_cv;
inline uint64_t render_submitted=0, render_completed=0;
inline bool render_aborted=false;
inline uint64_t next_render_ticket() {
    std::lock_guard lock(render_mutex); return ++render_submitted;
}
inline void complete_render_ticket(uint64_t ticket) {
    if(!ticket) return;
    std::lock_guard lock(render_mutex); render_completed=std::max(render_completed,ticket); render_cv.notify_all();
}
inline void abort_render_waits() {
    std::lock_guard lock(render_mutex); render_aborted=true; render_cv.notify_all();
}
inline void wait_render_ticket(uint64_t ticket) {
    std::unique_lock lock(render_mutex);
    render_cv.wait(lock,[&] { return render_aborted || render_completed>=ticket; });
    if(render_aborted) throw std::runtime_error("Vita3K renderer stopped before its batch acknowledgement");
}
class NativeFence {
    int id_;
    unsigned nesting_;
public:
    explicit NativeFence(int id=0) : id_(id ? id : scheduler().current()), nesting_(scheduler().begin_external(id_)) {}
    ~NativeFence() { scheduler().end_external(id_,nesting_); }
    NativeFence(const NativeFence&)=delete;
};
class Turn {
    int id_;
public:
    explicit Turn(int id) : id_(id) { scheduler().enter(id); }
    ~Turn() { scheduler().leave(id_); }
    Turn(const Turn&)=delete;
};
} // namespace emucap_vita

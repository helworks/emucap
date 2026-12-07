// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace emucap_rpcs3::kernel {
// LV2 SUBSET only, field inventory at RPCS3 pin
// 2d103407f8715a4feff64012bd2d195878965822: sys_mutex.h, sys_semaphore.h,
// sys_event.h, sys_timer.h, sys_lwmutex.h, sys_lwcond.h and their shared
// sys_event_flag.h, sys_rwlock.h, sys_cond.h and lv2_obj base in sys_sync.h.
//
// Caller owns a single valid frozen boundary: pin all object/PPU lifetimes,
// exclude object creation/destruction and ALL writers of these fields/queues
// (including timers), and build References at that same boundary. Paused alone
// does not establish this. We take no native locks or scheduler actions.
// Native pointers are only lookup keys, NEVER dereferenced through a queue/ref.
// No save(), I/O, event/timer servicing, pop, host pointers, padding, lock bits,
// or shared_ptr refcounts enter State. PPU priority/scheduler semantic state is
// a separate witness owned by the scheduler helper, not covered here.
//
// A future backend MUST enumerate and reject unsupported present kernel types;
// successful capture/canonicalize of this subset cannot certify full coverage.
enum class ObjectKind : std::uint32_t {
  mutex = 1, semaphore = 2, event_queue = 3, timer = 4,
  lwmutex = 5, lwcond = 6, event_port = 7, event_flag = 8, rwlock = 9, cond = 10
};
using Words = std::vector<std::pair<std::string, std::uint64_t>>;
struct State {
  ObjectKind kind{};
  std::uint32_t guest_id = 0;
  Words words;
};

namespace detail {
inline bool fail(std::string& error, const char* message) { error = message; return false; }
inline bool known_kind(ObjectKind kind) {
  return kind == ObjectKind::mutex || kind == ObjectKind::semaphore ||
         kind == ObjectKind::event_queue || kind == ObjectKind::timer ||
         kind == ObjectKind::lwmutex || kind == ObjectKind::lwcond ||
         kind == ObjectKind::event_port || kind == ObjectKind::event_flag ||
         kind == ObjectKind::rwlock || kind == ObjectKind::cond;
}
inline void word(State& state, std::string name, std::uint64_t value) {
  state.words.emplace_back(std::move(name), value);
}
} // namespace detail

class References {
  struct Ppu { const void* address; std::uint32_t id; const void* next; };
  struct Queue { const void* address; std::uint32_t id; };
  std::vector<Ppu> ppus_;
  std::vector<Ppu> spus_;
  std::vector<Queue> queues_;
  std::vector<Queue> lwmutexes_;
  std::vector<Queue> mutexes_;
public:
  // Only register actual, enumerated PPU/event-queue objects, not arbitrary
  // cpu_thread or external addresses. Native-field template instantiations are
  // compiled in test-kernel.sh --native. The table is boundary-local, not a
  // pointer validator; discard it before resuming guest/worker execution.
  template <typename NativePpu>
  bool add_ppu(const NativePpu& ppu, std::string& error) {
    const auto id = static_cast<std::uint32_t>(ppu.id);
    if (!id) return detail::fail(error, "PPU reference has no guest ID");
    for (const auto& p : ppus_)
      if (p.address == &ppu || p.id == id)
        return detail::fail(error, "duplicate PPU address or guest ID");
    for (const auto& cpu : spus_)
      if (cpu.address == &ppu) return detail::fail(error, "SPU address cannot be registered as PPU");
    ppus_.push_back({&ppu, id, ppu.next_cpu});
    error.clear();
    return true;
  }
  template <typename NativeSpu>
  bool add_spu(const NativeSpu& spu, std::string& error) {
    const auto id = static_cast<std::uint32_t>(spu.id);
    if (!id) return detail::fail(error, "SPU reference has no guest ID");
    for (const auto& cpu : ppus_)
      if (cpu.address == &spu) return detail::fail(error, "PPU address cannot be registered as SPU");
    for (const auto& cpu : spus_)
      if (cpu.address == &spu || cpu.id == id)
        return detail::fail(error, "duplicate SPU address or guest ID");
    spus_.push_back({&spu, id, spu.next_cpu});
    error.clear(); return true;
  }
  bool append_spu_waiters(State& state, const void* first, std::string& error) const {
    std::vector<std::uint32_t> order;
    for (auto current = first; current;) {
      const auto cpu = std::find_if(spus_.begin(), spus_.end(),
          [current](const Ppu& value) { return value.address == current; });
      if (cpu == spus_.end()) return detail::fail(error, "unknown or non-SPU waiter reference");
      if (std::find(order.begin(), order.end(), cpu->id) != order.end())
        return detail::fail(error, "cyclic SPU waiter queue");
      order.push_back(cpu->id); current = cpu->next;
    }
    detail::word(state, "spu_waiter.count", order.size());
    for (std::size_t i=0; i<order.size(); ++i)
      detail::word(state, "spu_waiter."+std::to_string(i), order[i]);
    return true;
  }
  template <typename NativeQueue>
  bool add_event_queue(const NativeQueue& queue, std::string& error) {
    const auto id = static_cast<std::uint32_t>(queue.id);
    if (!id) return detail::fail(error, "event queue reference has no guest ID");
    for (const auto& q : queues_)
      if (q.address == &queue || q.id == id)
        return detail::fail(error, "duplicate event queue address or guest ID");
    queues_.push_back({&queue, id});
    error.clear();
    return true;
  }
  bool known_ppu_id(std::uint32_t id) const {
    return std::any_of(ppus_.begin(), ppus_.end(),
                       [id](const Ppu& p) { return p.id == id; });
  }
  template <typename NativeLwMutex>
  bool add_lwmutex(std::uint32_t id, const NativeLwMutex& mutex, std::string& error) {
    if (!id) return detail::fail(error, "lightweight mutex reference has no guest ID");
    for (const auto& m : lwmutexes_)
      if (m.address == &mutex || m.id == id)
        return detail::fail(error, "duplicate lightweight mutex address or guest ID");
    lwmutexes_.push_back({&mutex, id});
    error.clear();
    return true;
  }
  bool known_lwmutex_id(std::uint32_t id) const {
    return std::any_of(lwmutexes_.begin(), lwmutexes_.end(),
                       [id](const Queue& m) { return m.id == id; });
  }
  template <typename NativeMutex>
  bool add_mutex(std::uint32_t id, const NativeMutex& mutex, std::string& error) {
    if (!id) return detail::fail(error, "mutex reference has no guest ID");
    for (const auto& m : mutexes_)
      if (m.address == &mutex || m.id == id)
        return detail::fail(error, "duplicate mutex address or guest ID");
    mutexes_.push_back({&mutex, id});
    error.clear();
    return true;
  }
  bool mutex_id(const void* address, std::uint32_t& id) const {
    for (const auto& m : mutexes_) if (m.address == address) { id = m.id; return true; }
    return false;
  }
  bool event_queue_id(const void* address, std::uint32_t& id) const {
    for (const auto& q : queues_) if (q.address == address) { id = q.id; return true; }
    return false;
  }
  bool append_waiters(State& state, const void* first, std::string& error,
                      const std::string& prefix = "waiter") const {
    std::vector<std::uint32_t> order;
    for (auto current = first; current;) {
      const auto p = std::find_if(ppus_.begin(), ppus_.end(),
          [current](const Ppu& value) { return value.address == current; });
      if (p == ppus_.end())
        return detail::fail(error, "unknown or non-PPU waiter reference");
      if (std::find(order.begin(), order.end(), p->id) != order.end())
        return detail::fail(error, "cyclic PPU waiter queue");
      order.push_back(p->id);
      current = p->next;
    }
    detail::word(state, prefix + ".count", order.size());
    for (std::size_t i = 0; i < order.size(); ++i)
      detail::word(state, prefix + "." + std::to_string(i), order[i]);
    return true;
  }
};

template <typename NativeMutex>
bool capture_mutex(std::uint32_t id, const NativeMutex& mutex,
                   const References& refs, State& output, std::string& error) {
  if (!id) return detail::fail(error, "mutex has no guest ID");
  const auto control = mutex.control.load();
  if (control.owner && !refs.known_ppu_id(control.owner))
    return detail::fail(error, "mutex owner is not a known PPU guest ID");
  State state{ObjectKind::mutex, id, {}};
  detail::word(state, "exists", mutex.exists.load());
  detail::word(state, "protocol", static_cast<std::uint32_t>(mutex.protocol));
  detail::word(state, "recursive", mutex.recursive);
  detail::word(state, "adaptive", mutex.adaptive);
  detail::word(state, "key", mutex.key);
  detail::word(state, "name", mutex.name);
  detail::word(state, "cond_count", mutex.cond_count);
  detail::word(state, "lock_count", mutex.lock_count.load());
  detail::word(state, "owner", control.owner); // Already a guest ID, no bit shifting.
  // control.reserved is explicitly reserved native storage, not guest state.
  if (!refs.append_waiters(state, control.sq, error)) return false;
  output = std::move(state);
  error.clear();
  return true;
}

template <typename NativeSemaphore>
bool capture_semaphore(std::uint32_t id, const NativeSemaphore& sem,
                       const References& refs, State& output, std::string& error) {
  if (!id) return detail::fail(error, "semaphore has no guest ID");
  State state{ObjectKind::semaphore, id, {}};
  detail::word(state, "exists", sem.exists.load());
  detail::word(state, "protocol", static_cast<std::uint32_t>(sem.protocol));
  detail::word(state, "key", sem.key);
  detail::word(state, "name", sem.name);
  // Native val can be negative while threads wait. Preserve signed values by
  // explicit sign extension, independently of the host's atomic storage layout.
  detail::word(state, "count", static_cast<std::uint64_t>(static_cast<std::int64_t>(sem.val.load())));
  detail::word(state, "max", static_cast<std::uint64_t>(static_cast<std::int64_t>(sem.max)));
  if (!refs.append_waiters(state, sem.sq, error)) return false;
  output = std::move(state);
  error.clear();
  return true;
}

template <typename NativeQueue>
bool capture_event_queue(std::uint32_t id, const NativeQueue& queue,
                         const References& refs, State& output, std::string& error) {
  if (!id || id != queue.id) return detail::fail(error, "event queue guest ID mismatch");
  if (queue.type != 1 && queue.type != 2)
    return detail::fail(error, "unknown event queue type");
  State state{ObjectKind::event_queue, id, {}};
  detail::word(state, "schema", 2); // Adds ordered typed SPU queue, including explicit empty state.
  detail::word(state, "exists", queue.exists.load());
  detail::word(state, "protocol", static_cast<std::uint32_t>(queue.protocol));
  detail::word(state, "type", queue.type);
  detail::word(state, "max", queue.size);
  detail::word(state, "name", queue.name);
  detail::word(state, "key", queue.key);
  detail::word(state, "event.count", queue.events.size());
  std::size_t i = 0;
  for (const auto& event : queue.events) {
    const auto prefix = "event." + std::to_string(i++) + ".";
    detail::word(state, prefix + "source", std::get<0>(event));
    detail::word(state, prefix + "data1", std::get<1>(event));
    detail::word(state, prefix + "data2", std::get<2>(event));
    detail::word(state, prefix + "data3", std::get<3>(event));
  }
  if (!refs.append_waiters(state, queue.pq, error)) return false;
  if (!refs.append_spu_waiters(state, queue.sq, error)) return false;
  output = std::move(state);
  error.clear();
  return true;
}

template <typename NativeTimer>
bool capture_timer(std::uint32_t id, const NativeTimer& timer,
                   const References& refs, State& output, std::string& error) {
  if (!id) return detail::fail(error, "timer has no guest ID");
  // Never copy the shared_ptr: inspect its pinned pointee address only.
  const auto* port = timer.port.get();
  std::uint32_t port_id = 0;
  if (port && !refs.event_queue_id(port, port_id))
    return detail::fail(error, "timer port is not a known event queue reference");
  State state{ObjectKind::timer, id, {}};
  detail::word(state, "exists", timer.exists.load());
  detail::word(state, "state", timer.state.load());
  detail::word(state, "port", port_id);
  detail::word(state, "deadline", timer.expire.load());
  detail::word(state, "period", timer.period.load());
  detail::word(state, "payload.present", port != nullptr);
  // Native default constructor does not initialize these three fields. They
  // become meaningful on connect; after disconnect the payload is unreachable.
  if (port) {
    detail::word(state, "source", timer.source);
    detail::word(state, "data1", timer.data1);
    detail::word(state, "data2", timer.data2);
  }
  output = std::move(state);
  error.clear();
  return true;
}

template <typename NativeLwMutex>
bool capture_lwmutex(std::uint32_t id, const NativeLwMutex& mutex,
                     const References& refs, State& output, std::string& error) {
  if (!id) return detail::fail(error, "lightweight mutex has no guest ID");
  const auto control = mutex.lv2_control.load();
  State state{ObjectKind::lwmutex, id, {}};
  detail::word(state, "exists", mutex.exists.load());
  detail::word(state, "protocol", static_cast<std::uint32_t>(mutex.protocol));
  detail::word(state, "control", mutex.control.addr());
  detail::word(state, "name", static_cast<std::uint64_t>(mutex.name));
  detail::word(state, "lwcond_waiters", static_cast<std::uint64_t>(
      static_cast<std::int64_t>(mutex.lwcond_waiters.load())));
  detail::word(state, "signaled", static_cast<std::uint64_t>(
      static_cast<std::int64_t>(control.signaled)));
  // control.reserved is native reserved storage, never a semantic field.
  // The control pointer is a guest address. Its contents belong to the RAM
  // witness; this function does not read guest memory or acquire native locks.
  if (!refs.append_waiters(state, control.sq, error)) return false;
  output = std::move(state);
  error.clear();
  return true;
}

template <typename NativeLwCond>
bool capture_lwcond(std::uint32_t id, const NativeLwCond& condition,
                    const References& refs, State& output, std::string& error) {
  if (!id) return detail::fail(error, "lightweight condition has no guest ID");
  if (!refs.known_lwmutex_id(condition.lwid))
    return detail::fail(error, "lightweight condition mutex is not a known guest ID");
  State state{ObjectKind::lwcond, id, {}};
  detail::word(state, "exists", condition.exists.load());
  detail::word(state, "protocol", static_cast<std::uint32_t>(condition.protocol));
  detail::word(state, "control", condition.control.addr());
  detail::word(state, "name", static_cast<std::uint64_t>(condition.name));
  detail::word(state, "lwmutex", condition.lwid);
  detail::word(state, "lwmutex_waiters", static_cast<std::uint64_t>(
      static_cast<std::int64_t>(condition.lwmutex_waiters.load())));
  if (!refs.append_waiters(state, condition.sq, error)) return false;
  output = std::move(state);
  error.clear();
  return true;
}

template <typename NativePort>
bool capture_event_port(std::uint32_t id, const NativePort& port,
                        const References& refs, State& output, std::string& error) {
  if (!id) return detail::fail(error, "event port has no guest ID");
  if (port.type != 1 && port.type != 3)
    return detail::fail(error, "unknown event port type");
  std::uint32_t queue_id = 0;
  if (port.queue.get() && !refs.event_queue_id(port.queue.get(), queue_id))
    return detail::fail(error, "event port queue is not a known guest reference");
  State state{ObjectKind::event_port, id, {}};
  detail::word(state, "exists", port.exists.load());
  detail::word(state, "type", static_cast<std::uint32_t>(port.type));
  detail::word(state, "name", port.name);
  detail::word(state, "is_busy", port.is_busy.load());
  detail::word(state, "queue", queue_id);
  output = std::move(state);
  error.clear();
  return true;
}

template <typename NativeFlag>
bool capture_event_flag(std::uint32_t id, const NativeFlag& flag,
                        const References& refs, State& output, std::string& error) {
  if (!id) return detail::fail(error, "event flag has no guest ID");
  State state{ObjectKind::event_flag, id, {}};
  detail::word(state, "exists", flag.exists.load());
  detail::word(state, "protocol", static_cast<std::uint32_t>(flag.protocol));
  detail::word(state, "key", flag.key);
  detail::word(state, "type", static_cast<std::uint64_t>(static_cast<std::int64_t>(flag.type)));
  detail::word(state, "name", flag.name);
  detail::word(state, "pattern", flag.pattern.load());
  if (!refs.append_waiters(state, flag.sq, error)) return false;
  output = std::move(state);
  error.clear();
  return true;
}

template <typename NativeRwLock>
bool capture_rwlock(std::uint32_t id, const NativeRwLock& lock,
                    const References& refs, State& output, std::string& error) {
  if (!id) return detail::fail(error, "rwlock has no guest ID");
  State state{ObjectKind::rwlock, id, {}};
  detail::word(state, "exists", lock.exists.load());
  detail::word(state, "protocol", static_cast<std::uint32_t>(lock.protocol));
  detail::word(state, "key", lock.key);
  detail::word(state, "name", lock.name);
  // Native owner encodes both reader count and writer ownership. Preserve the
  // entire signed value; interpreting it as a single PPU ID would lose state.
  detail::word(state, "owner", static_cast<std::uint64_t>(static_cast<std::int64_t>(lock.owner.load())));
  if (!refs.append_waiters(state, lock.rq, error, "reader") ||
      !refs.append_waiters(state, lock.wq, error, "writer")) return false;
  output = std::move(state);
  error.clear();
  return true;
}

template <typename NativeCond>
bool capture_cond(std::uint32_t id, const NativeCond& condition,
                  const References& refs, State& output, std::string& error) {
  if (!id) return detail::fail(error, "condition has no guest ID");
  std::uint32_t mutex_id = 0;
  if (!condition.mutex || condition._mutex.get() != condition.mutex ||
      !refs.mutex_id(condition.mutex, mutex_id) || mutex_id != condition.mtx_id)
    return detail::fail(error, "condition mutex references disagree or are not pinned under the guest ID");
  State state{ObjectKind::cond, id, {}};
  detail::word(state, "exists", condition.exists.load());
  detail::word(state, "key", condition.key);
  detail::word(state, "name", condition.name);
  detail::word(state, "mutex", mutex_id);
  if (!refs.append_waiters(state, condition.sq, error)) return false;
  output = std::move(state);
  error.clear();
  return true;
}

inline bool canonicalize(std::vector<State>& states, std::string& error) {
  auto sorted = states;
  for (const auto& state : sorted)
    if (!detail::known_kind(state.kind) || !state.guest_id)
      return detail::fail(error, "unknown kernel subset kind or missing guest ID");
  std::sort(sorted.begin(), sorted.end(), [](const State& a, const State& b) {
    return a.kind != b.kind ? a.kind < b.kind : a.guest_id < b.guest_id;
  });
  for (std::size_t i = 1; i < sorted.size(); ++i)
    if (sorted[i - 1].kind == sorted[i].kind && sorted[i - 1].guest_id == sorted[i].guest_id)
      return detail::fail(error, "duplicate kernel subset object kind/guest ID");
  states = std::move(sorted);
  error.clear();
  return true;
}
} // namespace emucap_rpcs3::kernel

#ifdef EMUCAP_KERNEL_NATIVE_TEST
#include "stdafx.h"
#include "Emu/Cell/lv2/sys_mutex.h"
#include "Emu/Cell/lv2/sys_semaphore.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/lv2/sys_timer.h"
#endif
#include "emucap_rpcs3_kernel.h"

#include <array>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <memory>
#include <tuple>

namespace k = emucap_rpcs3::kernel;
namespace {
unsigned checks = 0;
void check(bool value, const char* message) {
  ++checks;
  if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
struct Ppu { std::uint32_t id; Ppu* next_cpu = nullptr; };
constexpr std::uint32_t p0_id = 0x01000000, p1_id = 0x01000001;
// These tokens stand for enumerated, pinned PPU references. Native fixture queues
// contain typed opaque pointers to them; capture must never dereference a queue
// pointer. A separate native instantiation checks add_ppu(const ppu_thread&).
template <typename Pointer>
void point(Pointer& target, Ppu* value) { target = reinterpret_cast<Pointer>(value); }

#ifndef EMUCAP_KERNEL_NATIVE_TEST
template <typename T> struct Atomic {
  T value{};
  Atomic() = default;
  Atomic(T v) : value(v) {}
  T load() const { return value; }
  Atomic& operator=(T v) { value = v; return *this; }
};
struct Base { Atomic<std::uint32_t> exists{1}; };
struct Mutex : Base {
  struct Control { std::uint32_t owner{}, reserved{}; Ppu* sq{}; };
  const std::uint32_t protocol, recursive, adaptive;
  const std::uint64_t key, name;
  std::uint32_t cond_count = 0;
  Atomic<std::uint32_t> lock_count{0};
  Atomic<Control> control{};
  Mutex(std::uint32_t p, std::uint32_t r, std::uint32_t a,
        std::uint64_t k, std::uint64_t n) : protocol(p), recursive(r), adaptive(a), key(k), name(n) {}
};
struct Semaphore : Base {
  const std::uint32_t protocol;
  const std::uint64_t key, name;
  const std::int32_t max;
  Atomic<std::int32_t> val;
  Ppu* sq{};
  Semaphore(std::uint32_t p, std::uint64_t k, std::uint64_t n,
            std::int32_t m, std::int32_t v) : protocol(p), key(k), name(n), max(m), val(v) {}
};
struct Queue : Base {
  const std::uint32_t id, protocol;
  const std::uint8_t type, size;
  const std::uint64_t name, key;
  std::deque<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t>> events;
  void* sq{};
  Ppu* pq{};
  explicit Queue(std::uint32_t i) : id(i), protocol(1), type(1), size(8), name(9), key(10) {}
};
struct Timer : Base {
  Atomic<std::uint32_t> state{0};
  std::shared_ptr<Queue> port;
  std::uint64_t source, data1, data2; // Deliberately uninitialized without a port, like native.
  Atomic<std::uint64_t> expire{0}, period{0};
};
auto queue(std::uint32_t id) { return std::make_shared<Queue>(id); }
#else
using Mutex = lv2_mutex;
using Semaphore = lv2_sema;
using Queue = lv2_event_queue;
using Timer = lv2_timer;
auto queue(std::uint32_t id) {
  id_manager::g_id = id;
  return stx::make_shared<Queue>(1, 1, 8, 9, 10);
}
// Instantiate against actual PPU fields as well as actual LV2 object fields.
[[maybe_unused]] bool native_ppu_adapter(const ppu_thread& ppu, k::References& refs,
                                        std::string& error) {
  return refs.add_ppu(ppu, error);
}
#endif

bool equal(const k::State& a, const k::State& b) {
  return a.kind == b.kind && a.guest_id == b.guest_id && a.words == b.words;
}
std::uint64_t word(const k::State& state, const char* name) {
  for (const auto& field : state.words) if (field.first == name) return field.second;
  std::cerr << "missing field: " << name << '\n';
  std::abort();
}
void success(bool ok, const std::string& error) { check(ok && error.empty(), error.c_str()); }

void run() {
  Ppu first{p0_id}, second{p1_id};
  first.next_cpu = &second;
  Ppu moved_first{p0_id}, moved_second{p1_id};
  moved_first.next_cpu = &moved_second;
  k::References refs, relocated;
  std::string error;
  success(refs.add_ppu(first, error), error);
  success(refs.add_ppu(second, error), error);
  success(relocated.add_ppu(moved_first, error), error);
  success(relocated.add_ppu(moved_second, error), error);

  Mutex mutex(1, 0x10, 0x20, 0x1122, 0x3344), moved_mutex(1, 0x10, 0x20, 0x1122, 0x3344);
  mutex.exists = moved_mutex.exists = 1;
  mutex.cond_count = moved_mutex.cond_count = 3;
  mutex.lock_count = moved_mutex.lock_count = 4;
  auto control = mutex.control.load();
  control.owner = p0_id;
  control.reserved = 0xaabbccdd; // Native explicitly reserved; never a canonical field.
  point(control.sq, &first);
  mutex.control = control;
  auto relocated_control = moved_mutex.control.load();
  relocated_control.owner = p0_id;
  point(relocated_control.sq, &moved_first);
  moved_mutex.control = relocated_control;
  k::State original{}, moved{}, changed{};
  const Mutex& cm = mutex;
  success(k::capture_mutex(0x85000100, cm, refs, original, error), error);
  success(k::capture_mutex(0x85000100, moved_mutex, relocated, moved, error), error);
  check(equal(original, moved), "relocated mutex/native padding independent");
  check(word(original, "owner") == p0_id, "mutex owner guest ID");
  check(word(original, "waiter.0") == p0_id && word(original, "waiter.1") == p1_id,
        "intrusive queue order retained");
  control.owner = p1_id; mutex.control = control;
  success(k::capture_mutex(0x85000100, cm, refs, changed, error), error);
  check(!equal(original, changed), "owner perturbation detected");
  control.owner = p0_id; mutex.control = control;
  mutex.lock_count = 5;
  success(k::capture_mutex(0x85000100, cm, refs, changed, error), error);
  check(!equal(original, changed), "recursive lock count perturbation detected");
  mutex.lock_count = 4;
  success(k::capture_mutex(0x85000100, cm, refs, changed, error), error);
  check(equal(original, changed), "repeat capture stable");
  const auto after_control = mutex.control.load();
  check(after_control.owner == p0_id && after_control.reserved == 0xaabbccdd &&
        reinterpret_cast<const void*>(after_control.sq) == &first &&
        mutex.lock_count.load() == 4 && mutex.cond_count == 3 &&
        first.next_cpu == &second && second.next_cpu == nullptr,
        "const capture leaves mutex and queue fields untouched");

  Semaphore sem(1, 33, 44, 8, -2), moved_sem(1, 33, 44, 8, -2);
  sem.exists = moved_sem.exists = 1;
  point(sem.sq, &first); point(moved_sem.sq, &moved_first);
  success(k::capture_semaphore(0x96000100, sem, refs, original, error), error);
  success(k::capture_semaphore(0x96000100, moved_sem, relocated, moved, error), error);
  check(equal(original, moved), "relocated semaphore equal");
  check(word(original, "count") == static_cast<std::uint64_t>(std::int64_t{-2}) &&
        word(original, "max") == 8, "signed count preserved");
  sem.val = -1;
  success(k::capture_semaphore(0x96000100, sem, refs, changed, error), error);
  check(!equal(original, changed), "semaphore count perturbation detected");
  sem.val = -2;
  // Rebuild the boundary table with the opposite intrusive order.
  second.next_cpu = &first; first.next_cpu = nullptr;
  k::References reversed;
  success(reversed.add_ppu(first, error), error);
  success(reversed.add_ppu(second, error), error);
  point(sem.sq, &second);
  success(k::capture_semaphore(0x96000100, sem, reversed, changed, error), error);
  check(!equal(original, changed), "waiter order perturbation detected");
  check(word(changed, "waiter.0") == p1_id, "queue never sorted by ID");
  first.next_cpu = &second; second.next_cpu = nullptr; point(sem.sq, &first);
  check(sem.val.load() == -2 && reinterpret_cast<const void*>(sem.sq) == &first,
        "semaphore fields untouched by capture");

  auto q = queue(0x8d000100), rq = queue(0x8d000100);
  q->exists = rq->exists = 1;
  q->events.emplace_back(11, 12, 13, 14);
  q->events.emplace_back(21, 22, 23, 24);
  rq->events = q->events;
  point(q->pq, &first); point(rq->pq, &moved_first);
  success(refs.add_event_queue(*q, error), error);
  success(relocated.add_event_queue(*rq, error), error);
  const auto events_before = q->events;
  success(k::capture_event_queue(q->id, *q, refs, original, error), error);
  success(k::capture_event_queue(rq->id, *rq, relocated, moved, error), error);
  check(equal(original, moved), "relocated event queue equal");
  check(word(original, "event.count") == 2 && word(original, "event.0.source") == 11 &&
        word(original, "event.1.data3") == 24, "all event tuple fields included");
  std::swap(q->events[0], q->events[1]);
  success(k::capture_event_queue(q->id, *q, refs, changed, error), error);
  check(!equal(original, changed), "event order perturbation detected");
  std::swap(q->events[0], q->events[1]);
  std::get<2>(q->events[0]) ^= 1;
  success(k::capture_event_queue(q->id, *q, refs, changed, error), error);
  check(!equal(original, changed), "event data perturbation detected");
  std::get<2>(q->events[0]) ^= 1;
  check(q->events == events_before && reinterpret_cast<const void*>(q->pq) == &first &&
        !q->sq && q->exists.load() == 1, "events and waiter links not consumed");

  Timer timer, moved_timer;
  timer.port = q; moved_timer.port = rq;
  timer.exists = moved_timer.exists = 1;
  timer.state = moved_timer.state = 1;
  timer.source = moved_timer.source = 101;
  timer.data1 = moved_timer.data1 = 102; timer.data2 = moved_timer.data2 = 103;
  timer.expire = moved_timer.expire = 2000;
  timer.period = moved_timer.period = 500;
  success(k::capture_timer(0x11000100, timer, refs, original, error), error);
  success(k::capture_timer(0x11000100, moved_timer, relocated, moved, error), error);
  check(equal(original, moved), "relocated timer connected by guest queue ID");
  check(word(original, "port") == q->id && word(original, "deadline") == 2000 &&
        word(original, "data1") == 102 && word(original, "data2") == 103,
        "timer payload/deadline captured");
  timer.expire = 2001;
  success(k::capture_timer(0x11000100, timer, refs, changed, error), error);
  check(!equal(original, changed), "timer deadline perturbation detected");
  timer.expire = 2000; timer.period = 501;
  success(k::capture_timer(0x11000100, timer, refs, changed, error), error);
  check(!equal(original, changed), "timer period perturbation detected");
  timer.period = 500;
  check(timer.port.get() == q.get() && timer.source == 101 && timer.data1 == 102 &&
        timer.data2 == 103 && timer.expire.load() == 2000 && timer.period.load() == 500 &&
        timer.state.load() == 1, "timer fields untouched");
  // Deliberately do not initialize disconnected timer source/data fields.
  Timer disconnected;
  success(k::capture_timer(0x11000200, disconnected, refs, changed, error), error);
  check(word(changed, "port") == 0 && word(changed, "payload.present") == 0,
        "uninitialized disconnected payload is not read");

  k::State sentinel = original;
  auto reject = [&](bool ok) {
    check(!ok && !error.empty() && equal(sentinel, original), "failure is explicit and output atomic");
  };
  // Never dereference unknown native references, even intentionally invalid addresses.
  point(control.sq, reinterpret_cast<Ppu*>(std::uintptr_t{1})); mutex.control = control;
  reject(k::capture_mutex(0x85000100, mutex, refs, sentinel, error));
  control.sq = nullptr; control.owner = 0x01000055; mutex.control = control;
  reject(k::capture_mutex(0x85000100, mutex, refs, sentinel, error));
  reject(k::capture_event_queue(q->id + 1, *q, refs, sentinel, error));
  q->sq = reinterpret_cast<decltype(q->sq)>(std::uintptr_t{1});
  reject(k::capture_event_queue(q->id, *q, refs, sentinel, error));
  q->sq = nullptr;
  k::References empty;
  reject(k::capture_timer(0x11000100, timer, empty, sentinel, error));
  reject(k::capture_semaphore(0, sem, refs, sentinel, error));
  first.next_cpu = &first;
  k::References cycle;
  success(cycle.add_ppu(first, error), error);
  reject(k::capture_semaphore(0x96000100, sem, cycle, sentinel, error));
  first.next_cpu = reinterpret_cast<Ppu*>(std::uintptr_t{1});
  k::References unknown_next;
  success(unknown_next.add_ppu(first, error), error);
  reject(k::capture_semaphore(0x96000100, sem, unknown_next, sentinel, error));
  first.next_cpu = &second;
  check(!refs.add_ppu(first, error) && !error.empty(), "duplicate reference rejected");
  Ppu duplicate_id{p0_id};
  check(!refs.add_ppu(duplicate_id, error), "aliased guest PPU ID rejected");
  check(!refs.add_event_queue(*rq, error), "duplicate guest queue ID rejected");

  std::vector<k::State> states{original, moved}; // Duplicate timer identity.
  const auto before = states;
  check(!k::canonicalize(states, error) && equal(states[0], before[0]) &&
        equal(states[1], before[1]), "duplicate object rejection atomic");
  states = {original, changed};
  success(k::canonicalize(states, error), error);
  check(states[0].guest_id == 0x11000100 && states[1].guest_id == 0x11000200,
        "objects sorted by stable guest ID");
  states[0].kind = static_cast<k::ObjectKind>(99);
  check(!k::canonicalize(states, error), "unknown object kind cannot masquerade as covered");
  check(static_cast<std::uint32_t>(k::ObjectKind::mutex) == 1 &&
        static_cast<std::uint32_t>(k::ObjectKind::semaphore) == 2 &&
        static_cast<std::uint32_t>(k::ObjectKind::event_queue) == 3 &&
        static_cast<std::uint32_t>(k::ObjectKind::timer) == 4, "stable object kind numbers");
}
} // namespace
int main() {
  run();
  std::cout << "rpcs3_kernel_subset: " << checks << " checks PASS"
#ifdef EMUCAP_KERNEL_NATIVE_TEST
            << " (actual pinned native LV2 objects; PPU links are opaque registered tokens)"
#else
            << " (portable field views)"
#endif
            << '\n';
}

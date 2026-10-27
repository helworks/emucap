// Stable actor identity, instruction quanta, logical deadlines and cancellation.
// No host timeout decides a scheduler result; tests use promises and emulated ticks.
#include "scheduler.h"
#include <cstdio>
#include <cstdlib>
#include <future>
#include <thread>
#include <vector>
using Scheduler = emucap_rpcs3::DeterministicScheduler;
static void require(bool ok, const char* why) {
  if (!ok) { std::fprintf(stderr, "scheduler assertion: %s\n", why); std::abort(); }
}
struct Row {
  uint64_t actor, tick;
  bool operator==(const Row& r) const { return actor == r.actor && tick == r.tick; }
};
static std::vector<Row> run(bool reverse) {
  Scheduler scheduler(4);
  require(scheduler.reserve(1) && scheduler.reserve(2), "reserve stable IDs before native launch");
  require(scheduler.start(), "start reserved actors");
  std::vector<Row> trace;
  auto worker = [&](uint64_t id) {
    require(scheduler.enter(id), "enter owner thread");
    for (int i = 0; i < 16; ++i) {
      const auto tick = scheduler.now();
      require(scheduler.now() == tick, "clock read has no side effects");
      trace.push_back({id, tick});
      require(scheduler.step(id), "instruction quantum");
    }
    require(scheduler.finish(id), "retire actor");
  };
  std::thread first(worker, reverse ? 2 : 1);
  std::thread second(worker, reverse ? 1 : 2);
  first.join(); second.join();
  require(scheduler.now() == 32 && trace.size() == 32, "exact emulated instruction ticks");
  for (size_t i = 0; i < trace.size(); ++i) {
    require(trace[i].actor == (i / 4 % 2 ? 2u : 1u) && trace[i].tick == i,
            "equal-priority round robin is independent of host arrival");
  }
  return trace;
}
int main() {
  require(run(false) == run(true), "host arrival reversal has identical execution trace");
  {
    Scheduler scheduler(4);
    require(scheduler.reserve(1, -7) && scheduler.native_run_queue({1}) && scheduler.start(), "semantic witness setup");
    const auto before = scheduler.semantic_words();
    std::promise<void> entered, release;
    auto gate = release.get_future();
    std::thread actor([&] {
      require(scheduler.enter(1), "semantic witness actor binding");
      entered.set_value();
      gate.wait();
      require(scheduler.finish(1), "semantic witness retirement");
    });
    entered.get_future().get();
    require(scheduler.semantic_words() == before, "native host thread binding never enters semantic witness");
    auto find = [&](const char* name) {
      for (const auto& word : before) if (word.first == name) return word.second;
      std::abort();
    };
    require(find("scheduler.actor.1.priority") == static_cast<uint64_t>(int64_t(-7)), "preserve signed guest priority bits");
    require(find("scheduler.actor.1.remaining") == 4 && find("scheduler.native_queue.count") == 1,
            "witness includes budget and complete native admission order");
    release.set_value();
    actor.join();
    require(scheduler.semantic_words() != before, "lifecycle retirement changes semantic witness");
  }
  {
    Scheduler scheduler(1);
    require(scheduler.reserve(1) && scheduler.reserve(2) && scheduler.native_window({1, 2}) && scheduler.start(), "native zombie setup");
    std::vector<int> order;
    std::thread joiner([&] {
      require(scheduler.enter(1), "joiner starts");
      require(scheduler.native_window({2}) && scheduler.begin_handoff(1) && scheduler.await(1), "run child before join");
      order.push_back(1);
      require(scheduler.make_runnable(2), "joiner signals zombie cleanup");
      require(scheduler.prepare_join(1, 2) && scheduler.commit_wait(1), "join waits for actual native retirement");
      require(scheduler.await(1), "joiner resumes after native cleanup");
      require(order == std::vector<int>({2, 1, 2}), "join result cannot outrun cleanup");
      require(scheduler.finish(1), "joiner retirement");
    });
    std::thread zombie([&] {
      require(scheduler.enter(2), "child starts");
      order.push_back(2);
      require(scheduler.cleanup_actor(2), "child becomes native cleanup actor");
      require(scheduler.native_window({1}) && scheduler.prepare_wait(2) && scheduler.commit_wait(2), "zombie releases native PPE slot");
      require(scheduler.await(2), "joiner schedules zombie cleanup outside PPE window");
      order.push_back(2);
      require(scheduler.finish(2), "cleanup completion wakes join dependency");
    });
    joiner.join(); zombie.join();
  }
  {
    Scheduler scheduler;
    require(scheduler.reserve(1) && scheduler.native_window({1}) && scheduler.start(), "native idle timer setup");
    std::thread thread([&] {
      require(scheduler.enter(1), "native idle timer entry");
      require(scheduler.native_window({}), "LV2 unqueues sleeping PPU");
      require(scheduler.prepare_wait(1, 80), "begin logical timer transaction");
      require(scheduler.now() == 80 && scheduler.is_owner(1), "idle deadline advance retains transition ownership");
      std::vector<uint64_t> due;
      require(scheduler.drain_deadlines(1, due) && due == std::vector<uint64_t>({1}), "deliver exact native deadline");
      require(scheduler.native_window({1}), "LV2 requeues expired PPU before core admission");
      require(scheduler.commit_wait(1) && scheduler.await(1), "regain native admission");
      require(scheduler.wake_reason(1) == Scheduler::Wake::deadline, "consume timer only after run permission");
      require(scheduler.finish(1), "native timer retirement");
    });
    thread.join();
  }
  {
    Scheduler scheduler(1);
    for (int id = 1; id <= 4; ++id) require(scheduler.reserve(id), "native slot reserve");
    require(scheduler.native_window({1, 2}) && scheduler.start(), "publish real two-PPE window");
    std::vector<int> order;
    std::thread one([&] {
      require(scheduler.enter(1), "first native PPE owner");
      order.push_back(1);
      const auto before = scheduler.position();
      require(scheduler.position().sequence == before.sequence, "journal checkpoint read has no side effects");
      require(scheduler.charge(1) == Scheduler::Tick::handoff, "charge instruction before safe native park");
      require(scheduler.native_window({2, 4}), "native FIFO rotated under LV2 lock");
      require(scheduler.begin_handoff(1) && scheduler.await(1), "handoff does not retain old PPE slot");
      order.push_back(1);
      require(scheduler.native_window({3}) && scheduler.finish(1), "return CPU admission to native slot");
    });
    std::thread two([&] {
      require(scheduler.enter(2), "second native PPE owner");
      order.push_back(2);
      require(scheduler.native_window({4, 1}) && scheduler.finish(2), "new native window excludes actor three");
    });
    std::thread three([&] {
      require(scheduler.enter(3), "natively suspended PPU becomes admitted");
      require(order == std::vector<int>({1, 2, 4, 1}), "never dispatch a natively suspended PPU");
      order.push_back(3);
      require(scheduler.finish(3), "last native PPE retirement");
    });
    std::thread four([&] {
      require(scheduler.enter(4), "native FIFO precedes ID-based guess");
      order.push_back(4);
      require(scheduler.native_window({1, 3}) && scheduler.finish(4), "native FIFO returns first actor");
    });
    one.join(); two.join(); three.join(); four.join();
    require(order == std::vector<int>({1, 2, 4, 1, 3}), "native two-PPE projection is exact");
  }
  {
    Scheduler scheduler;
    require(scheduler.reserve(7) && scheduler.start(), "idle deadline actor");
    std::thread thread([&] {
      require(scheduler.enter(7), "deadline entry");
      require(scheduler.wait(7, 80) == Scheduler::Wake::deadline, "advance to next deadline when idle");
      require(scheduler.now() == 80, "idle advance is exactly 80 ticks");
      require(scheduler.finish(7), "deadline retirement");
    });
    thread.join();
  }
  {
    Scheduler scheduler;
    require(scheduler.reserve(1) && scheduler.reserve(2) && scheduler.start(), "equal deadlines");
    std::vector<int> order;
    auto waiter = [&](int id) {
      require(scheduler.enter(id), "timer entry");
      require(scheduler.wait(id, 100) == Scheduler::Wake::deadline, "timer expiration");
      order.push_back(id);
      require(scheduler.now() == 100 && scheduler.finish(id), "same-deadline ordering");
    };
    std::thread b(waiter, 2), a(waiter, 1);
    a.join(); b.join();
    require(order == std::vector<int>({1, 2}), "equal deadlines use stable actor IDs");
  }
  {
    Scheduler scheduler(1);
    require(scheduler.reserve(1) && scheduler.reserve(2) && scheduler.start(), "signal setup");
    std::vector<int> order;
    std::thread waiter([&] {
      require(scheduler.enter(1), "signal waiter entry");
      require(scheduler.wait(1) == Scheduler::Wake::signal, "logical wakeup");
      order.push_back(1);
      require(scheduler.finish(1), "waiter done");
    });
    std::thread sender([&] {
      require(scheduler.enter(2), "sender entry");
      require(scheduler.wake(2, 1), "signal from current emulated actor");
      order.push_back(2);
      require(scheduler.step(2), "handoff before consuming signal");
      require(scheduler.finish(2), "sender done");
    });
    sender.join(); waiter.join();
    require(order == std::vector<int>({2, 1}), "waiter cannot consume signal until scheduled");
  }
  {
    Scheduler scheduler(1);
    require(scheduler.reserve(1, 2000) && scheduler.reserve(2, 1001) && scheduler.start(), "priority setup");
    std::vector<int> order;
    auto worker = [&](int id) {
      require(scheduler.enter(id), "priority entry");
      for (int i = 0; i < 2; ++i) {
        order.push_back(id);
        require(scheduler.step(id), "priority quantum");
      }
      require(scheduler.finish(id), "priority retirement");
    };
    std::thread low(worker, 1), high(worker, 2);
    low.join(); high.join();
    require(order == std::vector<int>({2, 2, 1, 1}), "guest priority precedes host arrival");
  }
  {
    Scheduler scheduler(1);
    require(scheduler.reserve(1) && scheduler.start(), "causal creation setup");
    std::thread parent([&] {
      require(scheduler.enter(1) && scheduler.reserve(2), "reserve child inside parent turn");
      std::thread child([&] {
        require(scheduler.enter(2), "child native entry after reservation");
        require(scheduler.finish(2), "child retirement");
      });
      require(scheduler.step(1), "parent releases turn to new child");
      require(scheduler.finish(1), "parent retirement");
      child.join();
    });
    parent.join();
  }
  {
    Scheduler scheduler;
    require(scheduler.reserve(1) && scheduler.start(), "ownership setup");
    std::promise<void> entered, release;
    auto gate = release.get_future();
    std::thread owner([&] {
      require(scheduler.enter(1), "native owner entry");
      entered.set_value();
      gate.wait();
      require(!scheduler.step(1), "invalid external owner cancels permissions");
    });
    entered.get_future().get();
    require(!scheduler.step(1) && scheduler.now() == 0 && !scheduler.error().empty(),
            "controller cannot execute another actor or advance its clock");
    release.set_value();
    owner.join();
  }
  {
    Scheduler scheduler;
    require(scheduler.reserve(1) && scheduler.start(), "overflow setup");
    std::thread owner([&] {
      require(scheduler.enter(1), "overflow entry");
      require(scheduler.step(1, Scheduler::forever), "last representable tick");
      require(!scheduler.step(1) && scheduler.now() == Scheduler::forever,
              "clock overflow cancels rather than wrapping");
    });
    owner.join();
  }
  {
    Scheduler scheduler;
    require(scheduler.reserve(1) && scheduler.start(), "cancel setup");
    std::promise<void> entered;
    std::thread waiting([&] {
      require(scheduler.enter(1), "cancel entry");
      entered.set_value();
      require(scheduler.wait(1) == Scheduler::Wake::cancelled, "cancel logical native park");
    });
    entered.get_future().get();
    scheduler.cancel();
    waiting.join();
    require(!scheduler.enter(1), "cancel never grants new run permission");
  }
  std::puts("emucap_rpcs3_scheduler_test: ok (development core; native integration absent)");
}

// Cooperative pause must account for active work, declared safe waits and late workers.
#include "emucap_rpcs3_pause.h"
#include <atomic>
#include <cstdio>
#include <future>
#include <thread>

using emucap_rpcs3::PauseCoordinator;

int main() {
  {
    PauseCoordinator pause;
    std::promise<PauseCoordinator::Actor*> ready;
    std::promise<void> checkpoint;
    auto at_checkpoint = checkpoint.get_future();
    std::atomic<int> memory{0};
    std::thread worker([&] {
      PauseCoordinator::Actor actor(pause);
      if (!actor) return;
      ready.set_value(&actor);
      at_checkpoint.wait(); // Deliberately pending HLE/I/O work: not a safe blocked actor.
      memory = 1;
      if (!actor.checkpoint()) return;
      memory = 2;
    });
    auto* actor = ready.get_future().get();
    auto generation = pause.request_pause();
    if (actor->checkpoint()) return 19; // Another thread cannot acknowledge on its behalf.
    if (pause.is_quiescent(generation)) return 1;
    checkpoint.set_value();
    if (!pause.wait_until_quiescent(generation) || memory != 1) return 2;
    if (!pause.resume(generation)) return 3;
    worker.join();
    if (memory != 2 || pause.is_quiescent(generation)) return 4;
  }
  {
    PauseCoordinator pause;
    std::promise<void> registered_wait, signal, woke;
    auto notification = signal.get_future();
    std::atomic<int> memory{0};
    std::thread worker([&] {
      PauseCoordinator::Actor actor(pause);
      if (!actor || !actor.begin_safe_wait()) return;
      registered_wait.set_value();
      notification.wait();
      woke.set_value();
      if (!actor.end_safe_wait()) return; // Must reacquire permission before consuming a signal.
      memory = 1;
    });
    registered_wait.get_future().get();
    auto generation = pause.request_pause();
    if (!pause.wait_until_quiescent(generation) || memory != 0) return 5;
    signal.set_value();
    woke.get_future().get();
    if (!pause.is_quiescent(generation) || memory != 0) return 6;
    if (!pause.resume(generation)) return 7;
    worker.join();
    if (memory != 1) return 8;
  }
  {
    PauseCoordinator pause;
    auto generation = pause.request_pause();
    if (!pause.wait_until_quiescent(generation)) return 9;
    std::promise<void> starting;
    std::atomic<int> memory{0};
    std::thread worker([&] {
      starting.set_value();
      PauseCoordinator::Actor actor(pause); // A worker created during the stop cannot mutate.
      if (actor) memory = 1;
    });
    starting.get_future().get();
    while (!pause.actor_count()) std::this_thread::yield();
    if (!pause.is_quiescent(generation) || memory != 0) return 10;
    if (pause.resume(generation + 1)) return 11;
    if (!pause.resume(generation)) return 12;
    worker.join();
    if (memory != 1) return 13;
    auto next = pause.request_pause();
    if (next <= generation || pause.is_quiescent(generation)) return 14;
    if (!pause.wait_until_quiescent(next)) return 15;
    pause.cancel();
    if (pause.wait_until_quiescent(next) || pause.request_pause() || pause.resume(next)) return 16;
  }
  {
    PauseCoordinator pause;
    std::promise<void> ready, checkpoint;
    auto at_checkpoint = checkpoint.get_future();
    std::atomic<bool> allowed{true};
    std::thread worker([&] {
      PauseCoordinator::Actor actor(pause);
      ready.set_value();
      at_checkpoint.wait();
      allowed = actor.checkpoint();
    });
    ready.get_future().get();
    auto generation = pause.request_pause();
    checkpoint.set_value();
    if (!pause.wait_until_quiescent(generation)) return 17;
    pause.cancel();
    worker.join();
    if (allowed) return 18;
  }
  std::puts("emucap_rpcs3_pause_test: ok");
}

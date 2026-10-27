// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_pause.h"
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using namespace emucap_rpcs3;

#ifndef EMUCAP_SCHEDULER_TRACE_ORIGINAL
namespace {
unsigned checks = 0;
void check(bool condition, const char* message) {
  ++checks;
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}
void snapshot(const PauseCoordinator& pause, uint64_t generation, bool paused,
              bool cancelled, uint64_t running, uint64_t parked, uint64_t safe) {
  const std::vector<std::pair<std::string, uint64_t>> expected = {
      {"generation", generation}, {"paused", paused}, {"cancelled", cancelled},
      {"actors", running + parked + safe}, {"running", running},
      {"parked", parked}, {"safe_wait", safe}};
  check(pause.diagnostic_words() == expected, "complete ordered diagnostic snapshot");
}
void exercise() {
  PauseCoordinator pause;
  snapshot(pause, 0, false, false, 0, 0, 0);
  {
    // ThreadActor constructs the actual PauseCoordinator::Actor on this thread.
    ThreadActor actor(&pause);
    check(bool(actor), "actual actor activated");
    snapshot(pause, 0, false, false, 1, 0, 0);
    {
      SafeWait wait;
      check(bool(wait), "real SafeWait entered");
      snapshot(pause, 0, false, false, 0, 0, 1);
      const auto generation = pause.request_pause();
      check(generation == 1 && pause.wait_until_quiescent(generation), "safe wait permits pause");
      snapshot(pause, 1, true, false, 0, 0, 1);
      check(pause.resume(generation), "resume retained generation");
      snapshot(pause, 1, false, false, 0, 0, 1);
      check(wait.finish() && wait.finish(), "SafeWait reacquires permission once");
    }
    snapshot(pause, 1, false, false, 1, 0, 0);

    const auto generation = pause.request_pause();
    check(generation == 2 && !pause.is_quiescent(generation), "running actor blocks pause");
    snapshot(pause, 2, true, false, 1, 0, 0);
    std::thread controller([&] {
      while (!pause.is_quiescent(generation)) {
        std::this_thread::yield();
      }
      snapshot(pause, 2, true, false, 0, 1, 0);
      check(pause.wait_until_quiescent(generation), "parked actor is quiescent");
      check(pause.resume(generation), "controller resumes parked actor");
    });
    const bool resumed = ThreadActor::checkpoint();
    controller.join();
    check(resumed, "actual checkpoint resumed");
    snapshot(pause, 2, false, false, 1, 0, 0);
    check(!pause.resume(1), "stale generation cannot resume");

    {
      SafeWait wait;
      check(bool(wait), "safe wait before cancellation");
      check(pause.request_pause() == 3, "third pause generation");
      snapshot(pause, 3, true, false, 0, 0, 1);
      pause.cancel();
      snapshot(pause, 3, true, true, 0, 0, 1);
      check(!wait.finish(), "cancelled SafeWait cannot reactivate actor");
      snapshot(pause, 3, true, true, 0, 0, 1);
      check(!pause.resume(3) && pause.request_pause() == 0, "cancelled coordinator stays cancelled");
    }
  }
  snapshot(pause, 3, true, true, 0, 0, 0);
  std::cout << "scheduler trace actual header: " << checks << " checks PASS\n";
}
} // namespace
#endif

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--layout") {
    std::cout << sizeof(PauseCoordinator) << ' ' << alignof(PauseCoordinator) << ' '
              << sizeof(PauseCoordinator::Actor) << ' ' << alignof(PauseCoordinator::Actor) << ' '
              << sizeof(ThreadActor) << ' ' << alignof(ThreadActor) << ' '
              << sizeof(LogicalWait) << ' ' << alignof(LogicalWait) << ' '
              << sizeof(SafeWait) << ' ' << alignof(SafeWait) << '\n';
    return 0;
  }
#ifndef EMUCAP_SCHEDULER_TRACE_ORIGINAL
  exercise();
#endif
}

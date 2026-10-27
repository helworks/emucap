// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_observation_guard.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {
struct Renderer {
  std::atomic<unsigned> external_interrupt_lock{1};
  std::atomic<bool> external_interrupt_ack{true};
};
emucap_rpcs3::PauseCoordinator* current_pause = nullptr;
Renderer* current_renderer = nullptr;
Renderer* renderer() { return current_renderer; }
using Guard = emucap_rpcs3::observation_guard::Guard<&renderer>;
unsigned checks = 0;
void check(bool ok, const char* why) {
  ++checks;
  if (!ok) { std::cerr << "FAIL: " << why << '\n'; std::exit(1); }
}
struct Boundary {
  emucap_rpcs3::PauseCoordinator pause;
  Renderer rsx;
  std::uint64_t generation;
  Boundary() {
    current_pause = &pause; current_renderer = &rsx;
    generation = pause.request_pause();
  }
};
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator() { return current_pause; }

int main() {
  std::string error;
  {
    Boundary b;
    Guard g(b.generation, [] { return true; });
    check(g.check(error) && error.empty(), "actual frozen endpoints and positive verifier");
  }
  // The original missing-post-check defect: ONLY the final callback resumes
  // the real coordinator but returns true. No fake quiescence implementation.
  {
    Boundary b; unsigned calls = 0;
    Guard g(b.generation, [&] {
      if (++calls == 4) b.pause.resume(b.generation);
      return true;
    });
    for (unsigned i = 1; i < 4; ++i) check(g.check(error), "preceding retained callbacks accepted");
    check(!g.check(error) && calls == 4 && !error.empty(), "FINAL true callback cannot bless resumed actual pause");
  }
  for (unsigned mode = 0; mode < 11; ++mode) {
#if !defined(__cpp_exceptions)
    if (mode == 10) continue;
#endif
    for (unsigned position = 1; position <= 4; ++position) {
      Boundary b; emucap_rpcs3::PauseCoordinator other;
      check(other.request_pause() == b.generation, "replacement coordinator has SAME numeric generation");
      Renderer replacement; unsigned calls = 0;
      Guard g(b.generation, [&] {
        if (++calls != position) return true;
        switch (mode) {
        case 0: b.pause.resume(b.generation); break;
        case 1: b.pause.cancel(); break;
        case 2: current_pause = nullptr; break;
        case 3: current_pause = &other; break;
        case 4: b.pause.resume(b.generation); b.pause.request_pause(); break;
        case 5: current_renderer = nullptr; break;
        case 6: current_renderer = &replacement; break;
        case 7: b.rsx.external_interrupt_lock = 0; break;
        case 8: b.rsx.external_interrupt_ack = false; break;
        case 9: return false;
#if defined(__cpp_exceptions)
        case 10: throw std::runtime_error("test verifier exception");
#endif
        }
        return true;
      });
      for (unsigned i = 1; i < position; ++i) check(g.check(error), "earlier callbacks preserve boundary");
      check(!g.check(error) && calls == position && !error.empty(), "each verifier position rejects endpoint/lease/exception failure");
      current_pause = &b.pause; current_renderer = &b.rsx;
      b.rsx.external_interrupt_lock = 1; b.rsx.external_interrupt_ack = true;
      check(!g.check(error) && calls == position, "revoked guard never invokes callback again");
    }
  }
  {
    Boundary b; unsigned calls = 0;
    Guard missing(b.generation, {});
    check(!missing.check(error), "missing callback rejects");
    Guard zero(0, [&] { ++calls; return true; });
    check(!zero.check(error) && !calls, "zero generation rejects before callback");
    std::function<bool()> input = [] { return true; };
    Guard copied(b.generation, input); input = {};
    check(copied.check(error), "verifier identity retained independently of caller function slot");
  }
  {
    emucap_rpcs3::PauseCoordinator pause; Renderer rsx;
    current_pause = &pause; current_renderer = &rsx;
    emucap_rpcs3::ThreadActor actor(&pause);
    const auto generation = pause.request_pause(); unsigned calls = 0;
    Guard running(generation, [&] { ++calls; return true; });
    check(!running.check(error) && !calls, "real running Native actor cannot be acknowledged by verifier");
    check(pause.resume(generation), "release real actor before destruction");
  }
  {
    emucap_rpcs3::PauseCoordinator pause; Renderer rsx;
    current_pause = &pause; current_renderer = &rsx;
    emucap_rpcs3::ThreadActor actor(&pause);
    emucap_rpcs3::SafeWait wait;
    const auto generation = pause.request_pause();
    Guard held(generation, [] { return true; });
    check(held.check(error), "actual SafeWait actor satisfies real quiescence");
    check(pause.resume(generation) && wait.finish(), "real actor permission reacquired after release");
  }
  std::cout << "observation guard: " << checks << " checks PASS; actual coordinator, controlled renderer; no Native lease claim\n";
}

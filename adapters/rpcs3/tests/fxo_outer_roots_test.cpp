// Real out-of-line facade/Operation/Gate, with fixture Native identity/profile only.
// This does not certify a Native process, its callers or -fno-exceptions cleanup.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "native_fxo_lifetime.h"
#include "Emu/IdManager.h"
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace emucap_rpcs3::native_fxo_lifetime {
// A missing new API is a runnable RED, rather than an unrelated compile error.
void outer_root_v1(const void*, const std::function<void()>&) __attribute__((weak));
}
namespace fxo = emucap_rpcs3::native_fxo_lifetime;
namespace {
unsigned checks = 0;
void check(bool value, const char* reason) {
  ++checks;
  if (!value) throw std::runtime_error(reason);
}
bool reader_available() {
  fxo::Reader reader;
  std::string error;
  return fxo::try_read(reader, error) && reader.valid();
}
void excluded() { check(!reader_available(), "reader entered an active outer root"); }
struct Local {
  bool& destroyed;
  ~Local() { excluded(); destroyed = true; }
};
void callbacks_and_return() {
  unsigned callbacks = 0;
  bool destroyed = false;
  fxo::outer_root_v1(g_fxo, [&] {
    Local local{destroyed};
    excluded();
    const std::function<void()> renderer = [&] { excluded(); ++callbacks; };
    const std::function<void()> second_drain = [&] { excluded(); ++callbacks; };
    renderer();
    second_drain();
    return;
  });
  check(callbacks == 2 && destroyed, "callback/drain/early-return cleanup omitted");
  check(reader_available(), "normal return retained the operation");
}
void busy_before_body() {
  fxo::Reader reader;
  std::string error;
  check(fxo::try_read(reader, error), "cannot retain fixture reader");
  unsigned mutations = 0;
  bool rejected = false;
  std::thread contender([&] {
    try { fxo::outer_root_v1(g_fxo, [&] { ++mutations; }); }
    catch (const std::runtime_error& failure) {
      rejected = std::string(failure.what()).find("readers are still retained") != std::string::npos;
    }
  });
  contender.join();
  check(rejected && mutations == 0, "busy gate failed to reject before body/mutation");
  check(reader.valid(), "rejected operation revoked the retained reader");
  reader = fxo::Reader{};
  fxo::outer_root_v1(g_fxo, [&] { ++mutations; excluded(); });
  check(mutations == 1 && reader_available(), "release did not permit real operation");
}
void unwind_and_nested() {
  struct Failure {};
  bool destroyed = false, caught = false;
  try {
    fxo::outer_root_v1(g_fxo, [&] {
      Local local{destroyed};
      fxo::outer_root_v1(g_fxo, [&] { excluded(); });
      excluded();
      throw Failure{};
    });
  } catch (const Failure&) { caught = true; }
  check(caught && destroyed, "fixture unwind did not cross actual root frame");
  check(reader_available(), "unwind retained the operation");
}
}
int main() {
  try {
    check(fxo::outer_root_v1 != nullptr, "missing actual out-of-line outer_root_v1");
    check(reader_available(), "initial actual facade reader unavailable");
    callbacks_and_return();
    busy_before_body();
    unwind_and_nested();
    std::cout << "actual outer_root_v1 + actual Operation/Gate: " << checks
              << " checks PASS; fixture Native identity/profile only\n";
    return 0;
  } catch (const std::exception& failure) {
    std::cerr << "outer root check " << checks << " FAILED: " << failure.what() << '\n';
    return 1;
  }
}

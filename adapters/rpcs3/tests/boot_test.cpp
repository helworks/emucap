// Explicit boot completion must preserve failures and release cancelled startup.
#include "emucap_rpcs3.h"
#include <cstdio>

int main() {
  EmucapRpcs3Boot failed;
  std::string error;
  failed.complete(false, "bad executable");
  failed.complete(true, "");
  if (failed.wait(error) || error != "bad executable") return 1;
  EmucapRpcs3Boot cancelled;
  cancelled.cancel();
  if (cancelled.wait(error) || error.empty()) return 1;
  EmucapRpcs3Boot loaded;
  loaded.complete(true, "");
  if (!loaded.wait(error)) return 1;
  std::puts("emucap_rpcs3_boot_test: ok");
}

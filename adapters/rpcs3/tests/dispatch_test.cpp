// SPDX-License-Identifier: GPL-2.0-or-later
#include "dispatch_projection.h"
#include <iostream>
#include <stdexcept>
using namespace emucap_rpcs3::dispatch;
int main() {
  unsigned checks = 0;
  auto check = [&](bool ok) { ++checks; if (!ok) throw std::runtime_error("dispatch projection check " + std::to_string(checks)); };
  View view;
  view.toc_present = view.far_present = view.patches_present = view.functions_present = true;
  view.toc = {{32, 100}, {16, 0xffffffff}};
  view.jumps = {{64, 200, true, true, "module", false}, {48, 80, false, false, "", false}};
  view.range_begin = 48; view.range_end = 64;
  view.patches = {128, 96}; view.function_base = 0x10000000; view.function_count = 700;
  Words baseline, actual; std::string error;
  check(project(view, baseline, error));
  std::reverse(view.toc.begin(), view.toc.end());
  std::reverse(view.jumps.begin(), view.jumps.end());
  std::reverse(view.patches.begin(), view.patches.end());
  check(project(view, actual, error) && actual == baseline);
  auto changed = [&](const View& v) { check(project(v, actual, error) && actual != baseline); };
  auto v = view; v.toc[0].second ^= 1; changed(v);
  v = view; v.jumps[0].target ^= 1; changed(v);
  v = view; v.jumps[0].link = !v.jumps[0].link; changed(v);
  v = view; v.jumps[0].with_toc = !v.jumps[0].with_toc; changed(v);
  v = view; v.jumps[0].module += '\0'; changed(v);
  v = view; ++v.range_end; changed(v);
  v = view; ++v.function_base; changed(v);
  v = view; ++v.function_count; changed(v);
  v = view; ++v.patches[0]; changed(v);
  auto rejected = [&](const View& x) { actual = baseline; check(!project(x, actual, error) && actual == baseline && !error.empty()); };
  v = view; v.jumps[0].compiled_function = true; rejected(v);
  v = view; v.toc.push_back(v.toc.front()); rejected(v);
  v = view; v.jumps.push_back(v.jumps.front()); rejected(v);
  v = view; v.patches.push_back(v.patches.front()); rejected(v);
  v = view; v.far_present = false; rejected(v);
  v = view; v.toc_present = false; rejected(v);
  v = view; v.patches_present = false; rejected(v);
  v = view; v.functions_present = false; rejected(v);
  check(project(View{}, actual, error));
  std::cout << "PPU dispatch projection " << checks << " checks PASS\n";
}

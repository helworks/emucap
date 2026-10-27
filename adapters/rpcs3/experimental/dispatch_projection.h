// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace emucap_rpcs3::dispatch {
using Words = std::vector<std::pair<std::string, uint64_t>>;
struct Jump {
  uint32_t address, target;
  bool link, with_toc;
  std::string module;
  bool compiled_function;
};
struct View {
  bool toc_present = false, far_present = false, patches_present = false, functions_present = false;
  std::vector<std::pair<uint32_t, uint32_t>> toc;
  std::vector<Jump> jumps;
  std::vector<uint32_t> patches;
  uint32_t range_begin = 0, range_end = 0, function_base = 0;
  uint64_t function_count = 0;
};
inline bool project(View view, Words& output, std::string& error) {
  auto fail = [&](const char* text) { error = text; return false; };
  if ((!view.toc_present && !view.toc.empty()) ||
      (!view.far_present && (!view.jumps.empty() || view.range_begin || view.range_end)) ||
      (!view.patches_present && !view.patches.empty()) ||
      (!view.functions_present && (view.function_base || view.function_count)))
    return fail("PPU dispatch fields present without their native FXO");
  std::sort(view.toc.begin(), view.toc.end());
  std::sort(view.jumps.begin(), view.jumps.end(), [](const Jump& a, const Jump& b) { return a.address < b.address; });
  std::sort(view.patches.begin(), view.patches.end());
  for (size_t i = 1; i < view.toc.size(); ++i)
    if (view.toc[i - 1].first == view.toc[i].first) return fail("duplicate PPU TOC address");
  for (size_t i = 0; i < view.jumps.size(); ++i) {
    if (view.jumps[i].compiled_function) return fail("PPU JIT far-jump backing is outside the static interpreter profile");
    if (i && view.jumps[i - 1].address == view.jumps[i].address) return fail("duplicate PPU far-jump address");
  }
  if (std::adjacent_find(view.patches.begin(), view.patches.end()) != view.patches.end())
    return fail("duplicate PPU patch block");
  Words words;
  auto w = [&](std::string key, uint64_t value) { words.emplace_back(std::move(key), value); };
  w("schema", 0x5050554449535001ull);
  w("toc.present", view.toc_present); w("toc.count", view.toc.size());
  for (const auto& entry : view.toc) w("toc." + std::to_string(entry.first), entry.second);
  w("far.present", view.far_present); w("far.range_begin", view.range_begin); w("far.range_end", view.range_end);
  w("far.count", view.jumps.size());
  for (const auto& jump : view.jumps) {
    const auto prefix = "far." + std::to_string(jump.address);
    w(prefix + ".target", jump.target); w(prefix + ".link", jump.link); w(prefix + ".with_toc", jump.with_toc);
    w(prefix + ".module.size", jump.module.size());
    for (size_t i = 0; i < jump.module.size(); ++i) w(prefix + ".module." + std::to_string(i), static_cast<uint8_t>(jump.module[i]));
  }
  w("patches.present", view.patches_present); w("patches.count", view.patches.size());
  for (size_t i = 0; i < view.patches.size(); ++i) w("patches." + std::to_string(i), view.patches[i]);
  w("functions.present", view.functions_present); w("functions.base", view.function_base); w("functions.count", view.function_count);
  output = std::move(words); error.clear(); return true;
}
}

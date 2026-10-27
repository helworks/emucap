// Caller pins IDM lifetimes and holds the shared frozen generation.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
namespace emucap_rpcs3::resources {
struct State {
  uint32_t native_type = 0, guest_id = 0;
  std::vector<std::pair<std::string, uint64_t>> words;
};
struct Shared {
  std::vector<State> states;
  uint64_t backing_bytes = 0, backing_count = 0;
};
bool capture_shared(const std::function<bool()>& frozen, Shared&, std::string&);
}

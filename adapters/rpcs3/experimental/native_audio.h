// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace emucap_rpcs3::native_audio {
using Words = std::vector<std::pair<std::string, uint64_t>>;
// Caller owns the same frozen generation and the IDM lifetime read lock.
bool capture(uint64_t generation, Words&, std::string&);
}

// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
namespace emucap_rpcs3::native_vm {
using Words = std::vector<std::pair<std::string, uint64_t>>;
bool capture_reservations(const std::function<bool()>& frozen, Words&, std::string&);
bool reservation_notification(const void*, uint32_t& slot);
}

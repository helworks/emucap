// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
namespace emucap_rpcs3::native_runtime {
using Words=std::vector<std::pair<std::string,uint64_t>>;
// Called under the observer's retained IDM read lease and real full Native
// controller/RSX hold. Startup has waited for all three idle workers to finish.
bool capture(const std::function<bool()>& frozen,uint64_t generation,Words&,std::string&);
}

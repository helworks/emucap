// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "emucap_rpcs3_ppu_state.h"
#include "dispatch_projection.h"
#include <functional>
namespace emucap_rpcs3::native_ppu {
// Caller holds frozen generation and IDM lifetime reader lock.
bool capture(bool logical_waits_observed, std::vector<ppu_state::State>&, std::string&);
bool capture_dispatch(const std::function<bool()>& frozen, dispatch::Words&, std::string&);
}

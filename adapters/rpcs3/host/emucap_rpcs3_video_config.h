// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
namespace rsx { struct avconf; }
struct cell_resc_manager;
namespace emucap_rpcs3::video_config {
using Words=std::vector<std::pair<std::string,std::uint64_t>>;
using Frozen=std::function<bool(std::uint64_t)>;
enum class Family : std::uint32_t { avconf=0, resc=1 };
using Reader=bool(*)(Words&,std::string&);
// EOF startup registration stores only function pointers; no FXO access/init.
void register_reader(Family,Reader);
// Actual native const types, never copied/raw-serialized. Neither type has an
// object mutex at this pin. Caller excludes ALL CPU/HLE/RSX/FXO writers and
// creation/destruction and retains native lifetimes through return.
bool project_avconf(bool fxo_initialized,const rsx::avconf*,Words&,std::string&);
bool project_resc(bool fxo_initialized,const cell_resc_manager*,Words&,std::string&);
// Frozen must validate requested generation against the ACTUAL coordinator,
// real RSX acknowledgement, all writers and retained FXO lifetimes/read locks.
// A constant bool/paused flag alone is insufficient. No nested native lock.
// Output is replaced only after both families and final generation validation.
bool capture(const Frozen&,std::uint64_t generation,Words&,std::string&);
}

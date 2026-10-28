// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
namespace emucap_rpcs3::private_watchdog {
inline constexpr const char* policy_v1="excluded-from-birth-v1";
inline constexpr const char* runtime_abi_v1="emucap-private-watchdog-before-fxo-v1";
inline constexpr const char* pin_v1="2d103407f8715a4feff64012bd2d195878965822";
inline constexpr std::uint64_t semantic_id_v1=0x5250435744470001ull;
struct PolicyV1 {std::uint32_t id=0;std::string generation,bundle;bool operator==(const PolicyV1&)const=default;};
// REJECTION ONLY; this grants no capture/admission/Native authority.
bool guest_unavailable_v1() noexcept;
bool current_policy_v1(PolicyV1&,std::string&);
PolicyV1 require_policy_v1();
}

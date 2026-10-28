// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
namespace emucap_rpcs3::private_nousb {
inline constexpr const char* mode_v1="digital-nousb-v1";
inline constexpr const char* runtime_abi_v1="emucap-private-input-before-backup-nousb-v1";
// REJECTION ONLY. This mode selector supplies no capture/admission capability.
// Normal and digital-v1 return false; an unknown opt-in literal fails closed.
bool guest_unavailable_v1() noexcept;
}

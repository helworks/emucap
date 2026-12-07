// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string_view>
namespace emucap_rpcs3::spu_vertical_policy {
inline constexpr uint32_t unavailable=~uint32_t{0};
inline constexpr uint32_t resolve(const char* mode,bool compiled) {
 if(!mode)return 0;
 return compiled&&std::string_view(mode)=="mailbox-dma-exit-v1"?1:unavailable;
}
}

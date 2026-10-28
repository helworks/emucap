// SPDX-License-Identifier: GPL-2.0-or-later
#include "private_nousb.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace emucap_rpcs3::private_nousb {
bool guest_unavailable_v1() noexcept {
  static const bool selected=[] {
    const char* mode=std::getenv("EMUCAP_RPCS3_PRIVATE_INPUT");
    if(!mode||std::strcmp(mode,"digital-v1")==0)return false;
    if(std::strcmp(mode,mode_v1)==0)return true;
    std::fputs("[emucap-private-nousb] unknown input mode before effect\n",stderr);
    std::abort();
  }();
  return selected;
}
}

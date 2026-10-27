// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "native_lv2.h"
namespace emucap_rpcs3::native_ipc {
// Frozen guest/auxiliary writers and IDM lifetime read lock required.
bool capture(native_lv2::Words&, std::string&);
}

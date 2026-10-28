// SPDX-License-Identifier: GPL-2.0-or-later
#include "private_thread_writer_fence.h"
namespace emucap_rpcs3::private_thread_writer_fence {
Registry& actual_registry(){static auto* registry=new Registry;return *registry;}
}

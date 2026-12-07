// SPDX-License-Identifier: GPL-2.0-or-later
// Native lifecycle bridge to the existing class-aware Core. No second scheduler.
// No executable source hooks install this bridge yet; channel/DMA wait bindings
// and actual all-writer admission remain required before general execution.
#pragma once
#include <cstdint>
class cpu_thread;
class spu_thread;
namespace emucap_rpcs3::native_spu_execution {
enum class Completion : uint8_t { completed, retry };
// Metadata only from actual ordinary constructor, before host thread execution.
bool reserve(spu_thread&);
// Creator holds actual group lifetime/mutex; deployment/status/stop removal
// already completed. Never waits or acquires IDM under that Native group lock.
bool ready(cpu_thread& creator,spu_thread&);
// Actual SPU cpu_task entry, before Native guest state initialization.
bool admit(spu_thread&);
// Actual opcode completion seam. Decoder bool/PC delta must not choose this enum.
bool instruction(spu_thread&,Completion);
// AFTER actual cpu_return group join/exit/wakes. A fast-call return keeps token.
bool after_cpu_return(spu_thread&);
// Actual owner destroys a dormant object, never an asynchronous destructor claim.
bool retire_dormant(uint32_t id);
}

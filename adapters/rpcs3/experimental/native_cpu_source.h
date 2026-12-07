// Actual CPU source admission for generic Native device/controller adapters.
#pragma once
#include "Emu/CPU/CPUThread.h"
#include <string>
namespace emucap_rpcs3::native_scheduler {bool physical_owner(uint64_t);}
namespace emucap_rpcs3::native_cpu_source {
inline bool valid(cpu_thread& source,std::string& error) {
 const auto kind=source.get_class(); // Native get_class derives from immutable id>>24.
 if(kind!=thread_class::ppu&&kind!=thread_class::spu) {
  error="Native device source is not a PPU/SPU CPU";return false;
 }
 if(!native_scheduler::physical_owner(source.id)) {
  error="Native device source does not physically own its causal token";return false;
 }
 return true;
}
}

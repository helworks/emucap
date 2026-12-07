// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "emucap_rpcs3_spu_compiler_idle.h"
#include <mutex>
#include <string>
#include <functional>
#include "private_watchdog.h"

namespace emucap_rpcs3::native_profile {
using Receipt=spu_compiler_idle::ProfileReceipt;
inline constexpr uint64_t semantic_id=0x5250435354410003ull;
struct Resolved {
  uint32_t ppu_decoder=~0u,spu_decoder=~0u;
  uint32_t mfc_transfers_shuffling=~0u;
  uint32_t spu_vertical_policy=0;
  bool llvm_precompilation=true,spu_cache=true,ppu_prof=true,spu_prof=true,spu_debug=true;
  bool ppu_debug=true,ppu_history=true;
  uint32_t watchdog_policy=0;
  std::string watchdog_bundle;
  // Validation metadata only: exact native resolved configuration, never a
  // substitute Guest witness, and never included in its semantic word stream.
  std::string configuration;
  bool operator==(const Resolved&)const=default;
};
class Seal {
  std::mutex mutex_;
  bool sealed_=false,poisoned_=false;
  Resolved birth_;
public:
  bool establish(const Resolved& actual,std::string& error) {
    std::lock_guard lock(mutex_);
    if(sealed_||poisoned_){poisoned_=true;error="native profile seal cannot be established twice";return false;}
    if(actual.spu_vertical_policy>1){poisoned_=true;error="Native SPU vertical policy invalid or build ABI missing";return false;}
    if(actual.mfc_transfers_shuffling!=0){poisoned_=true;error="native deterministic profile requires resolved MFC transfer shuffling zero";return false;}
    if(actual.ppu_decoder!=0||actual.spu_decoder!=0||actual.llvm_precompilation||actual.spu_cache||
       actual.ppu_prof||actual.spu_prof||actual.spu_debug||actual.ppu_debug||actual.ppu_history||actual.configuration.empty()||
       actual.watchdog_policy>1||(actual.watchdog_policy==1&&actual.watchdog_bundle.empty())||
       (actual.watchdog_policy==0&&!actual.watchdog_bundle.empty())) {
      poisoned_=true;error="native profile requires resolved static PPU/SPU with compilation/profiling/debug disabled";return false;
    }
    birth_=actual;sealed_=true;error.clear();return true;
  }
  bool read(const Resolved& actual,Receipt& output,std::string& error) {
    std::lock_guard lock(mutex_);
    if(!sealed_||poisoned_){error="native static profile has no valid pre-FXO birth seal";return false;}
    if(actual!=birth_){poisoned_=true;error="native resolved configuration changed after its birth seal";return false;}
    Receipt result;
    result.epoch=1;result.semantic_profile_id=semantic_id;
    if(actual.watchdog_policy==1)result.semantic_profile_id=private_watchdog::semantic_id_v1;
    result.ppu_decoder=actual.ppu_decoder;result.spu_decoder=actual.spu_decoder;
    result.llvm_precompilation=actual.llvm_precompilation;result.ppu_prof=actual.ppu_prof;
    result.spu_prof=actual.spu_prof;result.spu_debug=actual.spu_debug;
    output=result;error.clear();return true;
  }
};
bool requested();
// Native System calls this AFTER final custom configuration/fixups and BEFORE
// executable loading or any candidate constructor. It registers the reader
// before the corresponding SPU cache/worker birth hooks can observe a receipt.
bool seal_resolved_before_fxo(std::string&);
bool read(Receipt&,std::string&);
bool read_resolved(Resolved&,Receipt&,std::string&);
using WorkerStatus=bool(*)();
void register_idle_worker(unsigned family,WorkerStatus);
bool wait_until_idle_workers(const std::function<bool()>& cancelled,std::string&);
}

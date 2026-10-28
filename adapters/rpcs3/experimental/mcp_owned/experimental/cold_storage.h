#pragma once
#include <cstdint>
#include <memory>
#include <string>
namespace emucap_rpcs3::cold_storage {
using Destroy=void(*)(void*)noexcept;
struct Identity {const void* container=nullptr;void* object=nullptr;const void* descriptor=nullptr;Destroy destroy=nullptr;uint64_t epoch=0;};
// Production seam used by the concrete Native creator provider. A private
// creator identity describes what to resolve, never supplies lifetime itself.
template<class Map,class Reader>bool verify_entry(Map& actual,const Reader& lifetime,const Identity& expected,std::string& error){
  if(!lifetime.valid()||lifetime.epoch()!=expected.epoch){error="creator storage physical Reader revoked";return false;} // COLD_STORAGE_ACTUAL_PRE
  if(expected.container!=std::addressof(actual)||!expected.object||!expected.descriptor||!expected.destroy){error="invalid creator storage provider";return false;}
  unsigned count=0;
  for(const auto [info,object]:actual)if(std::addressof(info)==expected.descriptor){
    if(info.destroy!=expected.destroy||object!=expected.object){error="created descriptor/destructor/object mismatch";return false;}
    ++count;
  }
  if(count!=1){error="created entry absent or duplicated";return false;}
  if(!lifetime.valid()||lifetime.epoch()!=expected.epoch){error="creator storage physical Reader revoked at FINAL";return false;} // COLD_STORAGE_ACTUAL_POST
  error.clear();return true;
}
}

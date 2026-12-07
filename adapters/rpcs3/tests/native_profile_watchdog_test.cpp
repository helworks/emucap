#include "native_profile.h"
#include <iostream>
#include <stdexcept>
using namespace emucap_rpcs3::native_profile;
int main(){unsigned checks=0;auto check=[&](bool x){++checks;if(!x)throw std::runtime_error("active profile range/poison failure");};
try {
 Resolved valid;valid.ppu_decoder=valid.spu_decoder=0;valid.mfc_transfers_shuffling=0;
 valid.llvm_precompilation=valid.spu_cache=valid.ppu_prof=valid.spu_prof=valid.spu_debug=valid.ppu_debug=valid.ppu_history=false;
 valid.configuration="resolved active WD config";std::string error;Receipt output;
 for(unsigned policy=0;policy<2;++policy){
  valid.watchdog_policy=policy;valid.watchdog_bundle=policy?"actual-owned-test-bundle":"";
  Seal zero;check(zero.establish(valid,error));check(zero.read(valid,output,error));
  check(output.semantic_profile_id==(policy?emucap_rpcs3::private_watchdog::semantic_id_v1:semantic_id));
  for(unsigned shuffle=1;shuffle<=16;++shuffle){
   Resolved bad=valid;bad.mfc_transfers_shuffling=shuffle;Seal birth;
   check(!birth.establish(bad,error));check(!birth.establish(valid,error));
   Seal mutation;check(mutation.establish(valid,error));output.epoch=999;
   check(!mutation.read(bad,output,error));check(output.epoch==999);check(!mutation.read(valid,output,error));
  }
 }
 std::cout<<"active WD policies0/1 resolved shuffling0..16 "<<checks<<" checks PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<" at "<<checks<<"\n";return 1;}
}

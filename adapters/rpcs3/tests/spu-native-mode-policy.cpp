#include "native_profile.h"
#include "emucap_rpcs3_spu_vertical_policy.h"
#include <iostream>
#include <stdexcept>
using namespace emucap_rpcs3::native_profile;
int main(){unsigned checks=0;auto check=[&](bool x){++checks;if(!x)throw std::runtime_error("vertical birth policy failure");};
try {
 namespace p=emucap_rpcs3::spu_vertical_policy;
 struct Case{const char* mode;bool compiled;uint32_t want;};
 const Case cases[]={{nullptr,false,0},{nullptr,true,0},{"",true,p::unavailable},{"wrong",true,p::unavailable},{"mailbox-dma-exit-v1",false,p::unavailable},{"mailbox-dma-exit-v1",true,1}};
 for(const auto& c:cases){
  const auto mode=p::resolve(c.mode,c.compiled);check(mode==c.want);
  Resolved v;v.ppu_decoder=v.spu_decoder=v.mfc_transfers_shuffling=0;v.spu_vertical_policy=mode;
  v.llvm_precompilation=v.spu_cache=v.ppu_prof=v.spu_prof=v.spu_debug=v.ppu_debug=v.ppu_history=false;v.configuration="actual resolved profile";
  Seal seal;std::string error;Receipt receipt;
  check(seal.establish(v,error)==(mode<=1));
  if(mode<=1){check(seal.read(v,receipt,error));v.spu_vertical_policy=1-mode;receipt.epoch=999;
   check(!seal.read(v,receipt,error)&&receipt.epoch==999);v.spu_vertical_policy=mode;check(!seal.read(v,receipt,error));}
 }
 std::cout<<"Native SPU mode absent/valid/invalid/noABI + birth mutation poison "<<checks<<" checks PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}}

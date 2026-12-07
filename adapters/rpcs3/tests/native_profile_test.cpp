#include "native_profile.h"
#include <cstdlib>
#include <iostream>
using namespace emucap_rpcs3::native_profile;
int main() {
  unsigned checks=0;
  auto check=[&](bool value){++checks;if(!value){std::cerr<<"profile check "<<checks<<" failed\n";std::exit(1);}};
  Resolved valid;valid.ppu_decoder=valid.spu_decoder=0;
  valid.llvm_precompilation=valid.spu_cache=valid.ppu_prof=valid.spu_prof=valid.spu_debug=valid.ppu_debug=valid.ppu_history=false;
  valid.configuration="resolved native config A";valid.mfc_transfers_shuffling=0;
  std::string error;Receipt receipt;receipt.epoch=999;
  Seal first;check(!first.read(valid,receipt,error));check(receipt.epoch==999);
  check(first.establish(valid,error));check(first.read(valid,receipt,error));
  check(receipt.epoch==1&&receipt.semantic_profile_id==semantic_id&&receipt.ppu_decoder==0&&receipt.spu_decoder==0&&!receipt.llvm_precompilation);
  for(unsigned field=0;field<11;++field) {
    Resolved changed=valid;
    switch(field) {
      case 0:changed.ppu_decoder=1;break;case 1:changed.spu_decoder=1;break;
      case 2:changed.llvm_precompilation=true;break;case 3:changed.ppu_prof=true;break;
      case 4:changed.spu_prof=true;break;case 5:changed.spu_debug=true;break;
      case 6:changed.ppu_debug=true;break;case 7:changed.ppu_history=true;break;
      case 8:changed.spu_cache=true;break;
      case 9:changed.configuration="resolved native config B";break;
      case 10:changed.mfc_transfers_shuffling=1;break;
    }
    Seal one;check(one.establish(valid,error));
    receipt.epoch=999;check(!one.read(changed,receipt,error));check(receipt.epoch==999);
    check(!one.read(valid,receipt,error)); // Observed mutation cannot be undone.
    if(field<9||field==10){Seal invalid;check(!invalid.establish(changed,error));check(!invalid.establish(valid,error));}
  }
  check(!first.establish(valid,error));check(!first.read(valid,receipt,error));
  Resolved unknown=valid;unknown.mfc_transfers_shuffling=~0u;Seal absent;check(!absent.establish(unknown,error));
  Seal empty;valid.configuration.clear();check(!empty.establish(valid,error));
  std::cout<<"native pre-FXO immutable profile "<<checks<<" checks PASS\n";
}

// The actual Root retained callback, extracted verbatim, with a real Gate/Cut.
// Portable IDM fixture; no Native execution or global writer coverage claim.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "native_root.h"
#include "fxo_lifecycle_gate.h"
#include <iostream>
#include <shared_mutex>
using namespace emucap_rpcs3;
using namespace emucap_rpcs3::native_root;
int main() {
  unsigned checks=0;
  for(unsigned mutation=0;mutation<6;++mutation) {
    for(unsigned at:{1u,3u}) {
      int container=0;
      fxo_lifecycle::Gate gate;
      std::string error;
      if(!gate.bind(&container,error))return 2;
      auto reader=gate.try_read(&container,error);
      if(!reader)return 2;
      std::shared_mutex mutex;
      std::shared_lock idm(mutex);
      const uint64_t generation=7;
      IdentityCut actual_cut(generation,11,*reader,idm);
      const auto* cut=&actual_cut;
      observe::Partial captured;
      captured.capture_generation=generation;captured.capture_serial=11;
      captured.capture_complete=true;captured.exact_identity_complete=true;
      captured.identity_origin=cut->origin();
      unsigned calls=0;
      const std::function<bool()> frozen=[&] {
        if(++calls==at) {
          if(mutation==0)++captured.capture_serial;
          if(mutation==1)++captured.capture_generation;
          if(mutation==2)captured.capture_complete=false;
          if(mutation==3)captured.exact_identity_complete=false;
          if(mutation==4)++captured.identity_origin.serial;
          if(mutation==5)(void)gate.revoke(&container,error);
        }
        return true;
      };
#include "actual-root-retained.inc"
      for(unsigned step=1;step<=at;++step) {
        ++checks;
        const bool accepted=retained();
        if(accepted!=(step<at)) {
          std::cerr<<"Root retained callback accepted changed capture: mutation="
                   <<mutation<<" callback="<<step<<'\n';
          return 1;
        }
      }
      ++checks;
      if(retained()) {
        std::cerr<<"Root retained callback accepted a previously changed capture\n";
        return 1;
      }
    }
  }
  std::cout<<"Root retained capture "<<checks<<" checks PASS\n";
}

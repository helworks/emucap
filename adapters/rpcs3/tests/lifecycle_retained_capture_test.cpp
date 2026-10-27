// Actual producer template with physical Gate; no Native/class-admission claim.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "native_lifecycle.h"
#include "fxo_lifecycle_gate.h"
#include <iostream>
#include <shared_mutex>
#include <stdexcept>
using namespace emucap_rpcs3;
int main() {
  unsigned checks=0;
  for(unsigned mutation=0;mutation<9;++mutation) {
    for(unsigned at:{1u,3u}) {
      int container=0;
      fxo_lifecycle::Gate gate;
      std::string error;
      if(!gate.bind(&container,error))return 2;
      auto reader=gate.try_read(&container,error);
      if(!reader)return 2;
      std::shared_mutex mutex;
      std::shared_lock idm(mutex);
      native_root::IdentityCut cut(7,11,*reader,idm);
      observe::Partial source;
      source.capture_generation=7;source.capture_serial=11;
      source.capture_complete=false; // Actual producer runs before completion.
      source.exact_identity_complete=true;source.identity_origin=cut.origin();
      const auto& origin=source.identity_origin;
      const lifecycle_state::Origin requested{origin.generation,origin.serial,origin.reader,origin.idm_lock};
      unsigned calls=0;
      const auto frozen=[&] {
        if(++calls==at) {
          if(mutation==0)++source.capture_generation;
          if(mutation==1)++source.capture_serial;
          if(mutation==2)source.capture_complete=true;
          if(mutation==3)source.exact_identity_complete=false;
          if(mutation==4)++source.identity_origin.serial;
          if(mutation==5)source.identity_origin.reader=&container;
          if(mutation==6)source.identity_origin.idm_lock=&container;
          if(mutation==7)(void)gate.revoke(&container,error);
          if(mutation==8)throw std::runtime_error("frozen verifier");
        }
        return true;
      };
      const auto retained=native_lifecycle::retain_capture(cut,source,frozen);
      for(unsigned step=1;step<=at;++step) {
        ++checks;
        if(retained(requested,error)!=(step<at)) {
          std::cerr<<"Lifecycle producer accepted changed capture: mutation="
                   <<mutation<<" callback="<<step<<'\n';
          return 1;
        }
      }
      if(mutation!=8) {
        ++checks;
        if(retained(requested,error))return 1;
      }
    }
  }
  // A foreign request fails before invoking a caller callback.
  int container=0;
  fxo_lifecycle::Gate gate;std::string error;
  if(!gate.bind(&container,error))return 2;
  auto reader=gate.try_read(&container,error);if(!reader)return 2;
  std::shared_mutex mutex;std::shared_lock idm(mutex);
  native_root::IdentityCut cut(7,12,*reader,idm);
  observe::Partial source;source.capture_generation=7;source.capture_serial=12;
  source.exact_identity_complete=true;source.identity_origin=cut.origin();
  unsigned calls=0;
  const auto retained=native_lifecycle::retain_capture(cut,source,[&]{++calls;return true;});
  auto requested=lifecycle_state::Origin{7,11,&*reader,&idm};
  ++checks;if(retained(requested,error)||calls)return 1;
  std::cout<<"Lifecycle retained producer "<<checks<<" checks PASS\n";
}

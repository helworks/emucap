// Actual facade template and verifier expression, with real Gate retention.
// Fixture Operation binds a test container; it is not the Native bridge/profile.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "native_fxo_lifetime.h"
#include "fxo_lifecycle_gate.h"
#include <cstdlib>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
using emucap_rpcs3::fxo_lifecycle::Gate;
namespace {
Gate gate;
unsigned checks=0;
void check(bool value){++checks;if(!value){std::cerr<<"facade contract failed "<<checks<<'\n';std::abort();}}
void protected_frame(){check(gate.state().operations>0);}
struct Map {
  unsigned calls=0;
  template<class... Types,class... Args> void init(Args&&...){protected_frame();++calls;}
  template<class Type> void need(){protected_frame();++calls;}
  void reset(){protected_frame();++calls;}
  void clear(){protected_frame();++calls;}
  template<class Serial> void save(Serial&){protected_frame();++calls;}
} actual;
struct Argument {
  Argument(){protected_frame();}
  ~Argument(){protected_frame();}
};
}
namespace emucap_rpcs3::native_fxo_lifetime {
struct Operation::Impl {
  Gate::Operation token;
  explicit Impl(Gate::Operation&& value):token(std::move(value)){}
};
Operation::Operation(const void* container) {
  std::string error;auto token=gate.try_enter(container,error);
  check(bool(token));impl_=std::make_unique<Impl>(std::move(*token));
}
Operation::~Operation()=default;
}
namespace {
void expression() {
  using emucap_rpcs3::native_fxo_lifetime::access_v1;
  access_v1(&actual).init<int>(Argument{});
  check(gate.state().operations==0&&actual.calls==1);
  {
    auto held=access_v1(&actual);
    protected_frame();
    std::string error;check(!gate.try_read(&actual,error));
    held.need<int>();held.reset();held.clear();int data=0;held.save(data);
  }
  check(gate.state().operations==0&&actual.calls==5);
}
void retained_callback() {
  std::string error;
  auto acquired=gate.try_read(&actual,error);check(acquired&&acquired->valid());
  auto& fxo_reader=*acquired;
  const bool enrolled_lifetime=true;
  bool final=false;
  std::function<bool()> original_frozen=[&]{
    if(final)check(gate.revoke(&actual,error));
    return true;
  };
  // This declaration is extracted verbatim from the real consumer source.
#include "actual-retained.inc"
  check(retained());check(retained());
  final=true;
  int published=0;
  if(retained())published=1;
  check(!fxo_reader.valid());
  check(published==0);
  // Invalidity revokes publication; the physical reader is still retained.
  check(gate.state().readers==1);
  acquired.reset();check(gate.state().readers==0);
}
}
int main(int argc,char** argv) {
  std::string error;check(gate.bind(&actual,error));
  if(argc!=2)return 2;
  const std::string selected=argv[1];
  if(selected=="expression")expression();
  else if(selected=="retained")retained_callback();
  else return 2;
  std::cout<<selected<<": "<<checks<<" checks PASS\n";
}

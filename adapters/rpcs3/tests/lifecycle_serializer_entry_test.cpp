// Actual out-of-line frame body and recipe-wrapped SYNTHETIC serializer.
// The serializer TU is compiled -fno-exceptions; no cleanup/unwind claim.
#include "fixture.h"
#include "native_fxo_lifetime.h"
#include "fxo_lifecycle_gate.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>
std::atomic<bool> fixture_saved{false};
int fixture_container=0;
void* const g_fxo=&fixture_container;
emucap_rpcs3::fxo_lifecycle::Gate fixture_gate;
namespace emucap_rpcs3::native_fxo_lifetime {
struct Operation::Impl {
  fxo_lifecycle::Gate::Operation token;
  explicit Impl(fxo_lifecycle::Gate::Operation&& value):token(std::move(value)){}
};
Operation::Operation(const void* container) {
  std::string error;auto token=fixture_gate.try_enter(container,error);
  if(!token)throw std::runtime_error("serializer rejected before mutation");
  impl_=std::make_unique<Impl>(std::move(*token));
}
Operation::~Operation()=default;
#include "actual-outer-frame.inc"
}
int main() {
  unsigned checks=0;
  auto check=[&](bool ok){++checks;if(!ok)std::abort();};
  std::string error;check(fixture_gate.bind(g_fxo,error));
  ppu_thread fixture;utils::serial stream;
  fixture.save(stream);
  check(fixture_saved&&stream.writes==1&&fixture_gate.state().operations==0);
  fixture_saved=false;stream.writes=0;
  auto reader=fixture_gate.try_read(g_fxo,error);check(reader&&reader->valid());
  bool rejected=false;
  try{fixture.save(stream);}catch(const std::runtime_error&){rejected=true;}
  check(rejected&&!fixture_saved&&stream.writes==0);
  check(reader->valid()&&fixture_gate.state().readers==1&&fixture_gate.state().operations==0);
  reader.reset();fixture.save(stream);
  check(fixture_saved&&stream.writes==1);
  std::cout<<"serializer entry "<<checks<<" checks PASS: actual frame/recipe, synthetic body; no Native or clean-unwind claim\n";
}

// Actual Root cut template + identity helper + real Gate; portable lock fixture.
#include "native_root.h"
#include "fxo_lifecycle_gate.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <shared_mutex>
#include <stdexcept>
using namespace emucap_rpcs3;
namespace {
unsigned checks=0,second_calls=0;
int container=0,descriptors[5]{},objects[2]{};
fxo_lifecycle::Gate gate;
enum class Mode {normal,revoke,duplicate,throws};
Mode mode=Mode::normal;
void check(bool v){++checks;if(!v){std::cerr<<"Root identity check failed "<<checks<<'\n';std::abort();}}
void destroy_a(void*) noexcept {}
void destroy_b(void*) noexcept {}
auto first()->std::array<diagnostic_identity::Binding,2> {
  if(mode==Mode::revoke){std::string error;check(gate.revoke(&container,error));}
  if(mode==Mode::throws)throw std::runtime_error("provider");
  return {{{"cellNetCtl.logged_t","logged_t",&descriptors[0],destroy_a,256,1},
           {"cellNetCtl.logged_t","logged_t",&descriptors[1],destroy_a,256,1}}};
}
auto second()->std::array<diagnostic_identity::Binding,2> {
  ++second_calls;
  return {{{"nv4097.logged_t","logged_t",mode==Mode::duplicate?&descriptors[0]:&descriptors[2],destroy_b,256,1},
           {"nv4097.logged_t","logged_t",&descriptors[3],destroy_b,256,1}}};
}
using Entries=std::array<diagnostic_identity::Entry,2>;
Entries entries(){return {{{"logged_t",&descriptors[0],destroy_a,&objects[0]},
                          {"logged_t",&descriptors[2],destroy_b,&objects[1]}}};}
void run() {
  std::string error;check(gate.bind(&container,error));
  diagnostic_identity::register_provider(first);diagnostic_identity::register_provider(second);
  std::shared_mutex mutex;std::shared_lock idm(mutex);
  auto reader=gate.try_read(&container,error);check(reader&&reader->valid());
  native_root::IdentityCut cut(7,11,*reader,idm);
  auto origin=cut.origin();auto frozen=[] {return true;};
  diagnostic_identity::Identification result;const auto good=entries();
  check(native_root::identify_at_cut(good,cut,origin,frozen,result,error));
  check(result.entry_families==std::vector<std::string>{"cellNetCtl.logged_t","nv4097.logged_t"});
  check(result.receipts.size()==2&&result.receipts[0].present&&result.receipts[1].present);
  check(native_root::identify_at_cut(std::span<const diagnostic_identity::Entry>{},cut,origin,frozen,result,error));
  check(result.entry_families.empty()&&!result.receipts[0].present&&!result.receipts[1].present);
  auto rejected=[&](Entries bad) {
    result.entry_families={"old"};result.receipts.push_back({});
    check(!native_root::identify_at_cut(bad,cut,origin,frozen,result,error));
    check(result.entry_families.empty()&&result.receipts.empty());
  };
  auto bad=good;bad[0].descriptor=&descriptors[4];rejected(bad);
  bad=good;bad[0].destroy=destroy_b;rejected(bad);
  bad=good;bad[1]=bad[0];rejected(bad);
  mode=Mode::duplicate;rejected(good);mode=Mode::normal;
  observe::Partial captured;captured.capture_generation=7;captured.capture_serial=11;
  captured.capture_complete=true;captured.identity_origin=origin;captured.exact_identity_complete=true;
  check(native_root::validate_exact_origin(7,captured,cut,error));
  auto probe=captured;probe.capture_generation=6;probe.identity_origin.generation=6;
  check(!native_root::validate_exact_origin(7,probe,cut,error));
  probe=captured;probe.capture_serial=10;probe.identity_origin.serial=10;
  check(!native_root::validate_exact_origin(7,probe,cut,error)); // Same-gen stale nonzero serial.
  probe=captured;probe.capture_complete=false;
  check(!native_root::validate_exact_origin(7,probe,cut,error));
  auto foreign=gate.try_read(&container,error);check(foreign&&foreign->valid());
  native_root::IdentityCut foreign_cut(7,11,*foreign,idm);
  check(!native_root::validate_exact_origin(7,captured,foreign_cut,error));foreign.reset();
  std::shared_mutex other;std::shared_lock other_idm(other);
  native_root::IdentityCut foreign_idm(7,11,*reader,other_idm);
  check(!native_root::validate_exact_origin(7,captured,foreign_idm,error));
  check(!native_root::identify_at_cut(good,cut,origin,[]()->bool{throw std::runtime_error("verifier");},result,error));
  check(result.receipts.empty()&&result.entry_families.empty());
  check(!diagnostic_identity::identify_guarded(good,[](std::string&)->bool {
    throw std::runtime_error("raw verifier");
  },result,error));
  check(result.receipts.empty()&&result.entry_families.empty());
  mode=Mode::throws;second_calls=0;rejected(good);check(second_calls==0);mode=Mode::normal;
  mode=Mode::revoke;second_calls=0;rejected(good);check(second_calls==0);
  check(gate.state().readers==1&&!reader->valid());
  reader.reset();check(gate.reopen(&container,error));mode=Mode::normal;
  reader=gate.try_read(&container,error);check(reader&&reader->valid());
  native_root::IdentityCut final_cut(7,12,*reader,idm);
  second_calls=0;unsigned after_second=0;
  const auto final_frozen=[&] {
    if(second_calls&&++after_second==2)check(gate.revoke(&container,error));
    return true;
  };
  result.entry_families={"old"};
  check(!native_root::identify_at_cut(good,final_cut,final_cut.origin(),final_frozen,result,error));
  check(second_calls==1&&result.receipts.empty()&&result.entry_families.empty());
  check(gate.state().readers==1&&!reader->valid());
}
}
int main(){run();std::cout<<"Root exact identity "<<checks<<" checks PASS (portable contracts only)\n";}

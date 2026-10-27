// SPDX-License-Identifier: GPL-2.0-or-later
// The runner includes this after the byte-exact native numeric-role catalog.
#include "emucap_rpcs3_ppu_interpreter_state.h"
#include "emucap_rpcs3.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
namespace p=emucap_rpcs3::ppu_interpreter_state;
namespace {
unsigned checks=0;emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
void code_a(){}void code_b(){}void code_c(){}void code_d(){}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
namespace logs {registerer::registerer(channel&) {}}
namespace fmt {[[noreturn]]void raw_range_error(std::source_location,usz,usz){std::abort();}[[noreturn]]void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"actual frozen generation");
  p::FrozenBoundary boundary{generation,true};auto fixture=native_numeric_fixture();
  check(fixture.names.size()==p::role_count&&fixture.lut.size()==p::lut_count,"all517 declarations expand539 roles and131072 native numeric slots");
  auto schema=p::known_roles();
  check(schema.size()==fixture.names.size()&&std::equal(schema.begin(),schema.end(),fixture.names.begin()),"production exact native role inventory");
  p::Birth birth;birth.profile.values[0]=1;birth.selected_flags=p::expected_selected(birth.profile);birth.lut_roles=fixture.lut;
  for(std::size_t i=0;i<schema.size();++i){
    const bool zero=schema[i]=="VSLDOI"||schema[i]=="MFOCRF";
    birth.roles.push_back({std::string(schema[i]),zero?nullptr:(i%2?code_a:code_b),{zero?p::Kind::null_role:p::Kind::cpp,0,zero?"":"native_factory"}});
  }
  for(auto role:birth.lut_roles){check(role>0&&role<=schema.size(),"native numeric decoder role in complete inventory");birth.lut.push_back(birth.roles[role-1].target);}
  int owners[5],cells[2];std::string error;p::State baseline,out;
  check(p::seal(owners,birth,birth.profile,error),"complete constructor-derived binding graph seals");
  std::vector<p::Observed> observed;for(const auto& role:birth.roles)observed.push_back({role.role,role.target});
  check(p::project(owners,birth.profile,observed,birth.lut,boundary,baseline,error),"full canonical role/alias/choice/LUT graph projects");
  std::reverse(observed.begin(),observed.end());
  check(p::project(owners,birth.profile,observed,birth.lut,boundary,out,error)&&out==baseline,"role input order does not define semantic identity");
  auto reject=[&](auto owner,auto profile,auto roles,auto lut,const char* why){out=baseline;check(!p::project(owner,profile,roles,lut,boundary,out,error)&&out==baseline&&!error.empty(),why);};
  auto wrong=observed;auto live=std::find_if(wrong.begin(),wrong.end(),[](const auto& v){return v.target!=nullptr;});
  live->target=code_c;reject(owners,birth.profile,wrong,birth.lut,"unknown nonnull target rejects atomically");
  live->target=live->target==code_a?code_b:code_a;
  // Select a definitely different but already registered target.
  const auto original=std::find_if(observed.begin(),observed.end(),[&](const auto& r){return r.role==live->role;});
  live->target=original->target==code_a?code_b:code_a;
  reject(owners,birth.profile,wrong,birth.lut,"known target routed to wrong named role rejects");
  auto lut=birth.lut;auto slot=std::find_if(lut.begin(),lut.end(),[](auto v){return v!=nullptr;});*slot=*slot==code_a?code_b:code_a;
  reject(owners,birth.profile,observed,lut,"known target routed to wrong decoder slot rejects");
  lut=birth.lut;lut.back()=code_c;reject(owners,birth.profile,observed,lut,"last of131072 slots validated");
  wrong=observed;wrong.back()=wrong.front();reject(owners,birth.profile,wrong,birth.lut,"duplicate role does not replace omitted role");
  reject(owners,birth.profile,std::span(observed).first(538),birth.lut,"partial role graph rejects");
  reject(owners,birth.profile,observed,std::span(birth.lut).first(p::lut_count-1),"partial LUT rejects");
  reject(owners+1,birth.profile,observed,birth.lut,"unregistered actual RT owner rejects");
  auto changed=birth.profile;changed.values[7]=1;reject(owners,changed,observed,birth.lut,"current semantic profile must match birth");
  auto moved=birth;for(auto& r:moved.roles)if(r.target)r.target=r.target==code_a?code_c:code_d;
  moved.lut.clear();for(auto id:moved.lut_roles)moved.lut.push_back(moved.roles[id-1].target);
  check(p::seal(owners+1,moved,moved.profile,error),"relocated native pointers register by named roles");
  wrong.clear();for(const auto& r:moved.roles)wrong.push_back({r.role,r.target});
  check(p::project(owners+1,moved.profile,wrong,moved.lut,boundary,out,error)&&out==baseline,"native owner/code relocation never joins state");
  auto choices=birth;choices.roles[0].choice.kind=p::Kind::asmjit;
  check(p::seal(owners+2,choices,choices.profile,error)&&p::project(owners+2,choices.profile,observed,choices.lut,boundary,out,error)&&out!=baseline,"actual selected ASM versus C choice joins witness");
  auto bad=birth;bad.roles[0].choice.kind=p::Kind::unknown;
  check(!p::seal(owners+2,bad,bad.profile,error),"unknown factory choice cannot certify birth");
  bad=birth;bad.roles[0].target=nullptr;
  check(!p::seal(owners+2,bad,bad.profile,error),"unexpected null role cannot certify partial construction");
  check(!p::seal(owners+2,birth,changed,error),"profile change during construction rejects");
  auto alias=birth;alias.roles[0].target=code_c;
  for(std::size_t i=0;i<alias.lut.size();++i)alias.lut[i]=alias.roles[alias.lut_roles[i]-1].target;
  check(p::seal(owners+3,alias,alias.profile,error),"different actual alias graph can seal from complete native constructor");
  wrong.clear();for(const auto& r:alias.roles)wrong.push_back({r.role,r.target});
  check(p::project(owners+3,alias.profile,wrong,alias.lut,boundary,out,error)&&out!=baseline,"changed native code alias relationships join semantic state");
  auto forced=birth;const auto rc=std::find_if(forced.roles.begin(),forced.roles.end(),[](const auto& r){return r.role=="FADD_";});
  rc->choice.flags=2|(1ull<<7);
  check(p::seal(owners+4,forced,forced.profile,error),"native has_rc forces FPCC independently of global option");
  p::begin_trace(owners+4,birth.profile);p::selected_flags(owners+4,birth.selected_flags);
  p::returned(code_a,p::Kind::cpp,0,"actual_factory");p::selected(owners+4,cells,code_a);p::Choice choice;
  check(p::traced_choice(owners+4,cells,code_a,choice,error)&&choice.factory=="actual_factory"&&p::traced_selected_flags(owners+4)==birth.selected_flags,"actual return-to-cell trace retains choice and selected flags");
  p::returned(code_a,p::Kind::cpp,0,"actual_factory");p::selected(owners+4,cells,code_a);
  check(!p::traced_choice(owners+4,cells,code_a,choice,error),"double assignment/factory binding fails closed");
  p::finish_trace(owners+4);
  out=baseline;check(!p::project(owners,birth.profile,observed,birth.lut,{generation,false},out,error)&&out==baseline,"writer/lifetime lease required");
  check(pause.resume(generation),"resume actual generation");
  check(!p::project(owners,birth.profile,observed,birth.lut,boundary,out,error)&&out==baseline,"resumed capture rejects");
  std::cout<<"ppu_interpreter_state: "<<checks<<" checks PASS (131072 native role bounds included)\n";
}

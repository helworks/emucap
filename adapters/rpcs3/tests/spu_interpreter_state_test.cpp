// SPDX-License-Identifier: GPL-2.0-or-later
// Included after the byte-exact native numeric-role catalog by the runner.
#include "emucap_rpcs3_spu_interpreter_state.h"
#include "emucap_rpcs3.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
namespace s=emucap_rpcs3::spu_interpreter_state;
namespace {
unsigned checks=0;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
void code_a(){} void code_b(){} void code_c(){} void code_d(){}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
namespace logs {registerer::registerer(channel&) {}}
namespace fmt {[[noreturn]]void raw_range_error(std::source_location,usz,usz){std::abort();} [[noreturn]]void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto gen=pause.request_pause();
  check(pause.wait_until_quiescent(gen),"actual same frozen generation");
  bool retained=true;
  s::FrozenBoundary boundary{gen,true,true,true,true,[&](uint64_t g){return retained&&g==gen;}};
  const auto fixture=native_numeric_fixture();const auto schema=s::known_roles();
  check(schema.size()==200&&fixture.lut.size()==2048,"complete native owned catalog and decoder size");
  check(std::equal(schema.begin(),schema.end(),fixture.names.begin(),fixture.names.end()),"exact native field inventory/order");
  s::Birth birth;birth.profile.values={1,3,1,2};birth.selected_flags=1;birth.lut_roles=fixture.lut;
  for(std::size_t i=0;i<schema.size();++i)birth.roles.push_back({std::string(schema[i]),i%2?code_a:code_b,{std::string(schema[i]),{}}});
  for(auto role:fixture.lut){check(role&&role<=schema.size(),"native numeric decoder bounds");birth.lut.push_back(birth.roles[role-1].target);}
  int owners[8],cells[2];std::string error;s::State baseline,out;
  check(s::seal(owners,birth,birth.profile,error),"DFMA selected but every actual INIT pack empty seals");
  std::vector<s::Observed> observed;for(const auto& b:birth.roles)observed.push_back({b.role,b.target});
  check(s::project(owners,birth.profile,observed,birth.lut,boundary,baseline,error),"complete graph projects even decoder LLVM");
  const auto field=[&](const char* key){for(const auto& w:baseline.words)if(w.first==key)return w.second;std::abort();};
  check(field("constructor.selected_flags")==1&&field("role.1.flags.count")==0&&field("decoder.invalid_role")==1,"selected config and actual empty Flags pack retained separately");
  std::reverse(observed.begin(),observed.end());
  check(s::project(owners,birth.profile,observed,birth.lut,boundary,out,error)&&out==baseline,"input ordering never changes witness");
  auto reject=[&](auto owner,auto profile,auto roles,auto lut,const char* why){out=baseline;check(!s::project(owner,profile,roles,lut,boundary,out,error)&&out==baseline&&!error.empty(),why);};
  for(std::size_t i=0;i<s::lut_count;++i){auto lut=birth.lut;lut[i]=lut[i]==code_a?code_b:code_a;reject(owners,birth.profile,observed,lut,"every native numeric slot rejects known wrong target");}
  for(std::size_t i=0;i<observed.size();++i){auto roles=observed;roles[i].target=roles[i].target==code_a?code_b:code_a;reject(owners,birth.profile,roles,birth.lut,"every named role rejects registered wrong target");}
  auto roles=observed;roles[0].target=code_c;reject(owners,birth.profile,roles,birth.lut,"unknown target rejects atomically");
  roles=observed;roles[0].target=nullptr;reject(owners,birth.profile,roles,birth.lut,"null target rejects");
  roles=observed;roles[0]=roles[1];reject(owners,birth.profile,roles,birth.lut,"duplicate hides missing field rejects");
  reject(owners,birth.profile,std::span(observed).first(199),birth.lut,"partial catalog rejects");
  reject(owners,birth.profile,observed,std::span(birth.lut).first(2047),"partial decoder rejects");
  reject(owners+1,birth.profile,observed,birth.lut,"unsealed owner rejects");
  for(std::size_t i=0;i<birth.profile.values.size();++i){auto p=birth.profile;p.values[i]^=1;reject(owners,p,observed,birth.lut,"every current/birth config or code platform mismatch rejects");}
  auto relocated=birth;for(auto& b:relocated.roles)b.target=b.target==code_a?code_c:code_d;
  for(std::size_t i=0;i<relocated.lut.size();++i)relocated.lut[i]=relocated.roles[relocated.lut_roles[i]-1].target;
  check(s::seal(owners+1,relocated,relocated.profile,error),"relocated actual code graph seals");
  roles.clear();for(const auto& b:relocated.roles)roles.push_back({b.role,b.target});
  check(s::project(owners+1,relocated.profile,roles,relocated.lut,boundary,out,error)&&out==baseline,"no owner/code address participates in semantic words");
  auto alias=birth;alias.roles[0].target=code_c;for(std::size_t i=0;i<alias.lut.size();++i)alias.lut[i]=alias.roles[alias.lut_roles[i]-1].target;
  roles.clear();for(const auto& b:alias.roles)roles.push_back({b.role,b.target});
  check(s::seal(owners+2,alias,alias.profile,error)&&s::project(owners+2,alias.profile,roles,alias.lut,boundary,out,error)&&out!=baseline,"alias graph change joins state");
  auto bad=birth;bad.roles[0].choice.flags={0};check(!s::seal(owners+3,bad,bad.profile,error),"do not invent DFMA specialization absent from INIT");
  bad=birth;bad.roles[0].choice.factory="HEQ";check(!s::seal(owners+3,bad,bad.profile,error),"wrong actual factory identity rejects");
  bad=birth;bad.selected_flags=0;check(!s::seal(owners+3,bad,bad.profile,error),"selected flags must agree with actual birth config");
  bad=birth;bad.lut_roles.back()=0;check(!s::seal(owners+3,bad,bad.profile,error),"unknown numeric slot rejects at seal");
  auto changed=birth.profile;changed.values[0]=0;check(!s::seal(owners+3,birth,changed,error),"config mutation during ctor rejects");
  check(!s::seal(owners,birth,birth.profile,error),"duplicate live registration cannot replace birth");
  s::begin_trace(owners+3,birth.profile);s::selected_flags(owners+3,1);
  check(s::trace_return(owners+3,code_a,"UNK",{})==code_a,"trace returns exact original native function");s::selected(owners+3,cells,code_a);s::Choice choice;
  check(s::traced_choice(owners+3,cells,code_a,choice,error)&&choice.factory=="UNK"&&choice.flags.empty(),"actual selector return/cell/empty pack provenance");
  s::trace_return(owners+3,code_a,"UNK",{});s::selected(owners+3,cells,code_a);
  check(!s::traced_choice(owners+3,cells,code_a,choice,error),"duplicate assignment trace rejects");s::finish_trace(owners+3);
  s::begin_trace(owners+3,birth.profile);s::begin_trace(owners+4,birth.profile);
  check(!s::traced_selected_flags(owners+3)&&!s::traced_selected_flags(owners+4),"nested constructor trace never certifies either owner");s::finish_trace(owners+3);
  for(unsigned i=0;i<4;++i){auto b=boundary;if(i==0)b.native_lifetimes=false;if(i==1)b.config_lifetime=false;if(i==2)b.code_lifetimes=false;if(i==3)b.all_writers_excluded=false;out=baseline;check(!s::project(owners,birth.profile,observed,birth.lut,b,out,error)&&out==baseline,"every retained lifetime/writer proof required");}
  auto b=boundary;b.verify_retained={};check(!s::project(owners,birth.profile,observed,birth.lut,b,out,error),"missing independent lifetime verifier defaults closed");
  unsigned calls=0;b=boundary;b.verify_retained=[&](uint64_t){return ++calls==1;};out=baseline;check(!s::project(owners,birth.profile,observed,birth.lut,b,out,error)&&out==baseline,"lease rechecked before atomic publication");
  retained=false;reject(owners,birth.profile,observed,birth.lut,"revoked retained lease rejects");retained=true;
  check(s::project_absent(birth.profile,boundary,out,error)&&out!=baseline,"absence explicit without decoder restriction or initialization");
  for(unsigned mode=0;mode<3;++mode){
    emucap_rpcs3::PauseCoordinator local,other;coordinator=&local;const auto g=local.request_pause();other.request_pause();
    unsigned invocations=0;s::FrozenBoundary final_callback{g,true,true,true,true,[&](uint64_t){
      if(++invocations==2){if(mode==2)coordinator=&other;else local.resume(g);}return true;
    }};
    out=baseline;
    const bool ok=mode==1?s::project_absent(birth.profile,final_callback,out,error):s::project(owners,birth.profile,observed,birth.lut,final_callback,out,error);
    check(!ok&&out==baseline&&invocations==2&&!error.empty(),"last verifier revokes generation/coordinator but returns true: no publication");
    coordinator=&pause;
  }
  s::retire(owners+1);reject(owners+1,relocated.profile,roles,relocated.lut,"retired object identity rejects");
  check(pause.resume(gen),"resume actual generation");out=baseline;check(!s::project(owners,birth.profile,observed,birth.lut,boundary,out,error)&&out==baseline,"resumed generation rejects");
  std::cout<<"spu_interpreter_state: "<<checks<<" checks PASS (2048 native bounds +2048 slot substitutions +200 role substitutions)\n";
}

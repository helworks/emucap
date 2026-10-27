// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_vm_globals.h"
#include "emucap_rpcs3.h"
#include <array>
#include <cstdlib>
#include <iostream>
namespace v=emucap_rpcs3::vm_globals;
namespace { unsigned checks=0; emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}} }
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"actual frozen generation");
  v::FrozenBoundary b{generation,true,true};
  std::array<v::AllocationRef,65536> refs{};
  std::array<std::uint32_t,2> secondary{};
  v::State baseline,out;std::string error;
  check(v::project_memory(true,refs,secondary,b,baseline,error),"complete empty allocation table");
  check(baseline.words.size()==131079,"every entry presence and logical ID included");
  check(v::project_memory(true,refs,secondary,b,out,error)&&out==baseline,"repeated table stable");
  refs.back()={true,0xffffffffu};
  check(v::project_memory(true,refs,secondary,b,out,error)&&out!=baseline,"last allocation and global container sentinel retained");
  refs.back()={};secondary[1]=0x70000000;
  check(v::project_memory(true,refs,secondary,b,out,error)&&out!=baseline,"secondary 1MiB area retained");
  secondary[1]=0;
  out=baseline;
  check(!v::project_memory(true,std::span(refs).first(65535),secondary,b,out,error)&&out==baseline,"partial inventory rejected atomically");
  refs[1]={false,123};
  check(!v::project_memory(true,refs,secondary,b,out,error)&&out==baseline,"absent reference cannot hide an ID");
  refs[1]={};
  check(v::project_memory(false,{},secondary,b,out,error)&&out!=baseline,"FXO absence distinct from initialized empty");
  out=baseline;
  check(!v::project_memory(false,refs,secondary,b,out,error)&&out==baseline,"absent table cannot carry entries");
  std::array<std::uint32_t,16> ids{};
  check(v::project_vm(true,0,ids,b,baseline,error),"full native VM ID array");
  ids.back()=0xffffffffu;
  check(v::project_vm(true,0,ids,b,out,error)&&out!=baseline,"freed last VM slot sentinel retained");
  ids.back()=0;
  check(v::project_vm(true,0x2000000,ids,b,out,error)&&out!=baseline,"total virtual allocation retained");
  check(v::project_vm(false,0,ids,b,out,error)&&out!=baseline,"VM global FXO absence represented");
  out=baseline;
  check(!v::project_vm(false,1,ids,b,out,error)&&out==baseline,"absent total cannot contain state");
  check(!v::project_vm(true,0,std::span(ids).first(15),b,out,error)&&out==baseline,"all sixteen slots required");
  check(!v::project_vm(true,0,ids,{generation,false,true},out,error),"writer exclusion required");
  check(!v::project_vm(true,0,ids,{generation,true,false},out,error),"IDM lifetime lease required");
  check(!v::project_vm(true,0,ids,{generation+1,true,true},out,error),"actual generation must match");
  check(pause.resume(generation),"release boundary");
  check(!v::project_vm(true,0,ids,b,out,error),"resumed boundary rejects");
  std::cout<<"rpcs3_vm_globals: "<<checks<<" checks PASS\n";
}

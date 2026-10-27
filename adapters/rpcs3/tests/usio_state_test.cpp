// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_usio_state.h"
#include "emucap_rpcs3.h"
#include <array>
#include <cstdlib>
#include <iostream>
namespace u=emucap_rpcs3::usio_state;
namespace {unsigned checks=0;emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto gen=pause.request_pause();
  check(pause.wait_until_quiescent(gen),"actual frozen generation");
  u::FrozenBoundary b{gen,true};std::array<std::uint8_t,65> backup{};
  std::array<std::uint8_t,64> a{},c{};u::View view{true,backup,{a,c}};
  u::State baseline,out;std::string error;
  check(u::project(view,b,baseline,error),"complete backup and card arrays");
  check(u::project(view,b,out,error)&&out==baseline,"repeated bytes stable");
  backup.back()=255;
  check(u::project(view,b,out,error)&&out!=baseline,"partial last packed word retains final byte");
  backup.back()=0;c.back()=255;
  check(u::project(view,b,out,error)&&out!=baseline,"last card final byte retained");
  c.back()=0;a[0]=1;c[0]=2;
  check(u::project(view,b,out,error),"distinct card payloads captured");
  const auto ordered=out;std::swap(view.cards[0],view.cards[1]);
  check(u::project(view,b,out,error)&&out!=ordered,"player card order retained");
  std::swap(view.cards[0],view.cards[1]);a[0]=0;c[0]=0;
  view.backup=std::span(backup).first(64);
  check(u::project(view,b,out,error)&&out!=baseline,"backup extent part of state");
  view.backup=backup;out=baseline;view.cards[1]=std::span(c).first(63);
  check(!u::project(view,b,out,error)&&out==baseline,"partial card rejected atomically");
  view.cards[1]=c;view.present=false;
  check(!u::project(view,b,out,error)&&out==baseline,"absent FXO cannot hide backing");
  view={};check(u::project(view,b,out,error)&&out!=baseline,"verified absent differs from initialized state");
  check(!u::project(view,{gen,false},out,error),"full writer exclusion required");
  check(!u::project(view,{gen+1,true},out,error),"actual generation required");
  check(pause.resume(gen),"resume");
  check(!u::project(view,b,out,error),"resumed buffers reject");
  std::cout<<"rpcs3_usio_state: "<<checks<<" checks PASS\n";
}

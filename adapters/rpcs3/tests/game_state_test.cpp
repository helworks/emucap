// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_game_state.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
namespace g=emucap_rpcs3::game_state;
namespace {unsigned checks=0;emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto gen=pause.request_pause();
  check(pause.wait_until_quiescent(gen),"actual frozen generation");
  g::FrozenBoundary b{gen,true};g::View view;view.version_present=true;view.board_present=true;
  view.board_logical_file="dev_hdd1/caches/board_storage.bin";
  g::State baseline,out;std::string error;
  check(g::project(view,b,baseline,error),"complete version and board state");
  check(g::project(view,b,out,error)&&out==baseline,"repeat state stable");
  view.version=0x8000000000000000ull;
  check(g::project(view,b,out,error)&&out!=baseline,"full 64-bit software version retained");
  view.version=0;view.board.back()=255;
  check(g::project(view,b,out,error)&&out!=baseline,"last byte of actual board read retained");
  view.board.back()=0;view.board_written=true;
  check(g::project(view,b,out,error)&&out!=baseline,"pending board persistence retained");
  view.board_written=false;view.board_logical_file="other-registered-resource";
  check(g::project(view,b,out,error)&&out!=baseline,"logical backing reference retained");
  view.board_logical_file.clear();out=baseline;
  check(!g::project(view,b,out,error)&&out==baseline,"unknown backing fails atomically");
  view.board_logical_file="/tmp/launch-123/board_storage.bin";
  check(!g::project(view,b,out,error)&&out==baseline,"native absolute path not canonical identity");
  view={};
  check(g::project(view,b,out,error)&&out!=baseline,"both FXOs absent distinct from initialized empty");
  view.version_present=true;
  check(g::project(view,b,out,error)&&out!=baseline,"independent FXO presence retained");
  check(!g::project(view,{gen,false},out,error),"full writer/lifecycle exclusion required");
  check(!g::project(view,{gen+1,true},out,error),"actual generation required");
  check(pause.resume(gen),"resume");
  check(!g::project(view,b,out,error),"resumed state rejects");
  std::cout<<"rpcs3_game_state: "<<checks<<" checks PASS\n";
}

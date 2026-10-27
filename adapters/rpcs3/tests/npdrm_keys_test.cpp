// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Crypto/unedat.h"
#include "emucap_rpcs3_npdrm_keys.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
namespace k=emucap_rpcs3::npdrm_keys;
namespace {unsigned checks=0;emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
namespace logs {registerer::registerer(channel&) {}}
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto gen=pause.request_pause();
  check(pause.wait_until_quiescent(gen),"actual frozen generation");
  k::FrozenBoundary b{gen,true};k::State baseline,out;std::string error;
  loaded_npdrm_keys keys;
  check(k::capture(&keys,b,baseline,error),"actual native empty key state");
  check(k::capture(&keys,b,out,error)&&out==baseline,"repeated capture stable");
  keys.dec_keys[15]=u128{1}<<127;
  check(k::capture(&keys,b,out,error)&&out!=baseline,"last byte of last key retained");
  keys.dec_keys[15]=u128{};keys.dec_keys_pos=0x100000000ull;
  check(k::capture(&keys,b,out,error)&&out!=baseline,"full 64-bit ring cursor retained");
  keys.dec_keys_pos=0;keys.one_time_key=u128{0x123456789abcdef0ull}<<64;
  check(k::capture(&keys,b,out,error)&&out!=baseline,"one-time key high half retained");
  keys.one_time_key={};keys.npdrm_fds=17;
  check(k::capture(&keys,b,out,error)&&out!=baseline,"native open-key file count retained");
  keys.npdrm_fds=0;
  check(k::capture(nullptr,b,out,error)&&out!=baseline,"absent FXO distinct from empty keyring");
  const u128 value=0xfedcba9876543210ull;keys.install_decryption_key(value);
  check(k::capture(&keys,b,out,error)&&out!=baseline,"actual native key install changes witness");
  const auto position=keys.dec_keys_pos.load();const auto first=keys.dec_keys[0].load();
  check(k::capture(&keys,b,baseline,error)&&baseline==out,"native installed state stable");
  check(keys.dec_keys_pos.load()==position&&keys.dec_keys[0].load()==first,"capture does not consume keyring");
  check(!k::capture(&keys,{gen,false},out,error)&&out==baseline,"writer lease required atomically");
  check(!k::capture(&keys,{gen+1,true},out,error),"actual generation required");
  check(pause.resume(gen),"resume frozen generation");
  check(!k::capture(&keys,b,out,error),"resumed keyring cannot capture");
  std::cout<<"rpcs3_npdrm_keys: "<<checks<<" checks PASS\n";
}

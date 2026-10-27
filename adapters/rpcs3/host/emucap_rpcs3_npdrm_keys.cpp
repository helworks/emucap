// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Crypto/unedat.h"
#include "emucap_rpcs3_npdrm_keys.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::npdrm_keys {
namespace {
bool valid(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!pause||!pause->is_quiescent(b.generation)){
    error="NPDRM keyring requires same-generation FXO/CPU/file/loader exclusion";return false;
  }
  return true;
}
void word(State& state,std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);}
}
bool capture(const ::loaded_npdrm_keys* source,const FrozenBoundary& b,State& output,std::string& error){
  if(!valid(b,error))return false;
  State state;word(state,"schema",0x4e5044524d4b5901ull);word(state,"present",source!=nullptr);
  if(source){
    static_assert(std::extent_v<decltype(source->dec_keys)> == 16);
    word(state,"cursor",source->dec_keys_pos.load());word(state,"open_files",source->npdrm_fds.load());
    for(std::size_t i=0;i<std::size(source->dec_keys);++i){
      const auto value=source->dec_keys[i].load();const auto key="key."+std::to_string(i);
      word(state,key+".lo",static_cast<std::uint64_t>(value));word(state,key+".hi",static_cast<std::uint64_t>(value>>64));
    }
    word(state,"one_time.lo",static_cast<std::uint64_t>(source->one_time_key));
    word(state,"one_time.hi",static_cast<std::uint64_t>(source->one_time_key>>64));
  }
  if(!valid(b,error))return false;
  output=std::move(state);error.clear();return true;
}
}

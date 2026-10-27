// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_usio_state.h"
#include "emucap_rpcs3.h"
#include <algorithm>
namespace emucap_rpcs3::usio_state {
namespace {
void word(State& state,std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);}
void bytes(State& state,const std::string& key,std::span<const std::uint8_t> data){
  word(state,key+".bytes",data.size());
  for(std::size_t i=0;i<data.size();i+=8){
    std::uint64_t value=0;
    for(std::size_t j=0;j<std::min<std::size_t>(8,data.size()-i);++j)value|=std::uint64_t(data[i+j])<<(j*8);
    word(state,key+".unit."+std::to_string(i/8),value);
  }
}
}
bool valid_boundary(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!pause||!pause->is_quiescent(b.generation)){
    error="USIO buffers require actual same-generation FXO/CPU/USB/file/UI writer exclusion";return false;
  }
  return true;
}
bool project(const View& view,const FrozenBoundary& b,State& output,std::string& error){
  if(!valid_boundary(b,error))return false;
  if((!view.present&&(!view.backup.empty()||!view.cards.empty()))||view.backup.size()>0x100000||view.cards.size()>16){
    error="USIO presence or complete native buffer bounds invalid";return false;
  }
  for(const auto card:view.cards)if(card.size()!=64){error="USIO card payload must contain all 64 native bytes";return false;}
  State state;word(state,"schema",0x5553494f53544101ull);word(state,"present",view.present);
  if(view.present){
    bytes(state,"backup",view.backup);word(state,"cards.count",view.cards.size());
    for(std::size_t i=0;i<view.cards.size();++i)bytes(state,"card."+std::to_string(i),view.cards[i]);
  }
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
}

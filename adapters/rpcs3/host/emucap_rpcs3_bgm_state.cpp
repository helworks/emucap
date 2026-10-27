// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/Modules/cellSysutil.h"
#include "emucap_rpcs3_bgm_state.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::bgm_state {
namespace {void word(State& state,std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);}}
bool valid_boundary(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!pause||!pause->is_quiescent(b.generation)){
    error="BGM state requires same-generation FXO/CPU/UI/auxiliary writer exclusion";return false;
  }
  return true;
}
bool project(const ::CellSysutilBgmPlaybackStatus* status,const ::CellSysutilBgmPlaybackExtraParam* param,
    const FrozenBoundary& b,State& output,std::string& error){
  if(!valid_boundary(b,error))return false;
  if((status==nullptr)!=(param==nullptr)){error="BGM status and parameters must share native FXO presence";return false;}
  State state;word(state,"schema",0x42474d5354415401ull);word(state,"present",status!=nullptr);
  if(status){
    word(state,"player",status->playerState);word(state,"enable",status->enableState);
    word(state,"fade_ratio",status->currentFadeRatio);
    for(std::size_t i=0;i<std::size(status->contentId);++i)
      word(state,"content."+std::to_string(i),static_cast<unsigned char>(status->contentId[i]));
    // The whole status struct is copied to guest RAM, including reserved bytes.
    for(std::size_t i=0;i<std::size(status->reserved);++i)
      word(state,"status.reserved."+std::to_string(i),static_cast<unsigned char>(status->reserved[i]));
    auto fade=[&](const char* key,auto value){word(state,key,static_cast<std::uint32_t>(static_cast<std::int32_t>(value)));};
    fade("system.fade_in",param->systemBgmFadeInTime);fade("system.fade_out",param->systemBgmFadeOutTime);
    fade("game.fade_in",param->gameBgmFadeInTime);fade("game.fade_out",param->gameBgmFadeOutTime);
    for(std::size_t i=0;i<std::size(param->reserved);++i)
      word(state,"param.reserved."+std::to_string(i),static_cast<unsigned char>(param->reserved[i]));
  }
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
}

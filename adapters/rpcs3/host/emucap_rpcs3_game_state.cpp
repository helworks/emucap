// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_game_state.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::game_state {
namespace {void word(State& state,std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);}}
bool valid_boundary(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!pause||!pause->is_quiescent(b.generation)){
    error="game state requires actual same-generation FXO/CPU/file/loader/teardown exclusion";return false;
  }
  return true;
}
bool project(const View& view,const FrozenBoundary& b,State& output,std::string& error){
  if(!valid_boundary(b,error))return false;
  if(view.board_present&&(view.board_logical_file.empty()||view.board_logical_file.front()=='/'||
      view.board_logical_file.find('\0')!=std::string::npos||view.board_logical_file.find('\\')!=std::string::npos)){
    error="board storage requires a registered stable logical backing identity";return false;
  }
  State state;word(state,"schema",0x47414d4553544101ull);
  word(state,"version.present",view.version_present);
  if(view.version_present)word(state,"version.value",view.version);
  word(state,"board.present",view.board_present);
  if(view.board_present){
    word(state,"board.written",view.board_written);word(state,"board.bytes",view.board.size());
    for(std::size_t i=0;i<view.board.size();++i)word(state,"board.byte."+std::to_string(i),view.board[i]);
    word(state,"board.file.length",view.board_logical_file.size());
    for(std::size_t i=0;i<view.board_logical_file.size();++i)
      word(state,"board.file.byte."+std::to_string(i),static_cast<unsigned char>(view.board_logical_file[i]));
  }
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_small_metadata.h"
#include "emucap_rpcs3_sysutil.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::small_metadata {
namespace {void word(State& state,std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);}}
bool valid_boundary(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!pause||!pause->is_quiescent(b.generation)){
    error="small metadata requires actual same-generation FXO/CPU/UI/loader/teardown exclusion";return false;
  }
  return true;
}
bool project(const View& v,const FrozenBoundary& b,State& output,std::string& error){
  if(!valid_boundary(b,error))return false;
  if(v.eula_check_registered||v.eula_show_registered){error="EULA retains opaque pending native callback work";return false;}
  if((!v.exec_present&&v.execdata)||(!v.eula_present&&v.eula_status)||(!v.trophy_present&&!v.trophy_name.empty())){
    error="absent metadata FXO cannot contain native fields";return false;
  }
  State state;word(state,"schema",0x534d414c4c4d4501ull);
  word(state,"exec.present",v.exec_present);if(v.exec_present)word(state,"exec.data",v.execdata);
  word(state,"eula.present",v.eula_present);
  if(v.eula_present){word(state,"eula.status",v.eula_status);word(state,"eula.check_registered",v.eula_check_registered);word(state,"eula.show_registered",v.eula_show_registered);}
  word(state,"trophy.present",v.trophy_present);
  if(v.trophy_present){
    word(state,"trophy.name.length",v.trophy_name.size());
    for(std::size_t i=0;i<v.trophy_name.size();++i)word(state,"trophy.name.byte."+std::to_string(i),static_cast<unsigned char>(v.trophy_name[i]));
  }
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
bool capture(const FrozenBoundary& b,State& output,std::string& error){
  if(!valid_boundary(b,error))return false;
  sysutil::State callbacks;
  if(!sysutil::capture({b.generation,b.all_writers_excluded},callbacks,error))return false;
  View view;
  if(!observe_exec(b,view,error)||!observe_eula(b,view,error)||!observe_trophy(b,view,error))return false;
  return project(view,b,output,error);
}
}

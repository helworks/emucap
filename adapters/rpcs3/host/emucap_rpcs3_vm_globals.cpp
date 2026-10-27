// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_vm_globals.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::vm_globals {
namespace {
bool fail(std::string& error,const char* why){error=why;return false;}
void word(State& out,std::string key,std::uint64_t value){out.words.emplace_back(std::move(key),value);}
}
bool valid_boundary(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.idm_read_locked||!pause||!pause->is_quiescent(b.generation))
    return fail(error,"VM globals require same-generation quiescence and pinned FXO/IDM/container writers");
  return true;
}
bool project_memory(bool present,std::span<const AllocationRef> refs,std::array<std::uint32_t,2> secondary,
    const FrozenBoundary& b,State& output,std::string& error){
  if(!valid_boundary(b,error))return false;
  if((present&&refs.size()!=65536)||(!present&&(!refs.empty()||secondary[0]||secondary[1])))
    return fail(error,"complete actual memory allocation table or explicit absence required");
  State state;word(state,"schema",0x564d414c4c4f4301ull);word(state,"version",1);
  word(state,"present",present);word(state,"slots",refs.size());word(state,"secondary.count",2);
  word(state,"secondary.64k",secondary[0]);word(state,"secondary.1m",secondary[1]);
  for(std::size_t i=0;i<refs.size();++i){
    if(!refs[i].present&&refs[i].container_id)return fail(error,"absent allocation has a container ID");
    const auto key="allocation."+std::to_string(i);
    word(state,key+".present",refs[i].present);word(state,key+".container",refs[i].container_id);
  }
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
bool project_vm(bool present,std::uint32_t total,std::span<const std::uint32_t> ids,
    const FrozenBoundary& b,State& output,std::string& error){
  if(!valid_boundary(b,error))return false;
  if(ids.size()!=16||(!present&&total))return fail(error,"complete native VM IDs and exact global presence required");
  State state;word(state,"schema",0x564d474c4f424101ull);word(state,"version",1);
  word(state,"present",present);word(state,"total_vsize",total);word(state,"ids.count",ids.size());
  for(std::size_t i=0;i<ids.size();++i)word(state,"id."+std::to_string(i),ids[i]);
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
}

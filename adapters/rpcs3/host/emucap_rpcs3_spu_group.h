// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
namespace emucap_rpcs3::spu_group {
using Words=std::vector<std::pair<std::string,uint64_t>>;
struct State {uint32_t guest_id=0;Words words;};
enum class ReferenceKind {spu,ppu,queue,container};
// Only actual enumerated objects retained at this boundary may be enrolled.
// Lookup never dereferences an unknown pointer or hashes host addresses.
class References {
 struct Entry {ReferenceKind kind;const void*pointer;uint32_t id;};
 std::vector<Entry> entries_;
public:
 bool add(ReferenceKind kind,const void*pointer,uint32_t id,std::string&error){
  if(!pointer||!id){error="SPU group reference lacks pinned identity";return false;}
  for(const auto&e:entries_)if(e.pointer==pointer||(e.kind==kind&&e.id==id)){
   error="duplicate or cross-kind SPU group reference";return false;
  }
  entries_.push_back({kind,pointer,id});error.clear();return true;
 }
 bool resolve(ReferenceKind kind,const void*pointer,uint32_t&id,std::string&error)const{
  if(!pointer){id=0;return true;}
  for(const auto&e:entries_)if(e.kind==kind&&e.pointer==pointer){id=e.id;return true;}
  error="unknown typed SPU group reference";return false;
 }
};
struct Boundary {
 uint64_t generation=0;
 // Caller retains actual FXO/IDM/CPU/group/queue/container/code lifetimes and
 // excludes all creators, teardown, CPU/HLE/DMA/reservation/auxiliary writers.
 // Callback validates those physical holds, not a profile/receipt flag.
 std::function<bool(uint64_t,std::string&)> verify;
};
inline bool valid(const Boundary&b,std::string&error){
 if(!b.generation||!b.verify){error="SPU group retained boundary verifier missing";return false;}
 bool ok=false;
#if defined(__cpp_exceptions)
 try{ok=b.verify(b.generation,error);}catch(...){error="SPU group retained verifier threw";return false;}
#else
 ok=b.verify(b.generation,error);
#endif
 if(!ok&&error.empty())error="SPU group retained boundary revoked";
 return ok;
}
template<class NativeGroup>
bool capture(const NativeGroup&g,const Boundary&boundary,const References&refs,State&output,std::string&error){
 if(!valid(boundary,error))return false;
 State result{static_cast<uint32_t>(g.id),{}};
 if(!result.guest_id){error="SPU group has no guest identity";return false;}
 auto put=[&](std::string name,uint64_t value){result.words.emplace_back(std::move(name),value);};
 auto ref=[&](const char*name,ReferenceKind kind,const void*pointer){
  uint32_t id=0;if(!refs.resolve(kind,pointer,id,error))return false;put(name,id);return true;
 };
 put("schema",1);put("id",g.id);put("name.size",g.name.size());
 for(size_t i=0;i<g.name.size();++i)put("name."+std::to_string(i),static_cast<unsigned char>(g.name[i]));
 put("max_num",g.max_num);put("mem_size",g.mem_size);put("type",uint64_t(int64_t(g.type)));
 if(!ref("container",ReferenceKind::container,g.ct))return false;
 put("has_scheduler_context",g.has_scheduler_context);put("max_run",g.max_run);
 put("init",g.init.load());put("priority",g.prio.load().all);
 put("run_state",static_cast<uint32_t>(g.run_state.load()));put("exit_status",uint64_t(int64_t(g.exit_status.load())));
 put("join_state",g.join_state.load());put("running",g.running.load());put("spurs_running",g.spurs_running.load());
 put("stop_count",g.stop_count.load());put("wait_term_count",g.wait_term_count.load());
 put("waiter_spu_index",g.waiter_spu_index);
 if(!ref("waiter",ReferenceKind::ppu,g.waiter))return false;
 put("set_terminate",g.set_terminate);
 for(size_t i=0;i<g.threads.size();++i){
  const auto key="slot."+std::to_string(i)+".";
  uint32_t id=0;
  if(!refs.resolve(ReferenceKind::spu,g.threads[i].get(),id,error))return false;
  put(key+"thread",id);
  // Native pairs value-initialize entry points; vectors/args are constructed
  // even in unused slots. No SPU/channel object is dereferenced here.
  put(key+"entry",g.imgs[i].first);put(key+"segments",g.imgs[i].second.size());
  for(size_t n=0;n<g.imgs[i].second.size();++n){
   const auto&segment=g.imgs[i].second[n];const auto prefix=key+"segment."+std::to_string(n)+".";
   put(prefix+"type",uint64_t(int64_t(static_cast<int32_t>(segment.type))));
   put(prefix+"ls",static_cast<uint32_t>(segment.ls));put(prefix+"size",static_cast<uint32_t>(segment.size));
   put(prefix+"addr",static_cast<uint32_t>(segment.addr)); // Native union padding is not guest state.
  }
  for(size_t n=0;n<g.args[i].size();++n)put(key+"arg."+std::to_string(n),g.args[i][n]);
 }
 for(size_t i=0;i<g.threads_map.size();++i)put("map."+std::to_string(i),uint64_t(int64_t(g.threads_map[i])));
 if(!ref("ep_run",ReferenceKind::queue,g.ep_run.get())||
    !ref("ep_exception",ReferenceKind::queue,g.ep_exception.get())||
    !ref("ep_sysmodule",ReferenceKind::queue,g.ep_sysmodule.get()))return false;
 if(!valid(boundary,error))return false;
 output=std::move(result);error.clear();return true;
}
}

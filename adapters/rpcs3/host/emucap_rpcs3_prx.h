// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace emucap_rpcs3::prx {
// Const logical lv2_prx projection at pin 2d103407f8715a4feff64012bd2d195878965822.
// Caller owns one frozen boundary and pins PRX/parent/linkage/VM/VFS lifetimes,
// excluding loader/unloader and all writers of the included metadata. No lazy
// FXO access, native save, VM access, I/O, lifecycle call or scheduling occurs.
//
// Pointer keys in References are NEVER dereferenced or emitted. Register only
// independently verified native objects/backings and real guest VFS mappings;
// assigning an arbitrary guest address/identity to an unknown pointer is invalid.
// This captures PRX records, not the mutable target linkage inventory or RAM.
// Disposable compiler caches/hints (attr/cache/funcs/excluded_funcs) are
// explicitly excluded; see rpcs3-prx.md for every inherited field. Stub register
// constants also feed precompile key discovery, so their logical data is kept.
using Words=std::vector<std::pair<std::string,std::uint64_t>>;
struct State {std::uint32_t guest_id=0;Words words;};
enum class ImportKind : std::uint32_t {function=1,variable=2};
struct ImportIdentity {std::string library;std::uint32_t nid=0;ImportKind kind{};};
namespace detail {
inline bool fail(std::string& error,const char* message){error=message;return false;}
inline void word(State& state,std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);}
template<typename Bytes>
void bytes(State& state,const std::string& key,const Bytes& value){
  word(state,key+".size",value.size());
  std::size_t i=0;
  for(auto byte:value)word(state,key+"."+std::to_string(i++),static_cast<unsigned char>(byte));
}
template<typename T,std::size_t N>
void bytes(State& state,const std::string& key,const T (&value)[N]){
  word(state,key+".size",N);
  for(std::size_t i=0;i<N;++i)word(state,key+"."+std::to_string(i),static_cast<unsigned char>(value[i]));
}
inline bool same(const ImportIdentity& a,const ImportIdentity& b){return a.library==b.library && a.nid==b.nid && a.kind==b.kind;}
} // namespace detail

class References {
  struct Module {const void* address;std::uint32_t id;};
  struct Memory {const void* address;std::uint32_t guest;std::uint64_t size;};
  struct Path {std::string native,guest;};
  struct Import {const void* address;ImportIdentity identity;};
  std::vector<Module> modules_;
  std::vector<Memory> memory_;
  std::vector<Path> paths_;
  std::vector<Import> imports_;
public:
  // Register the actual ppu_module<lv2_obj> BASE address, matching parent type.
  template<typename NativeModule>
  bool add_module(std::uint32_t id,const NativeModule& module,std::string& error){
    if(!id)return detail::fail(error,"PRX module reference has no guest ID");
    for(const auto& m:modules_){
      if(m.address==&module){
        if(m.id!=id)return detail::fail(error,"ambiguous PRX parent reference");
        error.clear();return true;
      }
      if(m.id==id)return detail::fail(error,"duplicate PRX module guest ID");
    }
    modules_.push_back({&module,id});error.clear();return true;
  }
  // Exact pointer-to-verified-guest-region association, no pointer arithmetic.
  bool add_memory(const void* pointer,std::uint32_t guest,std::uint64_t size,std::string& error){
    if(!pointer || size>(std::uint64_t{1}<<32)-guest)
      return detail::fail(error,"invalid PRX guest backing region");
    for(const auto& m:memory_)if(m.address==pointer){
      if(m.guest!=guest || m.size!=size)return detail::fail(error,"ambiguous PRX memory reference");
      error.clear();return true;
    }
    memory_.push_back({pointer,guest,size});error.clear();return true;
  }
  // The caller must obtain this from an actual frozen VFS mapping. The explicit
  // vfs:/ tag prevents treating a bare absolute host filename as guest identity.
  bool add_path(std::string native,std::string guest,std::string& error){
    if(native.empty() || guest.size()<=5 || guest.compare(0,5,"vfs:/")!=0)
      return detail::fail(error,"PRX file identity must be resolved guest VFS identity");
    for(const auto& p:paths_)if(p.native==native){
      if(p.guest!=guest)return detail::fail(error,"ambiguous PRX file identity");
      error.clear();return true;
    }
    paths_.push_back({std::move(native),std::move(guest)});error.clear();return true;
  }
  bool add_import(const void* pointer,ImportIdentity identity,std::string& error){
    if(!pointer || identity.library.empty() ||
       (identity.kind!=ImportKind::function && identity.kind!=ImportKind::variable))
      return detail::fail(error,"unknown PRX linkage identity");
    for(const auto& imp:imports_)if(imp.address==pointer){
      if(!detail::same(imp.identity,identity))return detail::fail(error,"ambiguous PRX linkage reference");
      error.clear();return true;
    }
    imports_.push_back({pointer,std::move(identity)});error.clear();return true;
  }
  bool module_id(const void* pointer,std::uint32_t& id)const{
    for(const auto& m:modules_)if(m.address==pointer){id=m.id;return true;}return false;
  }
  bool memory(const void* pointer,std::uint32_t& guest,std::uint64_t& size)const{
    for(const auto& m:memory_)if(m.address==pointer){guest=m.guest;size=m.size;return true;}return false;
  }
  bool path(const std::string& native,std::string& guest)const{
    for(const auto& p:paths_)if(p.native==native){guest=p.guest;return true;}return false;
  }
  const ImportIdentity* import(const void* pointer)const{
    for(const auto& imp:imports_)if(imp.address==pointer)return &imp.identity;return nullptr;
  }
};
namespace detail {
template<typename Segments>
bool segments(State& out,const std::string& prefix,const Segments& segments,
              bool require_backing,const References& refs,std::string& error){
  word(out,prefix+".count",segments.size());
  for(std::size_t i=0;i<segments.size();++i){
    const auto& seg=segments[i];const auto key=prefix+"."+std::to_string(i);
    if(std::uint64_t(seg.size)>(std::uint64_t{1}<<32)-seg.addr)
      return fail(error,"PRX segment wraps guest address space");
    word(out,key+".addr",seg.addr);word(out,key+".size",seg.size);
    word(out,key+".type",seg.type);word(out,key+".flags",seg.flags);word(out,key+".filesz",seg.filesz);
    word(out,key+".backing.present",seg.ptr!=nullptr);
    if(seg.ptr){
      std::uint32_t guest=0;std::uint64_t size=0;
      if(!refs.memory(seg.ptr,guest,size) || guest!=seg.addr || size<seg.size)
        return fail(error,"unknown or mismatched PRX segment backing");
      word(out,key+".backing.guest",guest);
    }else if(require_backing && seg.size){
      return fail(error,"PRX segment has no represented backing");
    }
  }
  return true;
}
} // namespace detail

template<typename NativePrx>
bool capture(std::uint32_t id,const NativePrx& module,const References& refs,
             State& output,std::string& error){
  if(!id)return detail::fail(error,"PRX has no guest ID");
  const auto state=module.state.load();
  if(state>5)return detail::fail(error,"unknown PRX lifecycle state");
  std::string path;
  if(!module.path.empty() && !refs.path(module.path,path))
    return detail::fail(error,"unknown PRX guest VFS identity");
  std::uint32_t parent=0;
  if(module.parent && !refs.module_id(module.parent,parent))
    return detail::fail(error,"unknown PRX parent module reference");
  State out{id,{}};
  detail::word(out,"schema",0x5250435052580001ull);
  detail::word(out,"native_type",0x23000000u);
  detail::word(out,"state",state);detail::word(out,"exists",module.exists.load());
  detail::word(out,"hle_data",module.hle_data);
  detail::bytes(out,"sha1",module.sha1);detail::bytes(out,"name",module.name);
  detail::word(out,"path.present",!module.path.empty());detail::bytes(out,"path",path);
  detail::word(out,"file.offset",static_cast<std::uint64_t>(module.offset));
  detail::word(out,"start",module.start.addr());detail::word(out,"stop",module.stop.addr());
  detail::word(out,"prologue",module.prologue.addr());detail::word(out,"epilogue",module.epilogue.addr());
  detail::word(out,"exit",module.exit.addr());
  detail::bytes(out,"module.name",module.module_info_name);
  detail::bytes(out,"module.version",module.module_info_version);
  detail::word(out,"module.attributes",static_cast<std::uint16_t>(module.module_info_attributes));
  detail::word(out,"imports.start",module.imports_start);detail::word(out,"imports.end",module.imports_end);
  detail::word(out,"exports.start",module.exports_start);detail::word(out,"exports.end",module.exports_end);
  detail::bytes(out,"loaded_flags",module.m_loaded_flags);
  detail::bytes(out,"external_loaded_flags",module.m_external_loaded_flags);
  std::vector<std::pair<std::uint32_t,std::uint32_t>> specials;
  for(const auto& item:module.specials)specials.emplace_back(item.first,item.second);
  std::sort(specials.begin(),specials.end());detail::word(out,"special.count",specials.size());
  for(std::size_t i=0;i<specials.size();++i){
    const auto key="special."+std::to_string(i);
    detail::word(out,key+".nid",specials[i].first);detail::word(out,key+".addr",specials[i].second);
  }
  if(!detail::segments(out,"segment",module.segs,true,refs,error) ||
     !detail::segments(out,"section",module.secs,false,refs,error))return false;
  detail::word(out,"reloc.count",module.relocs.size());
  for(std::size_t i=0;i<module.relocs.size();++i){
    const auto& reloc=module.relocs[i];const auto key="reloc."+std::to_string(i);
    detail::word(out,key+".addr",reloc.addr);detail::word(out,key+".type",reloc.type);detail::word(out,key+".data",reloc.data);
  }
  detail::word(out,"patch.count",module.applied_patches.size());
  for(std::size_t i=0;i<module.applied_patches.size();++i)
    detail::word(out,"patch."+std::to_string(i),module.applied_patches[i]);
  detail::word(out,"address_map.count",module.addr_to_seg_index.size());
  std::size_t index=0;
  for(const auto& item:module.addr_to_seg_index){
    if(item.second>=module.segs.size())return detail::fail(error,"invalid PRX segment map index");
    const auto key="address_map."+std::to_string(index++);
    detail::word(out,key+".addr",item.first);detail::word(out,key+".index",item.second);
  }
  detail::word(out,"parent.id",parent);
  detail::word(out,"local_bounds.start",module.local_bounds.first);detail::word(out,"local_bounds.end",module.local_bounds.second);
  detail::word(out,"jit_bounds.present",module.jit_bounds.get()!=nullptr);
  if(module.jit_bounds){
    // Pointed-to values are logical guest bounds, never pointer identity/refcount.
    detail::word(out,"jit_bounds.start",module.jit_bounds->first);detail::word(out,"jit_bounds.end",module.jit_bounds->second);
  }
  detail::word(out,"allocation.count",module.allocations.size());
  index=0;
  for(const auto& allocation:module.allocations){
    const auto key="allocation."+std::to_string(index++);const auto* pointer=allocation.get();
    detail::word(out,key+".present",pointer!=nullptr);
    if(pointer){
      std::uint32_t guest=0;std::uint64_t size=0;
      if(!refs.memory(pointer,guest,size))return detail::fail(error,"unknown PRX allocation backing");
      detail::word(out,key+".guest",guest);detail::word(out,key+".size",size);
    }
  }
  std::vector<std::pair<std::uint32_t,const ImportIdentity*>> imports;
  for(const auto& item:module.imports){
    const auto* identity=refs.import(item.second);
    if(!identity)return detail::fail(error,"unknown PRX import linkage reference");
    imports.emplace_back(item.first,identity);
  }
  std::sort(imports.begin(),imports.end(),[](const auto& a,const auto& b){return a.first<b.first;});
  detail::word(out,"import.count",imports.size());
  for(std::size_t i=0;i<imports.size();++i){
    const auto key="import."+std::to_string(i);const auto& identity=*imports[i].second;
    detail::word(out,key+".stub",imports[i].first);detail::bytes(out,key+".library",identity.library);
    detail::word(out,key+".nid",identity.nid);detail::word(out,key+".kind",static_cast<std::uint32_t>(identity.kind));
  }
  detail::word(out,"is_relocatable",module.is_relocatable);
  detail::word(out,"stub_state.count",module.stub_addr_to_constant_state_of_registers.size());
  index=0;
  for(const auto& item:module.stub_addr_to_constant_state_of_registers){
    const auto key="stub_state."+std::to_string(index++);
    detail::word(out,key+".addr",item.first);detail::word(out,key+".count",item.second.size());
    for(std::size_t i=0;i<item.second.size();++i){
      const auto pair=key+"."+std::to_string(i);
      detail::word(out,pair+".mask",item.second[i].first.mask);
      detail::word(out,pair+".value",item.second[i].second);
    }
  }
  output=std::move(out);error.clear();return true;
}
inline bool canonicalize(std::vector<State>& states,std::string& error){
  auto sorted=states;
  for(const auto& state:sorted)if(!state.guest_id)return detail::fail(error,"PRX has no guest ID");
  std::sort(sorted.begin(),sorted.end(),[](const State& a,const State& b){return a.guest_id<b.guest_id;});
  for(std::size_t i=1;i<sorted.size();++i)if(sorted[i-1].guest_id==sorted[i].guest_id)
    return detail::fail(error,"duplicate PRX guest module ID");
  states=std::move(sorted);error.clear();return true;
}
} // namespace emucap_rpcs3::prx

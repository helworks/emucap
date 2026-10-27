// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "emucap_rpcs3_prx.h"
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace emucap_rpcs3::linkage {
// Full logical ppu_linkage_info at 2d103407f8715a4feff64012bd2d195878965822,
// PPUModule.cpp:160. Caller must guard FXO is_init and pin this root plus the
// independent static catalog at ONE frozen boundary. Exclude linkage, lib_lock,
// loader, static descriptor and static guest-address-storage writers. An IDM
// reader lock alone does not provide these independent FXO preconditions.
//
// No FXO lookup/creation, native lock, VM/service/save/lifecycle call, initializer
// execution, host address hash/mask or pointer-label guessing occurs here.
// Pointer keys remain ephemeral lookup keys. Unknown pointers fail BEFORE access.
using Words=prx::Words;
using Identity=prx::ImportIdentity;
using Kind=prx::ImportKind;
using Initializer=void(*)();
struct State {Words words;};
namespace detail {
inline bool fail(std::string& error,const char* text){error=text;return false;}
inline bool same(const Identity& a,const Identity& b){return a.library==b.library&&a.nid==b.nid&&a.kind==b.kind;}
inline bool valid(const Identity& id,Kind kind){return !id.library.empty()&&id.kind==kind;}
inline void word(State& state,std::string name,std::uint64_t value){state.words.emplace_back(std::move(name),value);}
inline void bytes(State& state,const std::string& name,const std::string& value){
  word(state,name+".size",value.size());
  for(std::size_t i=0;i<value.size();++i)word(state,name+"."+std::to_string(i),static_cast<unsigned char>(value[i]));
}
inline void identity(State& state,const std::string& name,const Identity& id){
  bytes(state,name+".library",id.library);word(state,name+".nid",id.nid);word(state,name+".kind",static_cast<std::uint32_t>(id.kind));
}
template<typename Set>
void addresses(State& state,const std::string& name,const Set& set){
  word(state,name+".count",set.size());std::size_t i=0;
  for(auto guest:set)word(state,name+"."+std::to_string(i++),guest);
}
} // namespace detail

class References {
  struct Symbol {const void* address;Identity identity;};
  struct Storage {const std::uint32_t* address;Identity identity;};
  struct Init {Initializer address;Identity identity;};
  std::vector<Symbol> functions_,variables_;
  std::vector<Storage> storage_;
  std::vector<Init> initializers_;
  static bool add(std::vector<Symbol>& records,const void* address,Identity id,Kind kind,std::string& error){
    if(!detail::valid(id,kind))return detail::fail(error,"invalid typed static linkage identity");
    for(const auto& record:records){
      if(record.address==address){
        if(!detail::same(record.identity,id))return detail::fail(error,"ambiguous static linkage pointer");
        error.clear();return true;
      }
      if(detail::same(record.identity,id))return detail::fail(error,"duplicate static linkage logical identity");
    }
    records.push_back({address,std::move(id)});error.clear();return true;
  }
  static const Identity* find(const std::vector<Symbol>& records,const void* address){
    for(const auto& record:records)if(record.address==address)return &record.identity;return nullptr;
  }
public:
  // Register ONLY independently known descriptors from the native static module
  // registry, by its actual library/NID/kind keys, never by diagnostic .name.
  template<typename NativeFunction>
  bool add_function(Identity id,const NativeFunction& function,std::string& error){
    return add(functions_,&function,std::move(id),Kind::function,error);
  }
  template<typename NativeVariable>
  bool add_variable(Identity id,const NativeVariable& variable,std::string& error){
    return add(variables_,&variable,std::move(id),Kind::variable,error);
  }
  // These are separate typed assertions: registering a variable descriptor does
  // not automatically make its pointer members known. The caller verifies the
  // compiled catalog's address-storage object and initializer association.
  bool add_storage(Identity id,const std::uint32_t& storage,std::string& error){
    if(!detail::valid(id,Kind::variable))return detail::fail(error,"invalid variable storage identity");
    for(const auto& record:storage_)if(detail::same(record.identity,id)){
      if(record.address!=&storage)return detail::fail(error,"ambiguous variable storage association");
      error.clear();return true;
    }
    storage_.push_back({&storage,std::move(id)});error.clear();return true;
  }
  bool add_initializer(Identity id,Initializer initializer,std::string& error){
    if(!initializer || !detail::valid(id,Kind::variable))return detail::fail(error,"invalid variable initializer identity");
    for(const auto& record:initializers_)if(detail::same(record.identity,id)){
      if(record.address!=initializer)return detail::fail(error,"ambiguous variable initializer association");
      error.clear();return true;
    }
    initializers_.push_back({initializer,std::move(id)});error.clear();return true;
  }
  const Identity* function(const void* pointer)const{return find(functions_,pointer);}
  const Identity* variable(const void* pointer)const{return find(variables_,pointer);}
  const std::uint32_t* storage(const void* pointer,const Identity& owner)const{
    for(const auto& record:storage_)if(record.address==pointer&&detail::same(record.identity,owner))return record.address;
    return nullptr;
  }
  bool initializer(Initializer pointer,const Identity& owner)const{
    for(const auto& record:initializers_)if(record.address==pointer&&detail::same(record.identity,owner))return true;
    return false;
  }
};
namespace detail {
struct Export {const void* address;Identity identity;std::uint32_t value;};
template<typename NativeLinkage>
bool exports(const NativeLinkage& linkage,std::vector<Export>& output,std::string& error){
  for(const auto& module:linkage.modules){
    if(module.first.empty()&&(!module.second.functions.empty()||!module.second.variables.empty()))
      return fail(error,"linkage nodes have unrepresentable empty library identity");
    for(auto kind:{Kind::function,Kind::variable}){
      const auto& nodes=kind==Kind::function?module.second.functions:module.second.variables;
      for(const auto& node:nodes)output.push_back({&node.second.export_addr,{module.first,node.first,kind},node.second.export_addr});
    }
  }
  return true;
}
inline bool export_reference(State& state,const std::string& name,const void* pointer,
                             const std::vector<Export>& exports,std::string& error){
  word(state,name+".present",pointer!=nullptr);
  if(!pointer)return true;
  for(const auto& known:exports)if(known.address==pointer){
    identity(state,name+".identity",known.identity);word(state,name+".value",known.value);return true;
  }
  return fail(error,"unknown linkage export backreference");
}
template<typename NativeNode>
bool node(State& state,const std::string& name,const NativeNode& node,
          const References& refs,const std::vector<Export>& exports,std::string& error){
  word(state,name+".export",node.export_addr);
  addresses(state,name+".import",node.imports);addresses(state,name+".frefs",node.frefss);
  word(state,name+".static_function.present",node.static_func!=nullptr);
  if(node.static_func){
    const auto* id=refs.function(node.static_func);
    if(!id)return fail(error,"unknown static function linkage reference");
    const auto& function=*node.static_func; // Only after independent typed lookup.
    const auto prefix=name+".static_function";
    identity(state,prefix+".identity",*id);
    word(state,prefix+".index",function.index);word(state,prefix+".flags",function.flags);
    if(!export_reference(state,prefix+".export_ref",function.export_addr,exports,error))return false;
    // function.name/args are diagnostic display labels; neither resolves identity.
  }
  word(state,name+".static_variable.present",node.static_var!=nullptr);
  if(node.static_var){
    const auto* id=refs.variable(node.static_var);
    if(!id)return fail(error,"unknown static variable linkage reference");
    const auto& variable=*node.static_var;
    const auto prefix=name+".static_variable";
    identity(state,prefix+".identity",*id);
    word(state,prefix+".addr",variable.addr);word(state,prefix+".size",variable.size);
    word(state,prefix+".align",variable.align);word(state,prefix+".flags",variable.flags);
    word(state,prefix+".storage.present",variable.var!=nullptr);
    if(variable.var){
      const auto* storage=refs.storage(variable.var,*id);
      if(!storage)return fail(error,"unknown static variable guest-address storage");
      identity(state,prefix+".storage.identity",*id);word(state,prefix+".storage.value",*storage);
    }
    word(state,prefix+".initializer.present",variable.init!=nullptr);
    if(variable.init){
      if(!refs.initializer(variable.init,*id))return fail(error,"unknown static variable initializer association");
      // A compiled-catalog association (initializer OF this logical variable),
      // not a numeric function address or guessed function label. Never call it.
      identity(state,prefix+".initializer.owner",*id);
    }
    if(!export_reference(state,prefix+".export_ref",variable.export_addr,exports,error))return false;
    // variable.name is diagnostic, not a guest symbol name source.
  }
  return true;
}
} // namespace detail

template<typename NativeLinkage>
bool register_nodes(const NativeLinkage& linkage,prx::References& output,std::string& error){
  auto pending=output;
  for(const auto& module:linkage.modules){
    for(auto kind:{Kind::function,Kind::variable}){
      const auto& nodes=kind==Kind::function?module.second.functions:module.second.variables;
      for(const auto& node:nodes)
        if(!pending.add_import(&node.second,{module.first,node.first,kind},error))return false;
    }
  }
  output=std::move(pending);error.clear();return true;
}
template<typename NativeLinkage>
bool capture(const NativeLinkage& linkage,const References& refs,State& output,std::string& error){
  std::vector<detail::Export> exports;
  if(!detail::exports(linkage,exports,error))return false;
  State pending;
  detail::word(pending,"schema",0x5250434c4e4b0001ull);detail::word(pending,"present",1);
  detail::word(pending,"module.count",linkage.modules.size());std::size_t index=0;
  for(const auto& module:linkage.modules){
    const auto prefix="module."+std::to_string(index++);detail::bytes(pending,prefix+".name",module.first);
    for(auto kind:{Kind::function,Kind::variable}){
      const auto& nodes=kind==Kind::function?module.second.functions:module.second.variables;
      const auto name=prefix+(kind==Kind::function?".function":".variable");
      detail::word(pending,name+".count",nodes.size());std::size_t n=0;
      for(const auto& item:nodes){
        const auto key=name+"."+std::to_string(n++);detail::word(pending,key+".nid",item.first);
        if(!detail::node(pending,key,item.second,refs,exports,error))return false;
      }
    }
  }
  detail::word(pending,"lock.count",linkage.lib_lock.size());index=0;
  for(const auto& lock:linkage.lib_lock){
    const auto prefix="lock."+std::to_string(index++);detail::bytes(pending,prefix+".library",lock.first);
    detail::word(pending,prefix+".locked",lock.second.load()); // NEVER test_and_set/reset.
  }
  output=std::move(pending);error.clear();return true;
}
template<typename NativeLinkage>
bool capture(const NativeLinkage& linkage,const References& refs,State& output,
             prx::References& node_refs,std::string& error){
  State pending;
  if(!capture(linkage,refs,pending,error))return false;
  auto pending_refs=node_refs;
  if(!register_nodes(linkage,pending_refs,error))return false;
  output=std::move(pending);node_refs=std::move(pending_refs);error.clear();return true;
}
} // namespace emucap_rpcs3::linkage

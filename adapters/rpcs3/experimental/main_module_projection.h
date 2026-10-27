// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "emucap_rpcs3_prx.h"
namespace emucap_rpcs3::main_module {
struct State {prx::Words words;};
template<class NativeMain>
bool capture(const NativeMain& module, const prx::References& refs, State& output, std::string& error) {
  std::string path;
  if (!module.path.empty() && !refs.path(module.path, path))
    return prx::detail::fail(error, "main module has unknown guest VFS path");
  uint32_t parent = 0;
  if (module.parent && !refs.module_id(module.parent, parent))
    return prx::detail::fail(error, "main module has unknown parent");
  prx::State out;
  prx::detail::word(out, "schema", 0x5250434d41494e01ull);
  prx::detail::word(out, "exists", module.exists.load());
  prx::detail::bytes(out, "sha1", module.sha1);
  prx::detail::bytes(out, "name", module.name);
  prx::detail::bytes(out, "path", path);
  prx::detail::word(out, "offset", static_cast<uint64_t>(module.offset));
  prx::detail::word(out, "elf_entry", module.elf_entry);
  prx::detail::word(out, "seg0_code_end", module.seg0_code_end);
  prx::detail::word(out, "attributes", static_cast<unsigned char>(module.attr));
  if(!prx::detail::segments(out,"segment",module.segs,true,refs,error) ||
     !prx::detail::segments(out,"section",module.secs,false,refs,error))return false;
  prx::detail::word(out,"reloc.count",module.relocs.size());
  for(std::size_t i=0;i<module.relocs.size();++i){
    const auto& reloc=module.relocs[i];const auto key="reloc."+std::to_string(i);
    prx::detail::word(out,key+".addr",reloc.addr);prx::detail::word(out,key+".type",reloc.type);prx::detail::word(out,key+".data",reloc.data);
  }
  prx::detail::word(out,"patch.count",module.applied_patches.size());
  for(std::size_t i=0;i<module.applied_patches.size();++i)
    prx::detail::word(out,"patch."+std::to_string(i),module.applied_patches[i]);
  prx::detail::word(out,"address_map.count",module.addr_to_seg_index.size());
  std::size_t index=0;
  for(const auto& item:module.addr_to_seg_index){
    if(item.second>=module.segs.size())return prx::detail::fail(error,"invalid PRX segment map index");
    const auto key="address_map."+std::to_string(index++);
    prx::detail::word(out,key+".addr",item.first);prx::detail::word(out,key+".index",item.second);
  }
  prx::detail::word(out,"parent.id",parent);
  prx::detail::word(out,"local_bounds.start",module.local_bounds.first);prx::detail::word(out,"local_bounds.end",module.local_bounds.second);
  prx::detail::word(out,"jit_bounds.present",module.jit_bounds.get()!=nullptr);
  if(module.jit_bounds){
    // Pointed-to values are logical guest bounds, never pointer identity/refcount.
    prx::detail::word(out,"jit_bounds.start",module.jit_bounds->first);prx::detail::word(out,"jit_bounds.end",module.jit_bounds->second);
  }
  prx::detail::word(out,"allocation.count",module.allocations.size());
  index=0;
  for(const auto& allocation:module.allocations){
    const auto key="allocation."+std::to_string(index++);const auto* pointer=allocation.get();
    prx::detail::word(out,key+".present",pointer!=nullptr);
    if(pointer){
      std::uint32_t guest=0;std::uint64_t size=0;
      if(!refs.memory(pointer,guest,size))return prx::detail::fail(error,"unknown PRX allocation backing");
      prx::detail::word(out,key+".guest",guest);prx::detail::word(out,key+".size",size);
    }
  }
  std::vector<std::pair<std::uint32_t,const prx::ImportIdentity*>> imports;
  for(const auto& item:module.imports){
    const auto* identity=refs.import(item.second);
    if(!identity)return prx::detail::fail(error,"unknown PRX import linkage reference");
    imports.emplace_back(item.first,identity);
  }
  std::sort(imports.begin(),imports.end(),[](const auto& a,const auto& b){return a.first<b.first;});
  prx::detail::word(out,"import.count",imports.size());
  for(std::size_t i=0;i<imports.size();++i){
    const auto key="import."+std::to_string(i);const auto& identity=*imports[i].second;
    prx::detail::word(out,key+".stub",imports[i].first);prx::detail::bytes(out,key+".library",identity.library);
    prx::detail::word(out,key+".nid",identity.nid);prx::detail::word(out,key+".kind",static_cast<std::uint32_t>(identity.kind));
  }
  prx::detail::word(out,"is_relocatable",module.is_relocatable);
  prx::detail::word(out,"stub_state.count",module.stub_addr_to_constant_state_of_registers.size());
  index=0;
  for(const auto& item:module.stub_addr_to_constant_state_of_registers){
    const auto key="stub_state."+std::to_string(index++);
    prx::detail::word(out,key+".addr",item.first);prx::detail::word(out,key+".count",item.second.size());
    for(std::size_t i=0;i<item.second.size();++i){
      const auto pair=key+"."+std::to_string(i);
      prx::detail::word(out,pair+".mask",item.second[i].first.mask);
      prx::detail::word(out,pair+".value",item.second[i].second);
    }
  }

  prx::detail::word(out, "excluded_funcs.count", module.excluded_funcs.size());
  for (size_t i = 0; i < module.excluded_funcs.size(); ++i)
    prx::detail::word(out, "excluded_funcs." + std::to_string(i), module.excluded_funcs[i]);
  prx::detail::word(out, "functions.count", module.funcs.size());
  for (size_t i = 0; i < module.funcs.size(); ++i) {
    const auto& function = module.funcs[i]; const auto key = "function." + std::to_string(i);
    prx::detail::word(out, key + ".address", function.addr);
    prx::detail::word(out, key + ".toc", function.toc);
    prx::detail::word(out, key + ".size", function.size);
    prx::detail::word(out, key + ".blocks", function.blocks.size());
    for (const auto& block : function.blocks) prx::detail::word(out, key + ".block." + std::to_string(block.first), block.second);
  }
  // module.cache is the host compiler cache path. Static interpreter dispatch
  // does not execute LLVM cache products; the native integration requires that
  // profile. No host cache path or host object address enters this projection.
  State result{std::move(out.words)};
  output = std::move(result); error.clear(); return true;
}
}

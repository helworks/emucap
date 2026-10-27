// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/IdManager.h"
#include "emucap_rpcs3_foreign_idm.h"
#include <array>
#include <map>
#include <mutex>

namespace emucap_rpcs3::foreign_idm {
namespace {
constexpr std::array<std::string_view,31> foreign={
  "id_manager::id_map<CellJpgDecSubHandle>",
  "id_manager::id_map<HeapInfo>",
  "id_manager::id_map<VpostInstance>",
  "id_manager::id_map<clan::clan_request_ctx>",
  "id_manager::id_map<commerce2_ctx>",
  "id_manager::id_map<lookup_title_ctx>",
  "id_manager::id_map<lookup_transaction_ctx>",
  "id_manager::id_map<lv2_config_handle>",
  "id_manager::id_map<lv2_config_service>",
  "id_manager::id_map<lv2_config_service_listener>",
  "id_manager::id_map<lv2_fs_object>",
  "id_manager::id_map<lv2_io_buf>",
  "id_manager::id_map<lv2_socket>",
  "id_manager::id_map<lv2_spu_group>",
  "id_manager::id_map<lv2_storage>",
  "id_manager::id_map<match2_ctx>",
  "id_manager::id_map<matching_ctx>",
  "id_manager::id_map<memory_pool_t>",
  "id_manager::id_map<memory_viewer_handle>",
  "id_manager::id_map<named_thread<dmux_pamf_spu_context>>",
  "id_manager::id_map<score_ctx>",
  "id_manager::id_map<score_transaction_ctx>",
  "id_manager::id_map<search_object_t>",
  "id_manager::id_map<signaling_ctx>",
  "id_manager::id_map<sns_fb_handle_t>",
  "id_manager::id_map<sys_vm_t>",
  "id_manager::id_map<trophy_context_t>",
  "id_manager::id_map<trophy_handle_t>",
  "id_manager::id_map<tus_ctx>",
  "id_manager::id_map<tus_transaction_ctx>",
  "id_manager::id_map<vdec_context>"
};
constexpr std::array<std::string_view,5> core={
  "id_manager::id_map<lv2_obj>",
  "id_manager::id_map<named_thread<ppu_thread>>",
  "id_manager::id_map<named_thread<spu_thread>>",
  "id_manager::id_map<lv2_memory_container>",
  "id_manager::id_map<ppu_thread>"
};
struct Identity {const void* descriptor;Destroy destroy;};
struct Registration { std::vector<Identity> identities;Projector project;bool ambiguous=false; };
using Types=std::map<std::string,Registration,std::less<>>;
struct Registry {std::mutex mutex;Types types;std::vector<Provider> providers;};
Registry& registry() { static Registry value;return value; }
bool has(auto& list,std::string_view name) {return std::find(list.begin(),list.end(),name)!=list.end();}
void merge(Types& types,std::string_view name,const void* descriptor,Destroy destroy,Projector project) {
  const auto [it,inserted]=types.try_emplace(std::string(name),Registration{{},project});
  auto& record=it->second;
  if(!descriptor||!destroy||!project||(!inserted&&record.project!=project)) record.ambiguous=true;
  for(const auto& identity:record.identities) if(identity.descriptor==descriptor) {
    if(identity.destroy!=destroy) record.ambiguous=true;
    return;
  }
  record.identities.push_back({descriptor,destroy});
}
}
std::span<const std::string_view> families() { return foreign; }
void register_provider(Provider provider) {
  if(!provider) return;
  auto& reg=registry();std::lock_guard guard(reg.mutex);
  if(std::find(reg.providers.begin(),reg.providers.end(),provider)==reg.providers.end())
    reg.providers.push_back(provider);
}
void register_projector(std::string_view name,const void* descriptor,Destroy destroy,Projector project) {
  auto& reg=registry();std::lock_guard guard(reg.mutex);
  merge(reg.types,name,descriptor,destroy,project);
}
bool capture_entries(std::span<const Entry> entries,Words& output,std::string& error) {
  std::map<std::string_view,const Entry*> present;
  for(const auto& entry:entries) {
    if(!entry.name.starts_with("id_manager::id_map<")) continue;
    if(has(core,entry.name)) continue;
    if(!has(foreign,entry.name)) {error="unknown initialized foreign IDM family: "+std::string(entry.name);return false;}
    if(!present.emplace(entry.name,&entry).second) {error="duplicate initialized foreign IDM family: "+std::string(entry.name);return false;}
  }
  Words words={{"idm.foreign.schema",1},{"idm.foreign.family_count",foreign.size()}};
  Types types;std::vector<Provider> providers;
  {
    auto& reg=registry();std::lock_guard guard(reg.mutex);
    types=reg.types;providers=reg.providers;
  }
  // Startup has completed before this observer runs. Providers return existing
  // native static descriptors only. No FXO constructor/service/save is invoked.
  for(const auto provider:providers) for(const auto& b:provider())
    merge(types,b.name,b.descriptor,b.destroy,b.project);
  for(const auto name:foreign) {
    const auto prefix="idm.foreign."+std::string(name)+".";
    const auto p=present.find(name);
    words.emplace_back(prefix+"present",p!=present.end());
    if(p==present.end()) continue;
    const auto& entry=*p->second;
    const auto r=types.find(name);
    if(r==types.end()||r->second.ambiguous||!entry.descriptor||!entry.destroy||!entry.object||
       std::none_of(r->second.identities.begin(),r->second.identities.end(),[&](const auto& id) {
         return id.descriptor==entry.descriptor&&id.destroy==entry.destroy;
       })) {
      error="missing/ambiguous/mismatched exact typed reader for "+std::string(name);return false;
    }
    Words projected;
    if(!r->second.project(entry.object,projected,error)) {error=std::string(name)+": "+error;return false;}
    for(auto& item:projected) words.emplace_back(prefix+item.first,item.second);
  }
  output=std::move(words);error.clear();return true;
}
bool capture(Words& output,std::string& error) {
  std::vector<Entry> entries;
  if(g_fxo->is_init()) {
    for(const auto& entry:*g_fxo)
      entries.push_back({entry.first.name,std::addressof(entry.first),entry.first.destroy,entry.second});
  }
  return capture_entries(entries,output,error);
}
} // namespace emucap_rpcs3::foreign_idm

// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_diagnostic_identity.h"
#include <algorithm>
#include <mutex>
namespace emucap_rpcs3::diagnostic_identity {
namespace {
constexpr std::array<std::string_view,2> families{"cellNetCtl.logged_t","nv4097.logged_t"};
struct Registry { std::mutex mutex;std::vector<Provider> providers;bool ambiguous=false; };
Registry& registry(){static Registry value;return value;}
bool fail(std::string& error,const char* why){error=why;return false;}
}
void register_provider(Provider provider) {
  auto& reg=registry();std::lock_guard guard(reg.mutex);
  if(!provider||std::find(reg.providers.begin(),reg.providers.end(),provider)!=reg.providers.end())
    reg.ambiguous=true;
  else reg.providers.push_back(provider);
}
bool identify_entries(std::span<const Entry> entries,std::span<const Binding> bindings,
    std::vector<Receipt>& output,std::string& error) {
  if(bindings.size()!=4)return fail(error,"both exact diagnostic descriptor pairs required");
  std::array<const Binding*,2> first{};std::array<unsigned,2> counts{};
  for(std::size_t i=0;i<bindings.size();++i){
    const auto& b=bindings[i];
    const auto family=std::find(families.begin(),families.end(),b.family);
    if(family==families.end()||b.native_name.empty()||!b.descriptor||!b.destroy||!b.size||
       !b.alignment||(b.alignment&(b.alignment-1))||b.size%b.alignment)
      return fail(error,"unknown or invalid diagnostic identity binding");
    for(std::size_t j=0;j<i;++j)if(bindings[j].descriptor==b.descriptor)
      return fail(error,"duplicate or cross-family diagnostic descriptor binding");
    const auto index=static_cast<std::size_t>(family-families.begin());
    if(const auto* a=first[index]){
      if(a->native_name!=b.native_name||a->destroy!=b.destroy||a->size!=b.size||a->alignment!=b.alignment)
        return fail(error,"contradictory diagnostic descriptor pair");
    }else first[index]=&b;
    ++counts[index];
  }
  if(counts[0]!=2||counts[1]!=2)return fail(error,"missing or double-bound diagnostic family");
  std::vector<Receipt> receipts;
  for(const auto* b:first)receipts.push_back({std::string(b->family),std::string(b->native_name),b->size,b->alignment,false});
  for(const auto& e:entries){
    const auto b=std::find_if(bindings.begin(),bindings.end(),[&](const Binding& b){
      return b.descriptor==e.descriptor&&b.destroy==e.destroy&&b.native_name==e.native_name;
    });
    if(b==bindings.end()||!e.object)return fail(error,"unknown or mismatched initialized diagnostic identity");
    const auto index=static_cast<std::size_t>(std::find(families.begin(),families.end(),b->family)-families.begin());
    if(receipts[index].present)return fail(error,"duplicate initialized diagnostic family");
    receipts[index].present=true;
  }
  output=std::move(receipts);error.clear();return true;
}
bool identify(std::span<const Entry> entries,std::vector<Receipt>& output,std::string& error) {
  std::vector<Provider> providers;
  {
    auto& reg=registry();std::lock_guard guard(reg.mutex);
    if(reg.ambiguous)return fail(error,"duplicate or invalid diagnostic provider registration");
    providers=reg.providers;
  }
  std::vector<Binding> bindings;
  for(const auto provider:providers){
    const auto pair=provider();bindings.insert(bindings.end(),pair.begin(),pair.end());
  }
  return identify_entries(entries,bindings,output,error);
}
}

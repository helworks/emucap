// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_boot_tags.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::boot_tags {
namespace {
bool fail(std::string& error,const char* why){error=why;return false;}
bool dependencies(const FrozenBoundary& b,const VerifyDependency& verify,std::string& error) {
  if(!verify)return fail(error,"boot tags require independent dependency verification; unknown is unsupported");
  for(const auto dependency:{Dependency::none_from_birth,Dependency::postponed_init_idle,Dependency::upstream_pause_ui_idle}) {
    std::string reason;
    if(!verify(dependency,b.generation,reason)) {
      error=reason.empty()?"boot tag provenance/postponed-init/pause-UI dependency is unknown or unsupported":std::move(reason);
      return false;
    }
    if(!valid_boundary(b,error))return false;
  }
  return true;
}
}
bool valid_boundary(const FrozenBoundary& b,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.fxo_cpu_loader_ui_lifetimes_pinned||
      !pause||!pause->is_quiescent(b.generation))
    return fail(error,"boot tags require actual same-generation quiescence and full pinned FXO/CPU/loader/UI/teardown writer exclusion");
  return true;
}
bool project(const View& view,const FrozenBoundary& b,const VerifyDependency& verify,State& output,std::string& error) {
  if(!valid_boundary(b,error)||!dependencies(b,verify,error))return false;
  if(view.native_load!=NativeLoad::no_deserializer)
    return fail(error,"boot tags require current actual native DeserialManager null and verified no-restore-from-birth profile");
  if((!view.init_present&&(view.init_pushed||view.init_inited))||
      (!view.awake_present&&(view.awake_pushed||view.awake_count))||
      (!view.pause_present&&view.pause_thread_nonnull))
    return fail(error,"absent boot tag cannot retain native fields");
  if(view.init_pushed||view.init_inited)
    return fail(error,"NativeBootContinuation: nonpristine init_pushed is unsupported");
  if(view.awake_pushed||view.awake_count)
    return fail(error,"NativePostponedInit: nonpristine awake tag or retained PPU map is unsupported");
  if(view.pause_thread_nonnull)
    return fail(error,"NativePauseMessage: any nonnull native pause worker is unsupported");
  State state;
  auto word=[&](std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);};
  word("schema",0x424f4f5454414701ull);word("native_from_save",0);
  word("init_pushed.present",view.init_present);
  if(view.init_present){word("init_pushed.pushed",view.init_pushed);word("init_pushed.inited",view.init_inited);}
  word("awake_pushed.present",view.awake_present);
  if(view.awake_present){word("awake_pushed.pushed",view.awake_pushed);word("awake_pushed.count",view.awake_count);}
  word("thread_t.present",view.pause_present);
  if(view.pause_present)word("thread_t.nonnull",view.pause_thread_nonnull);
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
bool capture(const FrozenBoundary& b,const VerifyDependency& verify,State& output,std::string& error) {
  if(!valid_boundary(b,error)||!dependencies(b,verify,error))return false;
  View view;
  if(!observe_ppu(b,view,error)||!observe_system(b,view,error))return false;
  return project(view,b,verify,output,error);
}
}

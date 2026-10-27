// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_hle_boot_state.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::hle_boot_state {
namespace {
bool fail(std::string& error,const char* reason){error=reason;return false;}
bool dependencies(const FrozenBoundary& b,const VerifyDependencies& verify,std::string& error) {
  if(!verify)return fail(error,"actual complete HLE bindings and fresh-boot producer dependencies are unknown");
  if(!verify(b.generation,error)) {
    if(error.empty())error="actual HLE bindings, native restore/finalization or loader work is unsupported";
    return false;
  }
  return valid_boundary(b,error);
}
}
bool valid_boundary(const FrozenBoundary& b,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.fxo_hle_loader_lifetimes_pinned||
      !pause||!pause->is_quiescent(b.generation))
    return fail(error,"HLE boot state requires actual same-generation quiescence and pinned FXO/HLE/loader lifetimes with every writer excluded");
  return true;
}
bool project(const View& view,const FrozenBoundary& b,const VerifyDependencies& verify,State& output,std::string& error) {
  if(!valid_boundary(b,error)||!dependencies(b,verify,error))return false;
  // Positive counts are live Native HLE scopes; -1/-2 belong to upstream
  // savestate evaluation/finalization. Neither can be replaced by a pause ACK.
  if(view.lock_value)return fail(error,"NativeHLEContinuation: active, evaluating or finalized HLE scopes are unsupported");
  State state;state.words={{"schema",0x484c45424f4f5401ull},
    {"hle_locks_t.present",view.locks_present},{"hle_vars_save.present",view.variables_marker_present}};
  if(view.locks_present)state.words.emplace_back("hle_locks_t.lock_val",static_cast<std::uint64_t>(view.lock_value));
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
bool capture(const FrozenBoundary& b,const VerifyDependencies& verify,State& output,std::string& error) {
  if(!valid_boundary(b,error)||!dependencies(b,verify,error))return false;
  View view;if(!observe_native(b,view,error))return false;
  return project(view,b,verify,output,error);
}
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_fxo_lifetime.h"
#include "fxo_lifecycle_gate.h"
#include "native_scheduler.h"
#include "native_profile.h"
#include "Emu/IdManager.h"
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <stdexcept>
#include <utility>

namespace emucap_rpcs3::native_fxo_lifetime {
namespace {
fxo_lifecycle::Gate& gate() {
  // Hooks outlive FXO cleanup and static destruction. Never store the gate in
  // an FXO or allow static destruction to remove it before the Native map.
  static auto* value=new fxo_lifecycle::Gate;
  return *value;
}
bool bound(std::string& error) {return gate().bind(::g_fxo,error);}
[[noreturn]] void reject(const std::string& error) {
  std::fprintf(stderr,"[emucap-native-root] lifecycle operation rejected before mutation: %s\n",error.c_str());
  throw std::runtime_error("Native FXO lifecycle unsupported before mutation: "+error);
}
}
bool enabled() {
#ifdef EMUCAP_RPCS3_FXO_LIFETIME_HOOKS
  static const bool requested=[] {
    const char* text=std::getenv("EMUCAP_RPCS3_FXO_LIFETIME");
    return text&&std::strcmp(text,"development-root-v1")==0;
  }();
  return requested&&native_scheduler::enabled();
#else
  return false;
#endif
}
struct Operation::Impl {
  fxo_lifecycle::Gate::Operation token;
  explicit Impl(fxo_lifecycle::Gate::Operation&& value):token(std::move(value)){}
};
Operation::Operation(const void* actual_container) {
  if(!enabled()||actual_container!=::g_fxo)return;
  std::string error;
  if(!bound(error))reject(error);
  // Some real roots own linkage/IDM locks. Blocking here would form a cycle
  // with a snapshot reader seeking those locks. Failure permits NO mutation.
  auto token=gate().try_enter(actual_container,error);
  if(!token)reject(error);
  impl_=std::make_unique<Impl>(std::move(*token));
}
Operation::~Operation()=default;
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void outer_root_v1(const void* actual_container, const std::function<void()>& body) {
  Operation held(actual_container);
  body();
}
struct Reader::Impl {
  fxo_lifecycle::Gate::Reader token;
  bool nonempty=false;
  explicit Impl(fxo_lifecycle::Gate::Reader&& value):token(std::move(value)){}
};
Reader::Reader()=default;
Reader::~Reader()=default;
Reader::Reader(Reader&&) noexcept=default;
Reader& Reader::operator=(Reader&&) noexcept=default;
bool Reader::valid() const {return impl_&&impl_->token.valid();}
bool Reader::nonempty_verified() const {return valid()&&impl_->nonempty;}
uint64_t Reader::epoch() const {return impl_?impl_->token.epoch():0;}
bool try_read(Reader& output,std::string& error) {
  output=Reader{};
  if(!enabled()){error="Native FXO lifecycle hook chain is not enabled";return false;}
  if(!bound(error))return false;
  auto token=gate().try_read(::g_fxo,error);
  if(!token)return false;
  auto held=std::make_unique<Reader::Impl>(std::move(*token));
  native_profile::Receipt profile;
  if(!native_profile::read(profile,error))return false;
#ifdef EMUCAP_RPCS3_FXO_LIFETIME_HOOKS
  // Unlike is_init(), this rejects reset-only storage without iterating its
  // null sentinel. The physical reader is ALREADY retained before the read.
  held->nonempty=::g_fxo->emucap_created_nonempty();
#endif
  if(!held->nonempty||!held->token.valid()) {
    error="Native FXO lifecycle storage has no retained completed created entry";return false;
  }
  output.impl_=std::move(held);error.clear();return true;
}
void revoke_before_teardown() {
  if(!enabled())return;
  std::string error;
  if(!bound(error)||!gate().revoke(::g_fxo,error))reject(error);
  // A caller may already hold Native locks even at Kill's first instruction.
  // No blocking enter is used here. Contended teardown remains unsupported in
  // this initial private integration; no abort/semi-destructor may run early.
  auto drain=gate().try_enter(::g_fxo,error);
  if(!drain)reject("retained FXO snapshot must release before teardown: "+error);
  drain->reset(); // Never carry operation ownership across Native joins.
}
void reopen_for_init() {
  if(!enabled())return;
  std::string error;
  if(!bound(error)||!gate().reopen(::g_fxo,error))reject(error);
}
}

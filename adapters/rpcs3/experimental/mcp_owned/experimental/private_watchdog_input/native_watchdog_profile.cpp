// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_watchdog_profile.h"
#include "native_profile.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include "Emu/IdManager.h"
#include "Utilities/Thread.h"
#include "emucap_rpcs3_observation_guard.h"
#include "Emu/RSX/RSXThread.h"
#include <cstdio>
#include <cstdlib>
namespace emucap_rpcs3::private_watchdog {
namespace {thread_local bool constructing=false;}
namespace detail {
BirthStateV1& state_v1(){static auto* value=new BirthStateV1;return *value;}
WriterGateV1& gate_v1(){static auto* value=new WriterGateV1;return *value;}
[[noreturn]]void reject_v1(const char* why){state_v1().revoke();std::fprintf(stderr,"[private-watchdog] unsupported before effect: %s\n",why);std::abort();}
bool current_binding_v1(BindingV1& output,std::string& error) {
 PolicyV1 policy;native_profile::Resolved config;native_profile::Receipt receipt;
 if(!guest_unavailable_v1()||Emu.DeserialManager()||Emu.HasGui()||
    !current_policy_v1(policy,error)||!native_profile::read_resolved(config,receipt,error)||
    policy.id!=1||config.watchdog_policy!=policy.id||config.watchdog_bundle!=policy.bundle||
    receipt.semantic_profile_id!=semantic_id_v1) {
  if(error.empty())error="watchdog actual sealed policy/config/NoRestore missing";return false;
 }
 BindingV1 b;b.fxo=::g_fxo;b.epoch=receipt.epoch;b.generation=policy.generation;
 b.configuration=config.configuration;b.policy=policy.bundle;output=std::move(b);error.clear();return true;
}
}
void before_fxo_v1(const void* restore) {
 if(!guest_unavailable_v1())return;
 BindingV1 binding;std::string error;
 if(restore||constructing||!thread_ctrl::is_main()||+stx::g_launch_retainer||!detail::current_binding_v1(binding,error))
  detail::reject_v1(error.empty()?"watchdog birth requires exclusive main/no restore/no retainer":error.c_str());
 {auto gate=detail::gate_v1().try_hold();if(!gate.owns_lock()||!detail::state_v1().seal(binding,error))detail::reject_v1(error.c_str());}
 constructing=true;detail::construct_and_join_v1(binding);constructing=false;
}
void constructor_v1(void* object) {
 if(!guest_unavailable_v1())return;
 auto gate=detail::gate_v1().try_hold();BindingV1 b;std::string error;WordsV1 words;
 if(!gate.owns_lock()||!constructing||!thread_ctrl::is_main()||+stx::g_launch_retainer||
    !detail::current_binding_v1(b,error)||!detail::state_v1().construct(b,object,error)||
    !detail::control_pristine_v1(object,words,error))detail::reject_v1(error.empty()?"watchdog constructor gate/identity":error.c_str());
}
bool worker_v1(void* object) {
 if(!guest_unavailable_v1())return false;
 auto gate=detail::gate_v1().try_hold();std::string error;WordsV1 words;
 if(!gate.owns_lock()||!detail::state_v1().identity(object,2,error)||
    !detail::state_v1().returning(object,detail::actual_entry_v1(object),error)||
    !detail::snapshot_actual_v1(object,false,words,error))detail::reject_v1(error.empty()?"watchdog entry gate/identity":error.c_str());
 return true; // Actual named_thread finalize publishes finished AFTER this return.
}
void destructor_v1(void* object) {
 if(!guest_unavailable_v1())return;
 auto gate=detail::gate_v1().try_hold();std::string error;WordsV1 words;
 // Context dies after named_thread/thread_base destruction. Do not read those
 // dead bases here. The caller's FXO Reader excludes their earlier destruction.
 if(!gate.owns_lock()||!detail::state_v1().identity(object,4,error)||
    !detail::control_pristine_v1(object,words,error)||!detail::state_v1().retire(object,error))
  detail::reject_v1(error.empty()?"watchdog destructor gate/identity":error.c_str());
}
bool abort_v1() {
 if(!guest_unavailable_v1())return false;
 // The excluded watchdog is already joined: this is a read, not a stop/write.
 // It may share the capture gate, so watchdog Unsupported never blocks EXITGAME.
 auto gate=detail::gate_v1().try_read();BindingV1 b;std::string error;
 if(!gate.owns_lock()||!detail::current_binding_v1(b,error)||!detail::abort_actual_v1(b,error))
  detail::reject_v1(error.empty()?"watchdog abort gate/identity":error.c_str());
 return true; // Only watchdog abort becomes no-op; cellSysutil EXITGAME continues.
}
void reject_restart_post_v1() {
 if(!guest_unavailable_v1())return;
 auto gate=detail::gate_v1().try_hold();
 detail::reject_v1(gate.owns_lock()?"watchdog host expiry/restart is excluded from birth":"watchdog restart producer conflicts with retained writer lease");
}
struct ClassLeaseV1::Impl {
 const native_root::NativeIdentityCut& cut;
 const observe::IdentityOrigin origin;
 const std::function<bool()> verifier;
 const void* object;
 const BindingV1 binding;
 const private_thread_writer_fence::Registry::Token* writer_token=nullptr;
 const std::thread::id owner=std::this_thread::get_id();
 WriterGateV1::ReadHold writer;
 observation_guard::Guard<&::rsx::get_current_renderer> endpoints;
 bool revoked=false;
 Impl(const native_root::NativeIdentityCut& c,const observe::IdentityOrigin& o,
      const std::function<bool()>& v,const void* p,const BindingV1& b)
  :cut(c),origin(o),verifier(v),object(p),binding(b),writer(detail::gate_v1()),endpoints(o.generation,v){}
 ~Impl(){if(owner!=std::this_thread::get_id())std::terminate();}
 bool actual(std::string& error) {
  if(owner!=std::this_thread::get_id()){error="watchdog class lease is foreign";return false;}
  if(revoked||!writer.owns_lock()||!cut.actual(origin,error)||!endpoints.actual(error))return false;
  BindingV1 current;
  if(!detail::current_binding_v1(current,error)||current!=binding||
     !detail::current_actual_v1(object,current,error)||
     !detail::writer_binding_v1(object,binding,writer_token,false,error)) {
   revoked=true;if(error.empty())error="watchdog exact instance/config/birth changed";return false;
  }
  WordsV1 words;
  if(!detail::snapshot_actual_v1(object,true,words,error)){revoked=true;return false;}
  return cut.actual(origin,error)&&endpoints.actual(error);
 }
};
ClassLeaseV1::ClassLeaseV1()=default;
ClassLeaseV1::~ClassLeaseV1()=default;
bool ClassLeaseV1::actual_collection_v1(std::string& error) {
 if(!impl_){error="NoWD collecting class lease missing";return false;}
 return impl_->actual(error);
}
bool ClassLeaseV1::check(std::string& error) {
 if(!impl_){error="watchdog class lease missing";return false;}auto& h=*impl_;
 if(!h.actual(error))return false;
 bool ok=false;
#if defined(__cpp_exceptions)
 try {
#endif
  ok=h.endpoints.check(error);
#if defined(__cpp_exceptions)
 }catch(...){(void)h.actual(error);h.revoked=true;error="watchdog verifier threw";return false;}
#endif
 const bool actual=h.actual(error); // also after FINAL callback returning true
 if(!ok||!actual){h.revoked=true;if(error.empty())error="watchdog retained lease revoked";return false;}
 error.clear();return true;
}
bool ClassLeaseV1::snapshot(ReceiptV1& output,std::string& error) {
 if(!check(error))return false;auto& h=*impl_;ReceiptV1 result;
 if(!detail::snapshot_actual_v1(h.object,true,result.words,error)||!check(error))return false;
 result.generation=h.origin.generation;result.serial=h.origin.serial;result.birth_epoch=h.binding.epoch;
 result.words.insert(result.words.begin(),{{"schema",1},{"present",1},{"policy",1},{"birth.entry_seen",1},{"birth.joined",1}});
 output=std::move(result);error.clear();return true;
}
bool try_hold_v1(const native_root::NativeIdentityCut& cut,const observe::IdentityOrigin& origin,
 const std::function<bool()>& verifier,ClassLeaseV1& output,std::string& error) {
 if(output.impl_){error="watchdog class lease already engaged";return false;}
 if(!cut.actual(origin,error)||!guest_unavailable_v1()){if(error.empty())error="NoWatchdog policy not selected";return false;}
 BindingV1 binding;if(!detail::current_binding_v1(binding,error))return false;
 // The actual FXO Reader/IDM cut is retained BEFORE the first lookup.
 const void* object=detail::object_at_fxo_v1(error);if(!object)return false;
 ClassLeaseV1 candidate;candidate.impl_=std::make_unique<ClassLeaseV1::Impl>(cut,origin,verifier,object,binding);
 if(!detail::writer_binding_v1(object,binding,candidate.impl_->writer_token,true,error))return false;
 if(!candidate.check(error))return false;
 output.impl_=std::move(candidate.impl_);error.clear();return true;
}
}

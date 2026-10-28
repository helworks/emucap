// EMUCAP_PRIVATE_WATCHDOG:actual-native-endpoints-v1
#include "emucap_rpcs3_debug_workers_idle.h"
#include "emucap_rpcs3_spu_compiler_idle.h"
#include "emucap_rpcs3_observation_guard.h"
#include "Emu/RSX/RSXThread.h"
namespace emucap_rpcs3::private_watchdog {
struct NativeAccessV1 {
 static const named_thread<watchdog_t>& named(const void* object) {
  return *static_cast<const named_thread<watchdog_t>*>(static_cast<const watchdog_t*>(object));
 }
 static bool control(const void* object,WordsV1& output,std::string& error) {
  if(!object){error="watchdog context absent";return false;}
  const auto value=static_cast<const watchdog_t*>(object)->control.load();
  WordsV1 words{{"control.needs_restart",value.needs_restart},{"control.active",value.active},{"control.timeout",value.timeout}};
  // These are genuine values, never reset or normalized for eligibility.
  if(value.needs_restart||value.active||value.timeout){error="watchdog actual control is not pristine from birth";return false;}
  output=std::move(words);error.clear();return true;
 }
 static bool snapshot(const void* object,bool finished,WordsV1& output,std::string& error) {
  WordsV1 words;if(!control(object,words,error))return false;
  const auto native=debug_workers_idle::NativeAccess::state(named(object));
  words.emplace_back("worker.state",native.state);words.emplace_back("worker.os_born",native.os_born);
  words.emplace_back("worker.tasks_present",native.tasks);words.emplace_back("worker.control_pending",native.control_pending);
  if(native.state!=static_cast<u32>(finished?thread_state::finished:thread_state::created)||
     !native.os_born||native.tasks||native.control_pending){error="watchdog actual inherited lifecycle/tasks/control unsupported";return false;}
  output=std::move(words);error.clear();return true;
 }
};
namespace detail {
bool control_pristine_v1(const void* p,WordsV1& words,std::string& error){return NativeAccessV1::control(p,words,error);}
bool snapshot_actual_v1(const void* p,bool finished,WordsV1& words,std::string& error){return NativeAccessV1::snapshot(p,finished,words,error);}
bool actual_entry_v1(const void* object) {
 const auto& named=NativeAccessV1::named(object);
 const auto& base=spu_compiler_idle::NativeAccess::base(named);
 return thread_ctrl::get_current()==&base;
}
void construct_and_join_v1(const BindingV1& binding) {
 if(+stx::g_launch_retainer||g_fxo->is_init<named_thread<watchdog_t>>())reject_v1("watchdog already born or globally retained");
 auto* actual=g_fxo->init<named_thread<watchdog_t>>();
 if(!actual)reject_v1("watchdog FXO constructor failed");
 std::as_const(*actual)(); // Native const join; no watchdog/profile gate held.
 auto gate=gate_v1().try_hold();std::string error;BindingV1 current;WordsV1 words;
 const auto* object=static_cast<const watchdog_t*>(actual);
 if(!gate.owns_lock()||+stx::g_launch_retainer||!current_binding_v1(current,error)||current!=binding||
    !snapshot_actual_v1(object,true,words,error)||!state_v1().joined(current,object,true,error))
  reject_v1(error.empty()?"watchdog actual finish/join/current identity failed":error.c_str());
 const private_thread_writer_fence::Registry::Token* token=nullptr;
 if(!private_thread_writer_fence::actual_registry().seal(private_thread_writer_fence::Family::nowd,
      &spu_compiler_idle::NativeAccess::base(*actual),object,current.fxo,current.epoch,token,error)||
    !snapshot_actual_v1(object,true,words,error))
  reject_v1(error.empty()?"watchdog inherited writers are not excluded":error.c_str());
}
bool abort_actual_v1(const BindingV1& binding,std::string& error) {
 if(!g_fxo->is_init<named_thread<watchdog_t>>()){error="watchdog abort requires its retained FXO";return false;}
 const auto* object=static_cast<const watchdog_t*>(&g_fxo->get<named_thread<watchdog_t>>());WordsV1 words;
 return state_v1().current(binding,object,error)&&snapshot_actual_v1(object,true,words,error);
}
const void* object_at_fxo_v1(std::string& error) {
 if(!g_fxo->is_init<named_thread<watchdog_t>>()){error="watchdog FXO missing (not manufactured)";return nullptr;}
 return static_cast<const watchdog_t*>(&g_fxo->get<named_thread<watchdog_t>>());
}
bool writer_binding_v1(const void* object,const BindingV1& binding,
 const private_thread_writer_fence::Registry::Token*& token,bool bind,std::string& error){
 const auto* base=&spu_compiler_idle::NativeAccess::base(NativeAccessV1::named(object));
 auto& registry=private_thread_writer_fence::actual_registry();
 return bind?registry.find(private_thread_writer_fence::Family::nowd,base,object,binding.fxo,binding.epoch,token,error):
   registry.bound(token,private_thread_writer_fence::Family::nowd,base,object,binding.fxo,binding.epoch,error);
}
bool current_actual_v1(const void* object,const BindingV1& binding,std::string& error) {
 const void* actual=object_at_fxo_v1(error);
 if(!actual||actual!=object){error="watchdog actual FXO instance changed";return false;}
 return state_v1().current(binding,object,error);
}

}
}

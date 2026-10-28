// External cold Ready controller. No producer callback or bool is accepted as
// runtime authority by the consumer API.
#pragma once
#include "native_fxo_lifetime.h"
#include "native_scheduler.h"
#include <functional>
#include <memory>
#include <string>
namespace utils {struct serial;}
namespace rsx {class thread;}
class thread_base;
namespace emucap_rpcs3::cold_controller {
bool enabled();
class ColdCreatorFrame {
public:struct Impl;
private:std::unique_ptr<Impl> impl_;
public:
  explicit ColdCreatorFrame(utils::serial*);
  ~ColdCreatorFrame();
  ColdCreatorFrame(const ColdCreatorFrame&)=delete;
  void first_drain();void second_drain();void complete();
};
namespace detail {
void before_renderer_create(utils::serial*);
void renderer_created(void* actual_object,::rsx::thread&,thread_base* actual_handle);
}
// This is instantiated in the REAL renderer creator TU. The Native init call
// is preserved; its exact returned As object supplies both base and host frame.
template<class Init>auto create_renderer(Init&& init,utils::serial* ar){
  if(!enabled())return init();
  detail::before_renderer_create(ar);
  auto* actual=init();
  if(actual)detail::renderer_created(actual,static_cast<::rsx::thread&>(*actual),actual->emucap_cold_native_handle_v1());
  return actual;
}
// Actual rsx::thread::cpu_task entry BEFORE WaitReady/on_task; no Reader until
// the creator completed its second drain and an actual request needs a pin.
bool owner_wait_ready(::rsx::thread&);
bool admission_blocked();
class ColdPauseTicket {
  struct Impl;std::shared_ptr<Impl> impl_;
  friend class ColdControllerLease;
  friend bool try_join_cold_pause(const ColdPauseTicket&,const native_fxo_lifetime::Reader&,class ColdControllerLease&,std::string&);
public:ColdPauseTicket()=default;
};
class ColdControllerLease {
  struct Impl;std::unique_ptr<Impl> impl_;
  friend bool try_prepare_cold_pause(const native_fxo_lifetime::Reader&,uint64_t,native_scheduler::Checkpoint,ColdControllerLease&,std::string&);
  friend bool try_join_cold_pause(const ColdPauseTicket&,const native_fxo_lifetime::Reader&,ColdControllerLease&,std::string&);
public:
  ColdControllerLease();~ColdControllerLease();
  ColdControllerLease(ColdControllerLease&&)noexcept;ColdControllerLease& operator=(ColdControllerLease&&)noexcept;
  ColdControllerLease(const ColdControllerLease&)=delete;ColdControllerLease& operator=(const ColdControllerLease&)=delete;
  bool take_renderer_hold(std::string&);bool await_ack(std::string&);bool check(std::string&);
  bool ticket(ColdPauseTicket&,std::string&);bool unpause(std::string&);bool release(std::string&);
};
bool try_prepare_cold_pause(const native_fxo_lifetime::Reader&,uint64_t,native_scheduler::Checkpoint,ColdControllerLease&,std::string&);
bool try_join_cold_pause(const ColdPauseTicket&,const native_fxo_lifetime::Reader&,ColdControllerLease&,std::string&);
void cancel(); // revocation/wakeup only; never releases another thread's pin.
}

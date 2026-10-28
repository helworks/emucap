#pragma once
#include <thread>
namespace emucap_rpcs3::cold_controller::detail {
// Invoked only inside the concrete owner's retained Gate::OwnerEntry. This
// entire pre-on_task route uses constructor-initialized atomics and a trusted
// pure abort peek; no wait_pause, DMA/backend, task drain, FXO access or clock.
template<class Renderer,class PureAbort>void pure_ack(Renderer& owner,PureAbort aborting){
  owner.external_interrupt_ack.store(true);
  while(owner.external_interrupt_lock.load()&&!owner.is_stopped()&&!aborting())std::this_thread::yield();
  owner.external_interrupt_ack.store(false);
}
}

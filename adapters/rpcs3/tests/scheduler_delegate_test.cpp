// SPDX-License-Identifier: GPL-2.0-or-later
#include "scheduler.h"
#include <future>
#include <iostream>
#include <stdexcept>
using emucap_rpcs3::DeterministicScheduler;
int main() {
  unsigned checks=0;
  auto check=[&](bool ok){if(!ok)throw std::runtime_error("delegate check "+std::to_string(checks));++checks;};
  DeterministicScheduler core;
  check(core.reserve(1)&&core.start()&&core.enter(1));
  check(core.set_device_event(1,{2,1,1}));
  check(core.charge(1)==DeterministicScheduler::Tick::running);
  std::vector<DeterministicScheduler::DeviceEvent> events;
  check(core.drain_device_events(1,events)&&events.size()==1);
  const auto event=events.front();
  check(core.delegate_device_event(1,event));
  check(!core.actual_device_delegate()); // Phase1 has no actual owner yet.
  std::promise<void> entered,release;
  auto released=release.get_future();
  auto worker=std::async(std::launch::async,[&]{
    bool ok=core.enter_device_delegate(1,event)&&core.is_owner(1);
    const auto actual=core.actual_device_delegate();
    ok=ok&&actual&&actual->source==1&&actual->event.domain==event.domain&&
       actual->event.id==event.id&&actual->event.deadline==event.deadline&&actual->tick==core.now();
    entered.set_value();released.get();
    const bool left=core.leave_device_delegate(1,event);
    return ok&&left&&!core.actual_device_delegate();
  });
  entered.get_future().get();
  check(!core.is_owner(1));
  check(!core.actual_device_delegate()); // Source cannot impersonate its worker.
  const auto words=core.semantic_words();
  auto field=[&](const char* key){for(const auto& word:words)if(word.first==key)return word.second;throw std::runtime_error(key);};
  check(field("scheduler.device_delegate.source")==1 && field("scheduler.device_delegate.domain")==2);
  check(field("scheduler.device_delegate.phase")==2 && field("scheduler.delivering_device_events.count")==1);
  release.set_value();
  check(worker.get()&&core.is_owner(1));
  check(core.complete_device_event(1,event));
  check(core.charge(1)==DeterministicScheduler::Tick::running);
  std::cout<<"native auxiliary delegation "<<checks<<" checks PASS\n";
}

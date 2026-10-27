// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/lv2/sys_mmapper.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "emucap_rpcs3_pagefault.h"
#include "emucap_rpcs3.h"
#include <map>
#include <set>
#include <shared_mutex>

namespace emucap_rpcs3::pagefault {
namespace {
bool fail(std::string& error,const char* why) { error=why;return false; }
bool valid_boundary(const FrozenBoundary& b,const PauseCoordinator* pause,std::string& error) {
  if(!b.generation||!b.all_writers_excluded||!b.idm_read_locked||!b.fxo_cpu_lifetimes_pinned||
     !pause||pause!=emucap_rpcs3_pause_coordinator()||!pause->is_quiescent(b.generation))
    return fail(error,"pagefault capture requires same-generation quiescence, full writer exclusion and pinned FXO/IDM/CPU lifetimes");
  return true;
}
void word(State& state,std::string key,std::uint64_t value) {
  state.words.emplace_back(std::move(key),value);
}
template<class Ref>
bool references(std::span<const Ref> refs,std::set<std::uint32_t>& ids,std::string& error) {
  std::set<decltype(Ref::object)> addresses;
  for(const auto& ref:refs) {
    if(!ref.object||!ref.guest_id||!addresses.insert(ref.object).second||!ids.insert(ref.guest_id).second)
      return fail(error,"null, zero, duplicate or aliased pagefault IDM reference");
  }
  return true;
}
}

bool capture(const ::page_fault_notification_entries* notifications, const ::page_fault_event_entries* events,
             std::span<const QueueRef> queues, std::span<const PortRef> ports,
             const FrozenBoundary& boundary, const ResolveCpu& resolve, State& output, std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!valid_boundary(boundary,pause,error)) return false;

  // Match the native free-address lock order. Both acquisitions are try-only;
  // never wait for a guest writer or change its scheduling/notification state.
  std::shared_lock<::shared_mutex> event_lock,notification_lock;
  if(events) {
    event_lock=std::shared_lock<::shared_mutex>(const_cast<::shared_mutex&>(events->pf_mutex),std::try_to_lock);
    if(!event_lock.owns_lock()) return fail(error,"native pagefault event mutex is busy");
  }
  if(notifications) {
    notification_lock=std::shared_lock<::shared_mutex>(const_cast<::shared_mutex&>(notifications->mutex),std::try_to_lock);
    if(!notification_lock.owns_lock()) return fail(error,"native pagefault notification mutex is busy");
  }

  std::set<std::uint32_t> queue_ids,port_ids;
  if(!references(queues,queue_ids,error)||!references(ports,port_ids,error)) return false;
  for(const auto& queue:queues)
    if(queue.object->id!=queue.guest_id) return fail(error,"pagefault queue guest ID disagrees with native IDM reference");

  State state;
  word(state,"schema",0x5041474546415501ull);word(state,"version",1);
  word(state,"notifications.present",notifications!=nullptr);
  word(state,"notifications.count",notifications?notifications->entries.size():0);
  if(notifications) {
    for(std::size_t i=0;i<notifications->entries.size();++i) {
      const auto& entry=notifications->entries[i];
      if(!queue_ids.contains(entry.event_queue_id)) return fail(error,"unknown pagefault notification event queue ID");
      if(!port_ids.contains(entry.port_id)) return fail(error,"unknown pagefault notification event port ID");
      const auto prefix="notification."+std::to_string(i)+".";
      word(state,prefix+"start_addr",entry.start_addr);
      word(state,prefix+"event_queue_id",entry.event_queue_id);
      word(state,prefix+"port_id",entry.port_id);
    }
  }
  word(state,"events.present",events!=nullptr);
  word(state,"events.count",events?events->events.size():0);
  std::map<std::uint32_t,std::uint32_t> canonical;
  if(events) {
    for(const auto& [cpu,addr]:events->events) {
      if(!cpu||!resolve) return fail(error,"null pagefault CPU or missing typed CPU resolver");
      const auto id=resolve(cpu);
      if(!id||!*id) return fail(error,"unknown pagefault CPU reference or zero guest CPU ID");
      if(!canonical.emplace(*id,addr).second) return fail(error,"duplicate or aliased pagefault guest CPU ID");
    }
  }
  std::size_t i=0;
  for(const auto& [id,addr]:canonical) {
    const auto prefix="event."+std::to_string(i++)+".";
    word(state,prefix+"cpu_id",id);word(state,prefix+"addr",addr);
  }
  if(!valid_boundary(boundary,pause,error)) return false;
  output=std::move(state);error.clear();return true;
}
} // namespace emucap_rpcs3::pagefault

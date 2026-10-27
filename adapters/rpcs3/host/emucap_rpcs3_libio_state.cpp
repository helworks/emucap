// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "emucap_rpcs3_libio_state.h"
#include "emucap_rpcs3.h"
#include <set>

namespace emucap_rpcs3::libio_state::detail {
namespace {
bool fail(std::string& error,const char* why) { error=why;return false; }
template<class Ref>
bool references(std::span<const Ref> refs,std::set<std::uint32_t>& ids,std::string& error) {
  std::set<decltype(Ref::object)> addresses;
  for(const auto& ref:refs)
    if(!ref.object||!ref.guest_id||!addresses.insert(ref.object).second||!ids.insert(ref.guest_id).second)
      return fail(error,"null, zero, duplicate or aliased libio IDM reference");
  return true;
}
}

bool valid_boundary(const FrozenBoundary& boundary,const PauseCoordinator* pause,std::string& error) {
  if(!boundary.generation||!boundary.all_writers_excluded||!boundary.idm_read_locked||
     !boundary.fxo_cpu_lifetimes_pinned||!pause||pause!=emucap_rpcs3_pause_coordinator()||
     !pause->is_quiescent(boundary.generation))
    return fail(error,"libio capture requires same-generation quiescence, full writer exclusion and pinned FXO/IDM/PPU/queue lifetimes");
  return true;
}

bool project(bool present,std::int32_t counter,std::uint32_t ppu,std::uint32_t queue,
             std::span<const PpuRef> ppus,std::span<const QueueRef> queues,const FrozenBoundary& boundary,
             const PauseCoordinator* pause,State& output,std::string& error) {
  if(!valid_boundary(boundary,pause,error)) return false;
  if(!present&&(counter||ppu||queue)) return fail(error,"absent libio FXO cannot contain native configuration");
  std::set<std::uint32_t> ppu_ids,queue_ids;
  if(!references(ppus,ppu_ids,error)||!references(queues,queue_ids,error)) return false;
  for(const auto& ref:queues)
    if(ref.object->id!=ref.guest_id) return fail(error,"libio queue guest ID disagrees with actual native reference");
  if(counter&&(!ppu||!queue)) return fail(error,"active libio configuration lacks its PPU or event queue link");
  if(ppu&&!ppu_ids.contains(ppu)) return fail(error,"unknown or retired libio PPU guest ID");
  if(queue&&!queue_ids.contains(queue)) return fail(error,"unknown or retired libio event queue guest ID");
  State state;
  state.words={{"schema",0x4c4942494f535401ull},{"version",1},{"present",present},
               {"init_ctr",static_cast<std::uint32_t>(counter)},{"ppu_id",ppu},{"queue_id",queue}};
  if(!valid_boundary(boundary,pause,error)) return false;
  output=std::move(state);error.clear();return true;
}
} // namespace emucap_rpcs3::libio_state::detail

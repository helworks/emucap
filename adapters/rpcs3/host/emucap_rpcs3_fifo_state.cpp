// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "emucap_rpcs3_fifo_state.h"
#include "Emu/RSX/RSXThread.h"
#include <cstddef>
#include <mutex>
#include <span>

namespace emucap_rpcs3::fifo_state {
namespace {
struct Registry { std::mutex mutex; ActualTurnReader reader=nullptr; bool poisoned=false; };
Registry& registry(){static Registry instance;return instance;}
bool fail(std::string& error,const char* reason){error=reason;return false;}
bool registered(ActualTurnReader reader){
  auto& r=registry();std::lock_guard lock(r.mutex);
  return reader&&r.reader==reader&&!r.poisoned;
}
}
void register_actual_turn_reader(ActualTurnReader reader){
  auto& r=registry();std::lock_guard lock(r.mutex);
  if(!reader||(r.reader&&r.reader!=reader)){r.poisoned=true;return;}
  if(!r.poisoned)r.reader=reader;
}
struct NativeAccess {
  static bool matches(const ::rsx::thread& owner,const ::rsx::FIFO::FIFO_control& source){
    return source.m_thread==&owner&&source.m_ctrl&&source.m_ctrl==owner.ctrl&&
      source.m_iotable==&owner.iomap_table;
  }
  static bool snapshot(const ::rsx::FIFO::FIFO_control& source,State& result,std::string& error){
    static_assert(std::is_same_v<decltype(source.m_args_ptr),u32>);
    static_assert(sizeof(source.m_cache)==1024);
    if(source.m_cache_size>sizeof(source.m_cache))return fail(error,"FIFO defined cache prefix exceeds native storage");
    auto word=[&](std::string key,std::uint64_t value){result.words.emplace_back(std::move(key),value);};
    word("schema",0x4649464f53540001ull);
    word("internal_get",source.m_internal_get);
    word("memwatch.addr",source.m_memwatch_addr);word("memwatch.cmp",source.m_memwatch_cmp);
    word("command.reg",source.m_command_reg);word("command.inc",source.m_command_inc);
    word("command.remaining",source.m_remaining_commands);
    word("args.guest_addr",source.m_args_ptr);word("command.raw",source.m_cmd);
    word("cache.addr",source.m_cache_addr);word("cache.size",source.m_cache_size);
    const auto prefix=std::as_bytes(std::span(source.m_cache)).first(source.m_cache_size);
    for(std::size_t i=0;i<prefix.size();i+=8){
      std::uint64_t value=0;
      for(std::size_t j=0;j<8&&i+j<prefix.size();++j)
        value|=std::uint64_t(std::to_integer<std::uint8_t>(prefix[i+j]))<<(8*j);
      word("cache.word."+std::to_string(i/8),value);
    }
    // Raw atomic loads retain PUT flags. read_put() can clear them and MUST NOT
    // be used by an observer. No control/IO-map/owner pointer is serialized.
    const auto* ctrl=source.m_ctrl;
    word("ctrl.put",ctrl->put.load());word("ctrl.get",ctrl->get.load());
    return true;
  }
};
bool capture(const ::rsx::thread& owner,const Boundary& supplied,State& output,std::string& error){
  // Pin all callback/epoch configuration before invoking any dependency code.
  const Boundary boundary=supplied;
  error.clear();
  if(!boundary.turn_epoch||!boundary.verify_owner_turn)
    return fail(error,"FIFO requires known actual Core epoch and retained producer/lifetime proof");
  ActualTurnReader reader;
  {auto& r=registry();std::lock_guard lock(r.mutex);
   if(r.poisoned||!r.reader)return fail(error,"FIFO trusted native actual-turn reader missing/ambiguous");
   reader=r.reader;}
  const auto* source=owner.fifo_ctrl.get();
  if(!source)return fail(error,"native FIFO is unallocated/unsupported");
  auto direct=[&] {
    return owner.fifo_ctrl.get()==source&&::rsx::get_current_renderer()==&owner&&
      ::get_current_cpu_thread()==static_cast<const ::cpu_thread*>(&owner);
  };
  ActualStamp baseline;
  bool anchored=false;
  auto actual=[&] {
    if(!direct()||!registered(reader))return fail(error,"FIFO actual native owner/binding is unavailable/revoked");
    ActualStamp stamp;std::string why;
    // This root of trust is a PURE native read, not a dependency callback. It
    // queries real Core state independently; never recursively self-certifies.
    const bool ok=reader(owner,*source,stamp,why);
    if(!direct()||!registered(reader))return fail(error,"FIFO actual native owner/binding changed during trusted query");
    if(!ok){error=why.empty()?"FIFO actual Core turn is unknown":std::move(why);return false;}
    if(stamp.epoch!=boundary.turn_epoch||!stamp.active_delegate||!stamp.packet_boundary)
      return fail(error,"FIFO actual Core turn/packet boundary is not eligible");
    if(!NativeAccess::matches(owner,*source))return fail(error,"FIFO thread/control/IO-table reference does not match actual owner");
    if(anchored&&stamp!=baseline)return fail(error,"FIFO actual Core stamp changed during capture");
    if(!anchored){baseline=stamp;anchored=true;}
    return true;
  };
  auto verify=[&] {
    if(!actual())return false;
    std::string why;bool ok=false;
#if defined(__cpp_exceptions)
    try {ok=boundary.verify_owner_turn(owner,*source,boundary.turn_epoch,why);}
    catch(...){why="FIFO producer/lifetime verifier threw";}
#else
    ok=boundary.verify_owner_turn(owner,*source,boundary.turn_epoch,why);
#endif
    // ALWAYS query actual Core AFTER the callback, including false/throw and
    // the FINAL true callback. Native identity alone cannot detect token loss.
    if(!actual())return false;
    if(!ok){error=why.empty()?"FIFO producer/lifetime proof rejected/unknown":std::move(why);return false;}
    return true;
  };
  if(!actual()||!verify())return false;
  State result;
  if(!NativeAccess::snapshot(*source,result,error))return false;
  if(!verify())return false;
  // Final dependency verification has its own mandatory post-query; nothing
  // can publish from a callback's self-reported true after Core was released.
  if(!verify())return false;
  output=std::move(result);error.clear();return true;
}
} // namespace emucap_rpcs3::fifo_state

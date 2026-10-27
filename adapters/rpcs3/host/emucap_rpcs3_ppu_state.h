// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace emucap_rpcs3::ppu_state {
using Words=std::vector<std::pair<std::string,std::uint64_t>>;
struct State {std::uint32_t guest_id=0;Words words;};
// Bit indices are checked against actual cpu_flag at the pinned native build.
// Physical wait/notification and controller global-pause flags are represented by
// the native core's separately required logical wait/auxiliary state witness.
// No guest suspend/return/signal/exit flag is removed. Unknown future bits fail.
constexpr std::uint32_t guest_flags = (1u<<0)|(1u<<1)|(1u<<3)|(1u<<5)|(1u<<6)|
    (1u<<7)|(1u<<8)|(1u<<9)|(1u<<10)|(1u<<11)|(1u<<13)|(1u<<14)|(1u<<15);
constexpr std::uint32_t physical_flags = (1u<<2)|(1u<<12)|(1u<<16);
// suspend_all work and debugger controls
// have no continuation projection in the managed static profile.
constexpr std::uint32_t unsupported_flags=(1u<<4)|(1u<<17)|(1u<<18);
struct Policy {
  bool logical_waits_observed=false;
  bool host_reservation_cache_disabled=false;
};
namespace detail {
inline bool fail(std::string& error,const char* text){error=text;return false;}
inline void word(State& out,std::string key,std::uint64_t value){out.words.emplace_back(std::move(key),value);}
}
// Same pinned/excluded generation as the architectural CPU/RAM/kernel witness.
// resolve_ppu(native_pointer,id,error) must resolve actual enumerated PPU nodes.
// resolve_command(kind,native_word,canonical_words,error) resolves native HLE
// indices and ptr_call callbacks to stable semantic identity, never pointer bits.
// capture does not enter the native queue, service it, pop it or allocate blocks.
template<class Ppu,class ResolvePpu,class ResolveCommand>
bool capture(const Ppu& ppu,const Policy& policy,ResolvePpu&& resolve_ppu,
             ResolveCommand&& resolve_command,State& output,std::string& error){
  if(!policy.logical_waits_observed || !policy.host_reservation_cache_disabled)
    return detail::fail(error,"PPU control requires logical waits and disabled host reservation-cache timing");
  if(!ppu.id)return detail::fail(error,"PPU control has no guest ID");
  const auto flags=static_cast<std::uint32_t>(ppu.state.load());
  if(flags & ~(guest_flags|physical_flags|unsupported_flags))return detail::fail(error,"unknown native PPU state flag");
  if(flags & unsupported_flags)return detail::fail(error,"PPU has unresolved suspend-all or debugger work");
  // The ordinary native constructor allocates a pristine writer. Merely
  // retaining that empty object is not an active native save/load operation.
  const auto* serial=ppu.optional_savestate_state.get();
  if(serial && (!serial->is_writing() || !serial->data.empty() || serial->pos ||
      serial->data_offset || serial->m_file_handler || serial->m_max_data!=~std::size_t{0}))
    return detail::fail(error,"nonpristine native PPU serialization state is outside replay profile");
  State out{ppu.id,{}};
  detail::word(out,"schema",1);detail::word(out,"flags",flags&guest_flags);
  detail::word(out,"native_serial.pristine_present",serial!=nullptr);
  const auto priority=ppu.prio.load();
  detail::word(out,"priority",static_cast<std::uint64_t>(static_cast<std::int64_t>(priority.prio)));
  detail::word(out,"priority.order",static_cast<std::uint64_t>(static_cast<std::int64_t>(priority.order)));
  detail::word(out,"joiner",static_cast<std::uint32_t>(ppu.joiner.load()));
  detail::word(out,"hw_sleep_time",ppu.hw_sleep_time);
  detail::word(out,"stack.addr",ppu.stack_addr);detail::word(out,"stack.size",ppu.stack_size);
  detail::word(out,"entry.addr",static_cast<std::uint32_t>(ppu.entry_func.addr));
  detail::word(out,"entry.rtoc",static_cast<std::uint32_t>(ppu.entry_func.rtoc));
  detail::word(out,"sleep.start",ppu.start_time);detail::word(out,"sleep.end",ppu.end_time);
  detail::word(out,"sleep.cancel",static_cast<std::uint64_t>(static_cast<std::int64_t>(ppu.cancel_sleep)));
  detail::word(out,"interrupt",ppu.is_interrupt_thread);
  detail::word(out,"interrupt.executing",ppu.interrupt_thread_executing);
  detail::word(out,"stop_protection",ppu.stop_flag_removal_protection);
  detail::word(out,"loaded",ppu.loaded_from_savestate);
  detail::word(out,"ack_suspend",ppu.ack_suspend);
  for(const auto& [name,pointer] : std::vector<std::pair<const char*,const Ppu*>>{
      {"next_cpu",ppu.next_cpu},{"next_ppu",ppu.next_ppu}}){
    std::uint32_t id=0;
    if(pointer && (!resolve_ppu(pointer,id,error)||!id))return detail::fail(error,"unknown native PPU queue reference");
    detail::word(out,name,id);
  }
  detail::word(out,"reservation.addr",ppu.raddr);detail::word(out,"reservation.time",ppu.rtime);
  detail::word(out,"reservation.full",ppu.use_full_rdata);
  for(std::size_t i=0;i<sizeof(ppu.rdata);++i)
    detail::word(out,"reservation.data."+std::to_string(i),static_cast<unsigned char>(ppu.rdata[i]));
  detail::word(out,"reservation.cached",ppu.res_cached);detail::word(out,"reservation.notify",ppu.res_notify);
  detail::word(out,"reservation.notify_time",ppu.res_notify_time);
  detail::word(out,"reservation.notify_streak",ppu.res_notify_postpone_streak);
  detail::word(out,"java_mask",ppu.jm_mask);
  for(std::size_t i=0;i<8;++i)detail::word(out,"syscall.arg."+std::to_string(i),ppu.syscall_args[i]);
  detail::word(out,"hle.count",ppu.hle_func_calls_with_toc_info.size());
  for(std::size_t i=0;i<ppu.hle_func_calls_with_toc_info.size();++i){
    const auto& call=ppu.hle_func_calls_with_toc_info[i];const auto key="hle."+std::to_string(i);
    detail::word(out,key+".cia",call.cia);detail::word(out,key+".lr",call.saved_lr);detail::word(out,key+".r2",call.saved_r2);
  }
  const auto* name=ppu.ppu_tname.observe();
  detail::word(out,"name.present",name!=nullptr);
  if(name){detail::word(out,"name.size",name->size());for(std::size_t i=0;i<name->size();++i)
    detail::word(out,"name."+std::to_string(i),static_cast<unsigned char>((*name)[i]));}
  const auto count=ppu.cmd_queue.size();const auto begin=ppu.cmd_queue.peek();
  if(count>4096)return detail::fail(error,"PPU command queue exceeds bounded capture");
  detail::word(out,"command.words",count);detail::word(out,"command.notify",ppu.cmd_notify.load());
  for(std::uint32_t i=0;i<count;){
    const auto* slot=ppu.cmd_queue.emucap_peek(static_cast<std::uint32_t>(begin+i));
    if(!slot)return detail::fail(error,"PPU command queue refers to absent native block");
    const auto cmd=slot->load();const auto kind=cmd.template arg1<std::uint32_t>();
    const auto arg=cmd.template arg2<std::uint32_t>();
    if(!kind || kind>12)return detail::fail(error,"unknown or unpublished PPU command");
    const auto prefix="command."+std::to_string(i);
    detail::word(out,prefix+".kind",kind);
    std::uint32_t extra=kind==2||kind==6||kind==7?1:(kind==3?arg:0);
    if((kind==2&&arg>=32)||(kind==3&&arg>8)||extra>count-i-1)
      return detail::fail(error,"incomplete or invalid PPU command payload");
    if(kind==5){
      std::vector<std::uint64_t> logical;
      if(!resolve_command(kind,arg,logical,error)||logical.empty())return detail::fail(error,"unresolved PPU HLE command identity");
      detail::word(out,prefix+".identity.size",logical.size());
      for(std::size_t j=0;j<logical.size();++j)detail::word(out,prefix+".identity."+std::to_string(j),logical[j]);
    }else detail::word(out,prefix+".arg",arg);
    for(std::uint32_t j=1;j<=extra;++j){
      const auto* payload=ppu.cmd_queue.emucap_peek(static_cast<std::uint32_t>(begin+i+j));
      if(!payload)return detail::fail(error,"PPU command payload has no existing native block");
      const auto data=payload->load().m_data;
      if(kind==6){
        std::vector<std::uint64_t> logical;
        if(!resolve_command(kind,data,logical,error)||logical.empty())return detail::fail(error,"unresolved native PPU callback");
        detail::word(out,prefix+".identity.size",logical.size());
        for(std::size_t k=0;k<logical.size();++k)detail::word(out,prefix+".identity."+std::to_string(k),logical[k]);
      }else detail::word(out,prefix+".data."+std::to_string(j-1),data);
    }
    i+=extra+1;
  }
  output=std::move(out);error.clear();return true;
}
}

// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef EMUCAP_PPU_NATIVE_TEST
#include "stdafx.h"
#include "Emu/Cell/PPUThread.h"
#include "util/serialization.hpp"
#endif
#include "emucap_rpcs3_ppu_state.h"
#include <array>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <memory>
namespace p=emucap_rpcs3::ppu_state;
namespace {
unsigned checks=0;
void check(bool value,const char* text){++checks;if(!value){std::cerr<<"FAIL: "<<text<<'\n';std::exit(1);}}
template<class T>struct Atomic {T value{};T load()const{return value;}};
struct Cmd {
  std::uint64_t m_data=0;
  template<class T>T arg1()const{return static_cast<T>(std::uint32_t(m_data));}
  template<class T>T arg2()const{return static_cast<T>(std::uint32_t(m_data>>32));}
};
Cmd command(std::uint32_t kind,std::uint32_t arg=0){return{kind|(std::uint64_t(arg)<<32)};}
struct Queue {
  std::vector<Atomic<Cmd>> words;
  bool missing=false;
  std::uint32_t size()const{return words.size();}
  std::uint32_t peek()const{return 0;}
  const Atomic<Cmd>* emucap_peek(std::uint32_t i)const{return !missing&&i<words.size()?&words[i]:nullptr;}
};
struct Ppu {
  std::uint32_t id=0x01000000;
  Atomic<std::uint32_t> state{},joiner{},cmd_notify{};
  struct Priority {std::int64_t prio=8,order=9;};Atomic<Priority> prio{};
  std::uint32_t hw_sleep_time=0,stack_addr=0x100000,stack_size=0x10000;
  struct Entry {std::uint32_t addr=0x20000,rtoc=0x30000;} entry_func;
  std::uint64_t start_time=17,end_time=99,rtime=23,res_notify_time=29;
  std::int32_t cancel_sleep=-2;
  bool is_interrupt_thread=false,interrupt_thread_executing=false,stop_flag_removal_protection=false;
  bool loaded_from_savestate=false,ack_suspend=false,use_full_rdata=true;
  struct Serial {
    bool writing=true;std::vector<unsigned char> data;
    std::size_t data_offset=0,pos=0,m_max_data=~std::size_t{0};
    std::unique_ptr<int> m_file_handler;
    bool is_writing()const{return writing;}
  };
  std::shared_ptr<Serial> optional_savestate_state;
  Ppu* next_cpu=nullptr;Ppu* next_ppu=nullptr;
  std::uint32_t raddr=0x10080,res_cached=0x10080,res_notify=0x10080,res_notify_postpone_streak=3,jm_mask=0x7f800000;
  std::byte rdata[128]{};
  std::uint64_t syscall_args[8]{};
  struct Call {std::uint32_t cia;std::uint64_t saved_lr,saved_r2;};
  std::vector<Call> hle_func_calls_with_toc_info{{0x1234,0x5678,0x9abc}};
  struct Name {std::string name="guest";const std::string* observe()const{return &name;}} ppu_tname;
  Queue cmd_queue;
};
bool equal(const p::State&a,const p::State&b){return a.guest_id==b.guest_id&&a.words==b.words;}
void run(){
  Ppu source,target;target.id++;
  source.next_cpu=&target;source.rdata[127]=std::byte{0xa5};source.syscall_args[7]=0x8000000000000001ull;
  source.cmd_queue.words={{{command(2,7)}},{{Cmd{0x123456789abcdef0ull}}}};
  auto refs=[&](const Ppu* native,std::uint32_t& id,std::string&){if(native!=&target)return false;id=target.id;return true;};
  auto unresolved=[](auto,auto,auto&,auto&){return false;};
  auto resolve=[](std::uint32_t kind,std::uint64_t native,std::vector<std::uint64_t>& words,std::string&){
    if((kind==5&&native==7)||(kind==6&&(native==0x11111111||native==0x22222222))){words={0x6c6962,0x12345678};return true;}return false;
  };
  const p::Policy policy{true,true};p::State first,repeat;std::string error;
  check(p::capture(source,policy,refs,unresolved,first,error)&&error.empty(),"PPU control captured with guest command payload");
  check(p::capture(source,policy,refs,unresolved,repeat,error)&&equal(first,repeat),"repeat projection unchanged");
  source.rdata[127]^=std::byte{1};
  check(p::capture(source,policy,refs,unresolved,repeat,error)&&!equal(first,repeat),"last reservation byte observed");
  source.rdata[127]^=std::byte{1};source.state.value=1u<<16;
  check(p::capture(source,policy,refs,unresolved,repeat,error)&&equal(first,repeat),"controller global pause classified separately");
  source.state.value=1u<<15;
  check(p::capture(source,policy,refs,unresolved,repeat,error)&&!equal(first,repeat),"guest exit request is never removed");
  repeat=first;source.state.value=1u<<19;
  check(!p::capture(source,policy,refs,unresolved,repeat,error)&&equal(first,repeat),"unknown flags fail atomically");
  source.state.value=0;source.cmd_queue.words[1].value.m_data^=1;
  check(p::capture(source,policy,refs,unresolved,repeat,error)&&!equal(first,repeat),"full guest command data affects witness");
  source.cmd_queue.words={{command(2,7)}};repeat=first;
  check(!p::capture(source,policy,refs,unresolved,repeat,error)&&equal(first,repeat),"truncated command rejected atomically");
  source.cmd_queue.words={{command(6)},{Cmd{0x11111111}}};
  check(!p::capture(source,policy,refs,unresolved,repeat,error),"native callback cannot be hashed as pointer bits");
  check(p::capture(source,policy,refs,resolve,first,error),"native callback resolves to logical identity");
  source.cmd_queue.words[1].value.m_data=0x22222222;
  check(p::capture(source,policy,refs,resolve,repeat,error)&&equal(first,repeat),"relocated callback keeps logical identity");
  source.cmd_queue.words={{command(5,7)}};
  check(!p::capture(source,policy,refs,unresolved,repeat,error),"HLE index requires semantic resolution");
  check(p::capture(source,policy,refs,resolve,repeat,error),"known HLE identity accepted");
  source.cmd_queue.missing=true;first=repeat;
  check(!p::capture(source,policy,refs,resolve,repeat,error)&&equal(first,repeat),"no missing FIFO block is allocated");
  source.cmd_queue.missing=false;
  check(!p::capture(source,{false,true},refs,resolve,repeat,error),"physical waits cannot silently replace logical wait observation");
  check(!p::capture(source,{true,false},refs,resolve,repeat,error),"host reservation clock policy must be established");
  source.state.value=1u<<18;
  check(!p::capture(source,policy,refs,resolve,repeat,error),"debugger stepping is explicitly unsupported");
  source.state.value=1u<<9;
  check(p::capture(source,policy,refs,resolve,repeat,error),"VM passive-lock reacquire obligation is represented");
  bool memory_flag=false;
  for(const auto& [name,value]:repeat.words)if(name=="flags")memory_flag=(value&(1u<<9))!=0;
  check(memory_flag,"VM reacquire bit retained exactly");
  source.state.value=0;
  source.optional_savestate_state=std::make_shared<Ppu::Serial>();
  check(p::capture(source,policy,refs,resolve,repeat,error),"ordinary native pristine writer is permitted");
  first=repeat;
  source.optional_savestate_state->data.push_back(1);
  check(!p::capture(source,policy,refs,resolve,repeat,error)&&equal(first,repeat),"nonempty native serial state rejected atomically");
  source.optional_savestate_state->data.clear();source.optional_savestate_state->writing=false;
  check(!p::capture(source,policy,refs,resolve,repeat,error),"native deserialization mode rejected");
  source.optional_savestate_state->writing=true;source.optional_savestate_state->pos=1;
  check(!p::capture(source,policy,refs,resolve,repeat,error),"native serialized position must remain pristine");
  source.optional_savestate_state->pos=0;source.optional_savestate_state->data_offset=1;
  check(!p::capture(source,policy,refs,resolve,repeat,error),"native data offset cannot be omitted");
  source.optional_savestate_state->data_offset=0;source.optional_savestate_state->m_file_handler=std::make_unique<int>(0);
  check(!p::capture(source,policy,refs,resolve,repeat,error),"native file-backed serial state rejected");
}
#ifdef EMUCAP_PPU_NATIVE_TEST
static_assert((p::guest_flags|p::physical_flags|p::unsupported_flags)==(1u<<static_cast<unsigned>(cpu_flag::__bitset_enum_max))-1);
static_assert((p::guest_flags & (1u<<static_cast<unsigned>(cpu_flag::req_exit)))!=0);
static_assert((p::physical_flags & (1u<<static_cast<unsigned>(cpu_flag::dbg_global_pause)))!=0);
[[maybe_unused]]bool native_adapter(const ppu_thread& ppu,p::State& out,std::string& error){
  return p::capture(ppu,{true,true},[](const ppu_thread* q,std::uint32_t& id,std::string&){id=q->id;return true;},
      [](auto,auto,auto&,auto&){return false;},out,error);
}
void native_queue(){
  lf_array<atomic_t<cmd64>,2> array;
  const auto& view=array;
  const auto size=view.size();
  check(view.emucap_peek(100)==nullptr&&view.size()==size,"actual native read never allocates missing blocks");
  array[2]=cmd64{};
  array[4]=cmd64{};
  check(view.emucap_peek(4)!=nullptr&&view.emucap_peek(100)==nullptr,"actual existing FIFO block borrowed without growth");
}
#endif
}
int main(){run();
#ifdef EMUCAP_PPU_NATIVE_TEST
native_queue();
#endif
std::cout<<"rpcs3_ppu_state: "<<checks<<" checks PASS\n";}

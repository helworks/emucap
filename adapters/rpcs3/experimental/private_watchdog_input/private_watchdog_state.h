// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
namespace emucap_rpcs3::private_watchdog {
struct BindingV1 {
 const void* fxo=nullptr;std::uint64_t epoch=0;std::string generation,configuration,policy;
 bool operator==(const BindingV1&)const=default;
};
// State proof is per object and epoch. Native adapters supply exact entry and
// finished/join evidence; no mode flag establishes those transitions.
class BirthStateV1 {
 std::mutex mutex_;BindingV1 binding_;const void* object_=nullptr;
 std::thread::id creator_;unsigned stage_=0;bool revoked_=false;
 bool fail(std::string& e,const char* why){revoked_=true;e=why;return false;}
public:
 bool seal(const BindingV1& b,std::string& e){std::lock_guard l(mutex_);
  if(revoked_||stage_||!b.fxo||!b.epoch||b.generation.empty()||b.configuration.empty()||b.policy.empty())return fail(e,"watchdog seal absent/repeated");
  binding_=b;creator_=std::this_thread::get_id();stage_=1;e.clear();return true;}
 bool construct(const BindingV1& b,const void* p,std::string& e){std::lock_guard l(mutex_);
  if(revoked_||stage_!=1||b!=binding_||!p||creator_!=std::this_thread::get_id())return fail(e,"watchdog constructor foreign or unsealed");
  object_=p;stage_=2;e.clear();return true;}
 bool returning(const void* p,bool actual_entry,std::string& e){std::lock_guard l(mutex_);
  if(revoked_||stage_!=2||p!=object_||!actual_entry||creator_==std::this_thread::get_id())return fail(e,"watchdog entry foreign/duplicate/standby");
  stage_=3;e.clear();return true;}
 bool joined(const BindingV1& b,const void* p,bool actual_finished,std::string& e){std::lock_guard l(mutex_);
  if(revoked_||stage_!=3||b!=binding_||p!=object_||!actual_finished||creator_!=std::this_thread::get_id())return fail(e,"watchdog join lacks real finished entry");
  stage_=4;e.clear();return true;}
 bool current(const BindingV1& b,const void* p,std::string& e){std::lock_guard l(mutex_);
  if(revoked_||stage_!=4||b!=binding_||p!=object_)return fail(e,"watchdog current birth/config revoked");e.clear();return true;}
 bool identity(const void* p,unsigned stage,std::string& e){std::lock_guard l(mutex_);
  if(revoked_||stage_!=stage||!p||p!=object_)return fail(e,"watchdog object identity/stage mismatch");e.clear();return true;}
 bool retire(const void* p,std::string& e){std::lock_guard l(mutex_);
  if(revoked_||stage_!=4||p!=object_)return fail(e,"watchdog retirement foreign/incomplete");revoked_=true;stage_=5;e.clear();return true;}
 void revoke(){std::lock_guard l(mutex_);revoked_=true;}
};
// A real writer mutex, retained through snapshot/publication/FINAL. Writers use
// try_lock before mutation: they never wait behind a callback on the reader.
class WriterGateV1 {
 static constexpr std::uint64_t writing=std::uint64_t{1}<<63;
 std::atomic<std::uint64_t> state_{0};
public:
 class Hold {
  WriterGateV1* gate_;bool held_=false;std::thread::id owner_=std::this_thread::get_id();
 public:
  explicit Hold(WriterGateV1& gate):gate_(&gate){std::uint64_t empty=0;held_=gate.state_.compare_exchange_strong(empty,writing);}
  ~Hold(){if(owner_!=std::this_thread::get_id())std::terminate();if(held_)gate_->state_.store(0);}
  Hold(const Hold&)=delete;Hold&operator=(const Hold&)=delete;Hold(Hold&&)=delete;
  bool owns_lock()const{return owner_==std::this_thread::get_id()&&held_&&gate_->state_.load()==writing;}
 };
 class ReadHold {
  WriterGateV1* gate_;bool held_=false;std::thread::id owner_=std::this_thread::get_id();
 public:
  explicit ReadHold(WriterGateV1& gate):gate_(&gate){
   auto old=gate.state_.load();
   while(old<writing-1){if(gate.state_.compare_exchange_weak(old,old+1)){held_=true;break;}}
  }
  ~ReadHold(){if(owner_!=std::this_thread::get_id())std::terminate();if(held_)gate_->state_.fetch_sub(1);}
  ReadHold(const ReadHold&)=delete;ReadHold&operator=(const ReadHold&)=delete;ReadHold(ReadHold&&)=delete;
  bool owns_lock()const{const auto state=gate_->state_.load();return owner_==std::this_thread::get_id()&&held_&&state>0&&state<writing;}
 };
 Hold try_hold(){return Hold(*this);}
 ReadHold try_read(){return ReadHold(*this);}
};
}

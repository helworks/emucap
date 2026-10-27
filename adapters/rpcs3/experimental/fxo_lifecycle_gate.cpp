// SPDX-License-Identifier: GPL-2.0-or-later
#include "fxo_lifecycle_gate.h"
#include <limits>
#include <utility>

namespace emucap_rpcs3::fxo_lifecycle {
Gate::Reader::Reader(Reader&& other) noexcept:
  gate_(std::exchange(other.gate_,nullptr)),epoch_(other.epoch_),owner_(other.owner_){}
Gate::Reader& Gate::Reader::operator=(Reader&& other) noexcept {
  if(this!=&other){reset();gate_=std::exchange(other.gate_,nullptr);epoch_=other.epoch_;owner_=other.owner_;}
  return *this;
}
Gate::Reader::~Reader(){reset();}
bool Gate::Reader::valid() const{return gate_&&gate_->reader_valid(epoch_,owner_);}
void Gate::Reader::reset(){if(auto* gate=std::exchange(gate_,nullptr))gate->release_reader(owner_);}
Gate::Operation::Operation(Operation&& other) noexcept:gate_(std::exchange(other.gate_,nullptr)){}
Gate::Operation& Gate::Operation::operator=(Operation&& other) noexcept {
  if(this!=&other){reset();gate_=std::exchange(other.gate_,nullptr);}return *this;
}
Gate::Operation::~Operation(){reset();}
void Gate::Operation::reset(){if(auto* gate=std::exchange(gate_,nullptr))gate->release_operation();}
bool Gate::identity(const void* container,std::string& error) const {
  if(poisoned_){error="FXO lifecycle gate is poisoned";return false;}
  if(!container_||container!=container_){error="FXO lifecycle container is unbound or different";return false;}
  return true;
}
bool Gate::advance_epoch(std::string& error) {
  if(epoch_==std::numeric_limits<uint64_t>::max()){
    poisoned_=true;error="FXO lifecycle epoch overflow";return false;
  }
  ++epoch_;return true;
}
bool Gate::bind(const void* container,std::string& error) {
  std::lock_guard lock(mutex_);
  if(!container){error="FXO lifecycle requires an actual container";return false;}
  if(container_){if(!identity(container,error))return false;error.clear();return true;}
  if(poisoned_){error="FXO lifecycle gate is poisoned";return false;}
  container_=container;epoch_=1;error.clear();return true;
}
std::optional<Gate::Reader> Gate::try_read(const void* container,std::string& error) {
  std::lock_guard lock(mutex_);
  if(!identity(container,error))return {};
  if(revoked_||operations_){error="FXO lifecycle admission is revoked or mutating";return {};}
  const auto owner=std::this_thread::get_id();
  auto& count=readers_by_thread_[owner];
  if(readers_==std::numeric_limits<uint64_t>::max()||count==std::numeric_limits<uint64_t>::max()){
    poisoned_=true;error="FXO lifecycle reader count overflow";return {};
  }
  ++readers_;++count;error.clear();return Reader(this,epoch_,owner);
}
std::optional<Gate::Operation> Gate::enter(const void* container,std::string& error) {
  std::unique_lock lock(mutex_);
  if(!identity(container,error))return {};
  const auto own=readers_by_thread_.find(std::this_thread::get_id());
  if(own!=readers_by_thread_.end()&&own->second){
    error="FXO lifecycle mutation attempted inside a retained reader";return {};
  }
  if(operations_==std::numeric_limits<uint64_t>::max()){
    poisoned_=true;error="FXO lifecycle operation count overflow";return {};
  }
  if(!operations_&&!advance_epoch(error))return {};
  ++operations_;
  // Existing readers become invalid for publication, but retain the storage
  // physically until their actual frame unwinds and releases its own token.
  changed_.notify_all();
  changed_.wait(lock,[&]{return readers_==0;});
  error.clear();return Operation(this);
}
std::optional<Gate::Operation> Gate::try_enter(const void* container,std::string& error) {
  std::lock_guard lock(mutex_);
  if(!identity(container,error))return {};
  if(readers_){error="FXO lifecycle readers are still retained";return {};}
  if(operations_==std::numeric_limits<uint64_t>::max()){
    poisoned_=true;error="FXO lifecycle operation count overflow";return {};
  }
  if(!operations_&&!advance_epoch(error))return {};
  ++operations_;error.clear();return Operation(this);
}
bool Gate::revoke(const void* container,std::string& error) {
  std::lock_guard lock(mutex_);
  if(!identity(container,error))return false;
  if(!revoked_&&!advance_epoch(error))return false;
  revoked_=true;changed_.notify_all();error.clear();return true;
}
bool Gate::reopen(const void* container,std::string& error) {
  std::lock_guard lock(mutex_);
  if(!identity(container,error))return false;
  if(readers_||operations_){error="FXO lifecycle cannot reopen with retained work";return false;}
  if(revoked_&&!advance_epoch(error))return false;
  revoked_=false;error.clear();return true;
}
bool Gate::reader_valid(uint64_t epoch,std::thread::id owner) const {
  if(owner!=std::this_thread::get_id())return false;
  std::lock_guard lock(mutex_);
  const auto entry=readers_by_thread_.find(owner);
  return container_&&!poisoned_&&!revoked_&&!operations_&&epoch==epoch_&&
    entry!=readers_by_thread_.end()&&entry->second;
}
void Gate::release_reader(std::thread::id owner) {
  std::lock_guard lock(mutex_);
  const auto entry=readers_by_thread_.find(owner);
  if(!readers_||entry==readers_by_thread_.end()||!entry->second){poisoned_=true;return;}
  --readers_;if(!--entry->second)readers_by_thread_.erase(entry);
  changed_.notify_all();
}
void Gate::release_operation() {
  std::lock_guard lock(mutex_);
  if(!operations_){poisoned_=true;return;}
  --operations_;changed_.notify_all();
}
Gate::State Gate::state() const {
  std::lock_guard lock(mutex_);
  return {epoch_,readers_,operations_,container_!=nullptr,revoked_,poisoned_};
}
}

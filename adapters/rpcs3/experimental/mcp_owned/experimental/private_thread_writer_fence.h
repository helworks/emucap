// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

namespace emucap_rpcs3::private_thread_writer_fence {
enum class Family : unsigned {nousb=0,nowd=1};
// This registry excludes inherited writers only. A token grants no FXO lifetime,
// class capture, canonical eligibility or Root admission.
class Registry {
public:
  class Token {
    friend class Registry;
    const Family family_;
    const void *const base_,*const object_,*const fxo_;
    const std::uint64_t epoch_;
    std::atomic<bool> active_{true};
    Token(Family f,const void* base,const void* object,const void* fxo,std::uint64_t epoch)
      :family_(f),base_(base),object_(object),fxo_(fxo),epoch_(epoch){}
  };
  class WriteGuard {
    friend class Registry;
    std::shared_lock<std::shared_mutex> hold_;
    bool allowed_=false;
    WriteGuard(Registry& registry,const void* base):hold_(registry.mutex_) {
      allowed_=base!=nullptr;
      for(const auto* token:registry.current_)
        if(token&&token->active_.load()&&token->base_==base)allowed_=false;
    }
  public:
    WriteGuard(const WriteGuard&)=delete;
    WriteGuard&operator=(const WriteGuard&)=delete;
    WriteGuard(WriteGuard&&)=delete;
    bool allowed()const noexcept{return allowed_;}
  };
private:
  mutable std::shared_mutex mutex_;
  std::array<Token*,2> current_{};
  // Tombstones remain alive until this registry dies: stale/ABA tokens reject
  // without dereferencing native memory or a deleted metadata record.
  std::vector<std::unique_ptr<Token>> history_;
public:
  WriteGuard writer(const void* base){return WriteGuard(*this,base);}
  bool seal(Family family,const void* base,const void* object,const void* fxo,
      std::uint64_t epoch,const Token*& output,std::string& error){
    if(static_cast<unsigned>(family)>=current_.size()||!base||!object||!fxo||!epoch){
      error="excluded worker registration lacks actual identity";return false;
    }
    std::unique_lock hold(mutex_); // drain writers which entered before seal
    const auto index=static_cast<unsigned>(family);
    if(current_[index]&&current_[index]->active_.load()){
      error="excluded worker family already has a live registration";return false;
    }
    for(const auto* token:current_)
      if(token&&token->active_.load()&&token->base_==base){
        error="excluded worker base belongs to another live family";return false;
      }
    auto token=std::unique_ptr<Token>(new Token(family,base,object,fxo,epoch));
    auto* registered=token.get();history_.push_back(std::move(token));
    current_[index]=registered;output=registered;error.clear();return true;
  }
  bool bound(const Token* token,Family family,const void* base,const void* object,
      const void* fxo,std::uint64_t epoch,std::string& error)const{
    std::shared_lock hold(mutex_);
    if(static_cast<unsigned>(family)>=current_.size()||!token||
       current_[static_cast<unsigned>(family)]!=token){
      error="excluded worker token is absent, stale or belongs to another family";return false;
    }
    if(!token->active_.load()||token->family_!=family||token->base_!=base||
       token->object_!=object||token->fxo_!=fxo||token->epoch_!=epoch){
      error="excluded worker token changed its native identity/epoch";return false;
    }
    error.clear();return true;
  }
  bool find(Family family,const void* base,const void* object,const void* fxo,
      std::uint64_t epoch,const Token*& output,std::string& error)const{
    std::shared_lock hold(mutex_);
    if(static_cast<unsigned>(family)>=current_.size()){
      error="excluded worker family is invalid";return false;
    }
    const auto* token=current_[static_cast<unsigned>(family)];
    if(!token||!token->active_.load()||token->family_!=family||token->base_!=base||
       token->object_!=object||token->fxo_!=fxo||token->epoch_!=epoch){
      error="excluded worker has no exact live writer exclusion";return false;
    }
    output=token;error.clear();return true;
  }
  void retire(const void* base){
    std::unique_lock hold(mutex_);
    for(auto* token:current_)
      if(token&&token->base_==base)token->active_=false;
  }
};
// Native bridge builds must bind one explicit registry definition across all
// linked objects. Do not instantiate a per-DSO singleton in this header.
Registry& actual_registry();
}

// Actual lease engine, real FXO Gate, and real mutex exclusion. No emulator claim.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "raw_spu_lease.h"
#include "fxo_lifecycle_gate.h"
#include <atomic>
#include <iostream>
#include <shared_mutex>
#include <thread>
#include <stdexcept>
#include <cstdlib>
using namespace emucap_rpcs3;
namespace r=raw_spu_lease;
static unsigned checks;
static void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"check "<<checks<<": "<<why<<'\n';std::abort();}}
#ifdef EMUCAP_RAW_NATIVE_MUTEX
using LimitsMutex=shared_mutex;
#else
using LimitsMutex=std::shared_mutex;
#endif
struct Fixture {
  int container=0,idm_identity=0;
  fxo_lifecycle::Gate gate;
  std::optional<fxo_lifecycle::Gate::Reader> reader;
  LimitsMutex limits;
  r::Origin origin{7,11,nullptr,&idm_identity};
  bool restore=false,actors=false;
  unsigned reads=0,verifications=0,mutate_at=0,unsafe_callbacks=0;
  r::Snapshot source;
  std::string error;
  Fixture(){check(gate.bind(&container,error),"bind actual Gate");reader=gate.try_read(&container,error);check(bool(reader),"retain actual Reader");origin.reader=&*reader;}
  r::detail::Access access(){
    return {
      [this](const r::Origin& requested,std::string& why){
        if(requested!=origin||!reader->valid()){why="stale or foreign cut";return false;}return true;},
      [this](std::string& why){if(!reader->valid())++unsafe_callbacks;if(restore){why="restore active";return false;}return true;},
      [this](std::string& why){return r::detail::try_mutex(limits,why);},
      [this](std::string& why){if(actors){why="raw/isolated actor present or unknown";return false;}return true;},
      [this](r::Snapshot& result,std::string&){++reads;result=source;return true;}
    };
  }
  r::VerifyCut verify(){return [this](const r::Origin&,std::string&){
    if(++verifications==mutate_at)(void)gate.revoke(&container,error);
    return true;};}
  bool admit(r::RawClassLease& result){return r::detail::admit(origin,verify(),access(),result,error);}
};
int main(){
  {
    Fixture f;r::RawClassLease lease;r::Snapshot snapshot;
    check(f.admit(lease),"admit actual held mutex and retained cut");
    check(f.reads==0,"admission never reads raw globals");
    check(lease.snapshot(f.origin,snapshot,f.error)&&snapshot==f.source&&f.reads==1,"six exact typed global fields after admission");
    std::atomic<bool> attempted=false,acquired=true;
    std::thread writer([&]{const bool ok=f.limits.try_lock();acquired=ok;if(ok)f.limits.unlock();attempted=true;});
    writer.join();check(attempted&&!acquired,"writer excluded while staged observation exists");
    check(lease.check(f.origin,f.error),"FINAL publication check retains class lock");
    std::thread final_writer([&]{const bool ok=f.limits.try_lock();acquired=ok;if(ok)f.limits.unlock();});final_writer.join();
    check(!acquired,"lock still held AFTER FINAL until local lease destruction");
  }
  {
    Fixture f;{r::RawClassLease lease;check(f.admit(lease),"second admission");}
    check(f.limits.try_lock(),"lease scope releases mutex on owner thread");f.limits.unlock();
  }
  for(unsigned failure=0;failure<4;++failure){
    Fixture f;r::RawClassLease lease;
    if(failure==0)f.restore=true;
    if(failure==1)f.actors=true;
    if(failure==2)check(f.gate.revoke(&f.container,f.error),"revoke before admission");
    if(failure==3)++f.origin.serial;
    auto access=f.access();if(failure==3)access.actual=[](const r::Origin&,std::string& why){why="wrong serial";return false;};
    check(!r::detail::admit(f.origin,f.verify(),std::move(access),lease,f.error),"missing class proof rejects");
    check(f.reads==0&&!lease.engaged(),"NO raw typed reads before failed admission");
  }
  {
    Fixture f;r::RawClassLease lease;std::atomic<bool> held=false,done=false;
    std::thread creator([&]{check(f.limits.try_lock(),"creator owns native limits before seeking IDM");held=true;while(!done)std::this_thread::yield();f.limits.unlock();});
    while(!held)std::this_thread::yield();
    check(!f.admit(lease)&&!lease.engaged()&&f.reads==0,"busy limits try-lock under existing IDM cut returns without blocking");
    done=true;creator.join();
  }
  for(unsigned field=0;field<6;++field){
    Fixture f;r::RawClassLease lease;r::Snapshot output;output.count=77;
    if(field==0)f.source.count=1;else f.source.ids[field-1]=0x80000001u;
    check(f.admit(lease),"nonzero globals are not read to establish admission");
    check(!lease.snapshot(f.origin,output,f.error)&&output.count==77,"inconsistent globals reject atomically, never zeroed/masked");
  }
  for(bool final:{false,true}){
    Fixture f;r::RawClassLease lease;r::Snapshot output;
    check(f.admit(lease),"admit before hostile verifier");
    f.mutate_at=f.verifications+(final?2:1);
    if(final)check(lease.check(f.origin,f.error),"intermediate publication check");
    check(!lease.check(f.origin,f.error),"revoke inside verifier rejected including FINAL");
    check(f.unsafe_callbacks==0,"post-verifier revocation prevents next Native/profile callback");
    check(!lease.snapshot(f.origin,output,f.error)&&f.reads==0,"revocation sticky, no later raw read");
  }
  {
    Fixture f;r::RawClassLease lease;check(f.admit(lease),"admit origin check fixture");
    auto other=f.origin;++other.serial;r::Snapshot out;
    check(!lease.snapshot(other,out,f.error)&&f.reads==0,"foreign same-generation serial rejected BEFORE read");
  }
  {
    Fixture f;r::RawClassLease lease;auto access=f.access();unsigned calls=0;
    check(r::detail::admit(f.origin,[&](const r::Origin&,std::string&){++calls;return true;},std::move(access),lease,f.error),"admit foreign-thread fixture");
    const auto before=calls;bool accepted=true;
    std::thread foreign([&]{std::string error;accepted=lease.check(f.origin,error);});foreign.join();
    check(!accepted&&calls==before,"foreign thread does not invoke verifier or touch class fields");
  }
#if defined(__cpp_exceptions)
  {
    Fixture f;r::RawClassLease lease;
    check(!r::detail::admit(f.origin,[](const r::Origin&,std::string&)->bool{throw std::runtime_error("verifier");},f.access(),lease,f.error),"throwing verifier fails closed");
    check(f.reads==0&&!lease.engaged(),"throwing admission performs no raw read");
  }
#endif
  std::cout<<"RawSPU lease "<<checks<<" checks PASS"<<std::endl;
}

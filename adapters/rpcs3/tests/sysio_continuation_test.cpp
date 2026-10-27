// Sidecar continuation semantics and real physical Gate; no Native actor claim.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_sysio_continuation.h"
#include "fxo_lifecycle_gate.h"
#include <cstdlib>
#include <iostream>
#include <thread>
#include <stdexcept>
namespace s=emucap_rpcs3::sysio_continuation;
using emucap_rpcs3::fxo_lifecycle::Gate;
unsigned checks;
void check(bool ok,const char* reason){++checks;if(!ok){std::cerr<<"check "<<checks<<": "<<reason<<'\n';std::abort();}}
struct Boundary {
  int actual_container=0,idm=0;Gate gate;
  std::optional<Gate::Reader> reader;
  s::Origin origin;
  Boundary(){std::string e;check(gate.bind(&actual_container,e),"bind actual FXO Gate");reader=gate.try_read(&actual_container,e);check(bool(reader),"retain physical FXO reader");origin={9,17,&*reader,&idm};}
  s::Verify actual(){return [this](const s::Origin& request,std::string& error){if(request!=origin||!reader->valid()){error="actual cut revoked";return false;}return true;};}
};
static s::Owner owner(std::uint64_t tick=80){return {tick,0x1000000,7};}
static s::CoreActor blocked(std::uint64_t deadline=s::forever){return {0x1000001,s::ActorPhase::blocked,deadline,0};}
int main(){
  std::string error;s::Ledger ledger;const s::Key key{0x1000001,0x12000000};
  {
    auto write=ledger.try_write(error);check(bool(write),"short ledger writer");
    check(write->bind(key,owner(),error)&&write->arm(key,owner(),error),"arm before Native receive");
    Boundary b;check(!ledger.try_read(b.origin,b.actual(),b.actual(),error),"reader cannot pass active Native effect writer");
  }
  Boundary b;
  {
    auto read=ledger.try_read(b.origin,b.actual(),b.actual(),error);check(bool(read),"retained read lease");
    s::Snapshot snapshot;
    const auto actor=blocked();check(read->capture(std::span(&actor,1),snapshot,error)&&snapshot.records.size()==1,"armed actual blocked receive captured");
    check(snapshot.records[0].phase==s::Phase::receive_armed&&!snapshot.records[0].pending,"waiting receive has no delivered event");
    check(!ledger.try_write(error),"Native effect writer rejects BEFORE mutation while read retained");
    check(read->check(b.origin,error),"FINAL retains lease");
    check(!ledger.try_write(error),"FINAL check does not release physical lease");
  }
  const s::Event event{0xfedcba9876543210ull,1,6,0x8000000080000001ull};
  for(auto delivery:{s::Delivery::dequeue,s::Delivery::direct}){
    {
      auto write=ledger.try_write(error);check(bool(write),"delivery writer");
      check(write->begin_delivery(key,event,delivery,owner(160),error),"snapshot payload BEFORE Native dequeue/waiter unlink/GPR/awake");
      check(!ledger.try_read(b.origin,b.actual(),b.actual(),error),"no capture between ledger update and Native effect completion");
      check(write->end_delivery(key,error),"Native effect finished under same writer lease");
      check(write->received(key,0,owner(160),error),"record actual receive return separately from GPR3");
    }
    {
      auto write=ledger.try_write(error);check(bool(write),"delay transition writer");
      check(write->delay(key,100,10100,10000,false,owner(8000),error),"actual registered Guest 10000us deadline");
    }
    {
      auto read=ledger.try_read(b.origin,b.actual(),b.actual(),error);check(bool(read),"delay snapshot lease");
      s::Snapshot snap;auto actor=blocked(10100*80);
      check(read->capture(std::span(&actor,1),snap,error),"capture stable delay only when actual Core blocked/deadline agree");
      check(snap.records[0].pending&&snap.records[0].event==event&&snap.records[0].delivery==delivery,"dequeued/direct payload retained despite empty native queue");
      actor.deadline++;check(!read->capture(std::span(&actor,1),snap,error),"different Core deadline rejected");
    }
    {
      auto write=ledger.try_write(error);check(bool(write),"wake writer");
      check(!write->wake(key,10099,false,owner(807920),error),"early wake does not consume notification or event");
      check(write->wake(key,10100,true,owner(808000),error),"real Guest deadline reached");
      check(!write->skip_notify(key,owner(808000),error),"notification event cannot get a synthetic skipped-call ACK");
      check(write->notify_begin(key,owner(808000),error),"notify remains an active Native mutation");
    }
    {
      auto read=ledger.try_read(b.origin,b.actual(),b.actual(),error);s::Snapshot snap;auto actor=blocked();
      check(bool(read)&&!read->capture(std::span(&actor,1),snap,error),"notify_active is Unsupported, never Pad receipt");
    }
    {
      auto write=ledger.try_write(error);check(bool(write),"notify result writer");
      check(write->notify_result(key,false,owner(808000),error),"unsuccessful notify keeps payload");
      check(write->delay(key,10100,10200,100,true,owner(808000),error),"Guest 100us retry deadline");
      check(write->wake(key,10200,true,owner(816000),error)&&write->notify_begin(key,owner(816000),error),"retry readmission before notify");
      check(write->notify_result(key,true,owner(816000),error)&&write->arm(key,owner(816080),error),"only completed notify allows next receive");
    }
  }
  {
    auto write=ledger.try_write(error);check(bool(write),"ignored event kind writer");
    auto ignored=event;ignored.data1=2;
    check(write->begin_delivery(key,ignored,s::Delivery::dequeue,owner(),error)&&write->end_delivery(key,error)&&write->received(key,0,owner(),error),"non-notification event retains all four payload words");
    check(write->delay(key,20000,30000,10000,false,owner(),error)&&write->wake(key,30000,true,owner(),error),"ignored event still has its actual Guest delay");
    check(write->skip_notify(key,owner(),error)&&write->arm(key,owner(),error),"explicit ignored-kind branch completes without pretending to call notify");
  }
  for(unsigned mutate_at:{1u,3u}){
    Boundary cut;unsigned calls=0;
    auto verify=[&](const s::Origin&,std::string&){if(++calls==mutate_at)(void)cut.gate.revoke(&cut.actual_container,error);return true;};
    auto read=ledger.try_read(cut.origin,cut.actual(),verify,error);
    if(mutate_at==1){check(!read,"revoke during acquisition verifier rejects");continue;}
    check(bool(read),"acquire before FINAL revocation");
    check(read->check(cut.origin,error),"intermediate retained check");
    check(!read->check(cut.origin,error)&&!read->check(cut.origin,error),"FINAL revocation rejects and stays sticky");
  }
  {
    auto read=ledger.try_read(b.origin,b.actual(),b.actual(),error);check(bool(read),"foreign origin fixture");
    auto foreign=b.origin;++foreign.serial;check(!read->check(foreign,error),"same-generation stale serial rejected");
  }
  {
    auto read=ledger.try_read(b.origin,b.actual(),b.actual(),error);check(bool(read),"foreign thread fixture");
    bool ok=true;std::thread foreign([&]{std::string e;ok=read->check(b.origin,e);});foreign.join();check(!ok,"foreign thread cannot use read lease");
  }
  {
    s::Ledger failed;
    {auto write=failed.try_write(error);check(bool(write),"Native receive error writer");
      check(write->bind(key,owner(),error)&&write->arm(key,owner(),error)&&write->received(key,0x80010013u,owner(),error),"actual ECANCELED return is recorded independently of GPR3");
      check(write->finish(key,0,true,owner(),error),"actual thread exit may still carry GPR3 zero");}
    auto read=failed.try_read(b.origin,b.actual(),b.actual(),error);s::Snapshot snap;auto actor=blocked();actor.phase=s::ActorPhase::done;
    check(bool(read)&&read->capture(std::span(&actor,1),snap,error),"finished actual Core actor capture");
    check(snap.records[0].receive_returned&&snap.records[0].receive_result==0x80010013u&&snap.records[0].exit_result==0,"receive error is never replaced with synthetic success from exit GPR3");
  }
#if defined(__cpp_exceptions)
  check(!ledger.try_read(b.origin,b.actual(),[](const s::Origin&,std::string&)->bool{throw std::runtime_error("verifier");},error),"throwing verifier rejects");
#endif
  std::cout<<"sys_io continuation "<<checks<<" checks PASS\n";
}

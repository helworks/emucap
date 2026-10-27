// Production Raw observation frame/publication seam with the real FXO Gate.
#include "native_lifecycle.h"
#include "raw_spu_lease.h"
#include "fxo_lifecycle_gate.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <shared_mutex>
using namespace emucap_rpcs3;
static unsigned checks;
static void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<checks<<": "<<why<<'\n';std::abort();}}
struct Fixture {
  int container{};fxo_lifecycle::Gate gate;std::string error;
  std::optional<fxo_lifecycle::Gate::Reader> reader;
  std::shared_mutex idm,limits;std::shared_lock<std::shared_mutex> idm_lock;
  observe::Partial source;
  using Cut=native_root::IdentityCut<fxo_lifecycle::Gate::Reader,std::shared_lock<std::shared_mutex>>;
  std::optional<Cut> cut;
  unsigned calls=0,reads=0;bool mutate=false;std::function<void()> hostile;
  Fixture():idm_lock(idm){
    check(gate.bind(&container,error),"bind Gate");reader=gate.try_read(&container,error);check(bool(reader),"real Reader");
    cut.emplace(7,11,*reader,idm_lock);source.capture_generation=7;source.capture_serial=11;
    source.exact_identity_complete=true;source.identity_origin=cut->origin();
  }
  auto frozen(){return [this]{++calls;if(mutate&&hostile)hostile();return true;};}
  auto actual(){return [this](std::string& why){return cut->actual(source.identity_origin,why);};}
  raw_spu_lease::detail::Access access(){return {
    [this](const lifecycle_state::Origin& requested,std::string& why){
      if(requested!=lifecycle_state::Origin{7,11,&*reader,&idm_lock})return false;
      return cut->actual(source.identity_origin,why);},
    [](std::string&){return true;},
    [this](std::string& why){return raw_spu_lease::detail::try_mutex(limits,why);},
    [](std::string&){return true;},
    [this](raw_spu_lease::Snapshot& out,std::string&){++reads;out={};return true;}};}
  template<class Frame> bool admit(Frame& frame){return raw_spu_lease::detail::admit(
    frame.origin(),frame.verifier(),access(),frame.raw(),error);}
  bool writer_blocked(){bool raw=true,idm_write=true;std::thread writer([&]{
    raw=limits.try_lock();if(raw)limits.unlock();idm_write=idm.try_lock();if(idm_write)idm.unlock();
  });writer.join();return !raw&&!idm_write;}
};
int main(){
  using Frame=native_lifecycle::RawFrame<Fixture::Cut>;
  {
    Fixture f;
    {Frame frame(*f.cut,f.source,f.frozen(),f.actual());check(f.admit(frame),"admit actual Raw engine");
      raw_spu_lease::Snapshot observed;check(frame.raw().snapshot(frame.origin(),observed,f.error)&&f.reads==1,"typed read under class lock");
      check(f.writer_blocked(),"class lock after provider returned");
      check(frame.complete(f.error)&&f.source.capture_complete,"owner complete transition");
      bool published=false;
      check(native_root::publish_retained([&](std::string& why){return frame.check(why);},[&]{
        check(f.writer_blocked(),"class lock during serialization");return std::string("all six globals");
      },[&](const auto& text,std::string&){check(text=="all six globals"&&f.writer_blocked(),"class lock at actual publication");published=true;return true;},f.error)&&published,"guarded publication");
      check(frame.actual(f.error)&&f.writer_blocked(),"local hold through FINAL/owned result commit");}
    check(f.limits.try_lock(),"only owner scope releases class mutex");f.limits.unlock();
  }
  for(unsigned mutation=0;mutation<7;++mutation){
    Fixture f;Frame frame(*f.cut,f.source,f.frozen(),f.actual());check(f.admit(frame),"admit hostile serialization fixture");
    check(frame.complete(f.error),"complete before serializer");bool published=false;
    const bool accepted=native_root::publish_retained([&](std::string& why){return frame.check(why);},[&]{
      switch(mutation){case 0:++f.source.capture_generation;break;case 1:++f.source.capture_serial;break;
      case 2:f.source.identity_origin.reader=nullptr;break;case 3:f.source.identity_origin.idm_lock=nullptr;break;
      case 4:f.source.exact_identity_complete=false;break;case 5:f.source.capture_complete=false;break;
      case 6:check(f.gate.revoke(&f.container,f.error),"revoke Gate while serializing");break;}
      return std::string("stale");
    },[&](const auto&,std::string&){published=true;return true;},f.error);
    check(!accepted&&!published,"POSTserialize rejection BEFORE publisher");
    check(f.writer_blocked(),"failed observation still pins lock until owner scope exit");
    check(!frame.check(f.error),"revocation sticky");
  }
  {
    Fixture f;Frame frame(*f.cut,f.source,f.frozen(),f.actual());
    f.hostile=[&]{f.source.capture_complete=true;};f.mutate=true;
    check(!f.admit(frame)&&f.reads==0,"callback cannot prematurely complete collection before read");
  }
  {
    Fixture f;Frame frame(*f.cut,f.source,f.frozen(),f.actual());check(f.admit(frame),"admit FINAL hostile callback");
    check(frame.complete(f.error),"complete FINAL fixture");bool published=false;
    check(!native_root::publish_retained([&](std::string& why){return frame.check(why);},[&]{
      f.hostile=[&]{check(f.gate.revoke(&f.container,f.error),"FINAL callback revokes real Reader");};f.mutate=true;
      return std::string("prepared");
    },[&](const auto&,std::string&){published=true;return true;},f.error)&&!published,"FINAL true callback cannot conceal revoked cut");
  }
  {
    Fixture f;Frame frame(*f.cut,f.source,f.frozen(),f.actual());check(f.admit(frame),"admit owner-thread fixture");
    const auto before=f.calls;bool accepted=true;std::thread foreign([&]{std::string why;accepted=frame.check(why);});foreign.join();
    check(!accepted&&f.calls==before,"foreign thread cannot borrow or transfer local lease/callback");
  }
  {
    Fixture f;Frame frame(*f.cut,f.source,f.frozen(),f.actual());check(f.admit(frame),"admit lifecycle-envelope fixture");
    f.source.lifecycle.emplace();f.source.lifecycle->origin=frame.origin();
    check(frame.complete(f.error),"freeze complete lifecycle receipt envelope");
    f.source.lifecycle->origin.serial++;
    check(!frame.check(f.error),"lifecycle receipt cannot be restamped after owner completion");
  }
  std::cout<<"Raw Root retention "<<checks<<" checks PASS; no Native emulator claim\n";
}

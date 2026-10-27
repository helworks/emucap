#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#define private public
#include "emucap_producer.h"
#undef private
#include <cstdio>
#include <future>
#include <stdexcept>
using namespace emucap_producer;
namespace {
int checks=0,failures=0;
void check(bool value,const char* text){++checks;if(!value){++failures;std::fprintf(stderr,"FAIL: %s\n",text);}}
struct FrameBackend : Backend {
  std::vector<Region> rs;bool block_halt=false,released=false;
  std::promise<void> halted;std::mutex mutex;std::condition_variable release;
  std::string system() const override{return "test";}
  std::string adapter() const override{return "entry-restore";}
  std::string build() const override{return "isolated";}
  std::string content_path() const override{return {};}
  std::vector<Region>& regions() override{return rs;}
  std::vector<std::string> button_names() const override{return {"cross"};}
  void set_buttons(uint64_t) override{}
  void cpu_state(std::vector<CpuState>&) override{}
  bool save_state(std::vector<uint8_t>&,std::string&) override{return false;}
  bool load_state(const std::vector<uint8_t>&,std::string&) override{return false;}
  bool capture(FrameImage&,std::string&) override{return false;}
  void halt() override{
    if(!block_halt)return;
    std::unique_lock<std::mutex> lock(mutex);halted.set_value();release.wait(lock,[&]{return released;});
  }
  void unblock(){std::lock_guard<std::mutex> lock(mutex);released=true;release.notify_all();}
};
void commit_selected(Producer& p,InputCommit& context,std::string& error){
  InputRequest request{};request.mask=1;InputReceipt receipt;InputWriter writer;
  const bool acquired=context.acquire(p.input_target(),request,InputPurpose::restore,writer,error);
  check(acquired,"selected restore acquired before positive validation fixture");
  check(acquired&&writer.commit(receipt),"positive validation fixture uses actual selected commit");
}
void entry_closes_actual_phase(){
  FrameBackend backend;Producer p(backend);p.started_=true;p.restoring_=true;
  InputCommit context;std::string error;InputRequest request{};request.mask=1;
  check(p.prepare_restore_input(1,context,error),"restore context minted before actual entry");
  commit_selected(p,context,error);
  const auto origin=p.input_target();p.entry(); // Real frame-paced entry/park, unfrozen returns normally.
  check(p.restore_validated_.load(),"entry actually published validated phase");
  InputReceipt receipt;bool applied=false;
  {InputWriter writer;const bool acquired=context.acquire(origin,request,InputPurpose::restore,writer,error);
    check(!acquired,"entry invalidates retained restore context before acquisition");
    if(acquired)applied=writer.commit(receipt);}
  check(!applied,"stale restore cannot commit after actual entry");
  check(p.held_mask_.load()==1&&p.override_engaged_.load(),"entry-stale restore cannot change committed Common state");
}
void parked_entry_releases_state_mutex(){
  FrameBackend backend;backend.block_halt=true;auto halted=backend.halted.get_future();
  Producer p(backend);p.started_=true;p.restoring_=true;p.frozen_=true;
  InputRequest request{};request.mask=1;std::string error;InputCommit restore;
  check(p.prepare_restore_input(1,restore,error),"parked entry restore prepared");
  commit_selected(p,restore,error);
  auto probe=p.make_input_commit(request,InputPurpose::live,error);const auto origin=p.input_target();
  p.service_=std::thread([&]{p.entry();});halted.get();
  check(p.restore_validated_.load()&&p.at_entry_.load(),"real parked entry retains entry marker and validated phase");
  {InputWriter reader;check(probe.acquire(origin,request,InputPurpose::live,reader,error),"phase mutex released before park/virtual halt");}
  {InputWriter stale;check(!restore.acquire(origin,request,InputPurpose::restore,stale,error),"restore rejected while real entry is parked");}
  backend.unblock();p.stop();
  check(!p.service_.joinable(),"stop joins parked entry without phase mutex held");
}
void notify_and_entry_use_same_transition(){
  FrameBackend backend;Producer p(backend);p.started_=true;p.restoring_=true;std::string error;InputCommit context;
  check(p.prepare_restore_input(1,context,error),"notify phase context prepared");
  commit_selected(p,context,error);
  check(p.notify_restore_validated(),"notify closes actual phase");p.entry();
  InputRequest request{};request.mask=1;InputWriter writer;
  check(!context.acquire(p.input_target(),request,InputPurpose::restore,writer,error),"entry cannot reopen phase closed by notify");
  check(!p.notify_restore_validated(),"duplicate notify remains rejected");
}
void entry_does_not_park_under_writer(){
  FrameBackend backend;Producer p(backend);p.started_=true;p.restoring_=true;std::string error;InputCommit context;
  check(p.prepare_restore_input(1,context,error),"writer-held entry context prepared");
  InputRequest request{};request.mask=1;
  {InputWriter writer;check(context.acquire(p.input_target(),request,InputPurpose::restore,writer,error),"writer acquired before reentrant entry");
    bool rejected=false;try{p.entry();}catch(const std::logic_error&){rejected=true;}
    check(rejected&&!p.restore_validated_.load(),"entry rejects before phase mutation/park under input writer");}
}
}
int main(){entry_closes_actual_phase();parked_entry_releases_state_mutex();notify_and_entry_use_same_transition();entry_does_not_park_under_writer();
  std::printf("entry restore: %d checks, %d failures\n",checks,failures);return failures?1:0;}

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
#include <stdexcept>
using namespace emucap_producer;
namespace {
int checks=0,failures=0;
void check(bool value,const char* text){++checks;if(!value){++failures;std::fprintf(stderr,"FAIL: %s\n",text);}}
struct BackendFixture : Backend {
  std::vector<Region> rs;Producer* owner=nullptr;unsigned unhalts=0;uint64_t mask_seen_at_unhalt=0;
  std::string system() const override{return "test";}
  std::string adapter() const override{return "restore-readiness";}
  std::string build() const override{return "isolated";}
  std::string content_path() const override{return {};}
  std::vector<Region>& regions() override{return rs;}
  std::vector<std::string> button_names() const override{return {"cross"};}
  void set_buttons(uint64_t) override{}
  void cpu_state(std::vector<CpuState>&) override{}
  bool save_state(std::vector<uint8_t>&,std::string&) override{return false;}
  bool load_state(const std::vector<uint8_t>&,std::string&) override{return false;}
  bool capture(FrameImage&,std::string&) override{return false;}
  void unhalt() override{++unhalts;mask_seen_at_unhalt=owner->held_mask_.load();}
};
void pending_notify(uint64_t target){
  BackendFixture backend;Producer p(backend);backend.owner=&p;p.started_=true;p.restoring_=true;
  InputCommit selected;std::string error;check(p.prepare_restore_input(target,selected,error),"selected restore context prepared");
  check(!p.notify_restore_validated(),"pending selected restore must not notify validated");
  check(!p.restore_validated_.load(),"pending notify publishes no validated marker");
  check(p.held_mask_.load()==0,"pending notify leaves Common mask unchanged");
  InputRequest request{};request.mask=target;InputReceipt receipt;bool committed=false;
  {InputWriter writer;const bool acquired=selected.acquire(p.input_target(),request,InputPurpose::restore,writer,error);
    check(acquired,"failed readiness leaves pending token usable, not erased");
    if(acquired)committed=writer.commit(receipt);}
  check(committed&&receipt.status==InputStatus::committed,"selected actual commit produces readiness receipt");
  if(committed){
    check(p.notify_restore_validated(),"actual selected commit allows notify");
    check(p.restore_validated_.load()&&p.held_mask_.load()==target,"notify exposes committed selected mask");
  }
}
void pending_entry(){
  BackendFixture backend;Producer p(backend);backend.owner=&p;p.started_=true;p.restoring_=true;p.halted_=true;
  InputCommit selected;std::string error;check(p.prepare_restore_input(1,selected,error),"nonzero entry target prepared");
  bool rejected=false;try{p.entry();}catch(const std::runtime_error&){rejected=true;}
  check(rejected,"pending restore entry rejects before park");
  check(!p.restore_validated_.load()&&!p.at_entry_.load(),"pending entry publishes no validation or entry marker");
  check(backend.unhalts==0&&p.held_mask_.load()==0,"pending entry cannot proceed to guest/unhalt with old mask");
  InputRequest request{};request.mask=1;InputReceipt receipt;bool committed=false;
  {InputWriter writer;const bool acquired=selected.acquire(p.input_target(),request,InputPurpose::restore,writer,error);
    check(acquired,"entry readiness rejection preserves selected token");if(acquired)committed=writer.commit(receipt);}
  check(committed,"selected commit after rejected entry succeeds");
  if(committed){p.entry();check(p.restore_validated_.load()&&backend.unhalts==1&&backend.mask_seen_at_unhalt==1,
    "entry proceeds only after actual selected Common commit");}
}
void other_commit_cannot_substitute(bool legacy){
  BackendFixture backend;Producer p(backend);backend.owner=&p;p.started_=true;p.restoring_=true;
  InputCommit selected;std::string error;check(p.prepare_restore_input(1,selected,error),"selected context before other purpose");
  if(legacy)p.restore_input_override(1);
  else (void)p.handle_line_now(R"({"id":1,"method":"set_input","params":{"buttons":["cross"]}})");
  check(p.held_mask_.load()==1,"other-purpose commit can match requested numeric mask");
  check(!p.notify_restore_validated()&&!p.restore_validated_.load(),"matching live/legacy commit cannot substitute selected restore receipt");
}
void no_issued_legacy_compatibility(){
  BackendFixture backend;Producer notify(backend);notify.started_=true;notify.restoring_=true;
  check(notify.notify_restore_validated(),"legacy without issued context still permits notify");
  Producer entry(backend);backend.owner=&entry;entry.started_=true;entry.restoring_=true;
  entry.restore_input_override(1);entry.entry();
  check(entry.restore_validated_.load()&&entry.held_mask_.load()==1,"legacy restore+entry without issued context remains compatible");
}
}
int main(){pending_notify(1);pending_notify(0);pending_entry();other_commit_cannot_substitute(false);other_commit_cannot_substitute(true);no_issued_legacy_compatibility();
  std::printf("restore readiness: %d checks, %d failures\n",checks,failures);return failures?1:0;}

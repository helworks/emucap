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
#include <cstdlib>
#include <stdexcept>
#include <type_traits>
using namespace emucap_producer;
namespace {
int failures=0,checks=0;
void check(bool ok,const char* name){++checks;if(!ok){++failures;std::fprintf(stderr,"FAIL: %s\n",name);}}
Json parsed(const std::string& bytes){Json out;std::string error;check(Json::parse(bytes,out,error),"reply parses");return out;}
const char* press=R"({"id":7,"method":"set_input","params":{"buttons":["cross"]}})";
struct Basic : Backend {
  std::vector<Region> rs;std::vector<std::string> order;
  uint64_t buttons=0;bool pointer=false;int x=0,y=0;bool pointer_support=true,throw_buttons=false;
  std::string system() const override{return "test";}
  std::string adapter() const override{return "isolated";}
  std::string build() const override{return "prototype";}
  std::string content_path() const override{return {};}
  std::vector<Region>& regions() override{return rs;}
  std::vector<std::string> button_names() const override{return {"cross","start"};}
  void set_buttons(uint64_t mask) override{order.push_back("buttons");if(throw_buttons)throw std::runtime_error("reject");buttons=mask;}
  bool has_pointer() const override{return pointer_support;}
  bool set_pointer(bool down,int a,int b) override{order.push_back("pointer");pointer=down;x=a;y=b;return true;}
  void cpu_state(std::vector<CpuState>&) override{}
  bool save_state(std::vector<uint8_t>&,std::string&) override{return false;}
  bool load_state(const std::vector<uint8_t>&,std::string&) override{return false;}
  bool capture(FrameImage&,std::string&) override{return false;}
};
void defaults(){
  Basic backend;Producer p(backend);
  const auto reply=parsed(p.handle_line_now(R"({"id":1,"method":"set_input","params":{"buttons":["cross"],"pointer":{"down":true,"x":11,"y":22}}})"));
  check(reply.get("result").get("applied").as_bool(),"default applied");
  check(backend.order==std::vector<std::string>{"pointer","buttons"},"legacy pointer then buttons ordering");
  check(backend.buttons==1&&backend.pointer&&backend.x==11&&backend.y==22,"default request values");
  check(p.held_mask_.load()==1&&p.override_engaged_.load(),"default Common commits");
  parsed(p.handle_line_now(R"({"id":2,"method":"set_input","params":{"buttons":[]}})"));
  check(p.held_mask_.load()==0&&!p.override_engaged_.load(),"release commits zero");
  backend.pointer_support=false;backend.order.clear();
  parsed(p.handle_line_now(R"({"id":3,"method":"set_input","params":{"buttons":["start"],"pointer":{"x":1,"y":2}}})"));
  check(backend.order==std::vector<std::string>{"buttons"},"legacy unsupported pointer ignored by default");
  check(p.held_mask_.load()==2,"default second bit");
}
void invalid_requests(){
  Basic backend;Producer p(backend);
  const char* bad[]={R"({"id":1,"method":"set_input","params":{"port":1,"buttons":["cross"]}})",
    R"({"id":1,"method":"set_input","params":{"buttons":["unknown"]}})",
    R"({"id":1,"method":"set_input","params":{"buttons":["cross"],"pointer":{"x":-1,"y":0}}})",
    R"({"id":1,"method":"set_input","params":{"buttons":["cross"],"pointer":{"x":2147483648,"y":0}}})",
    R"({"id":1,"method":"set_input","params":{"buttons":["cross"],"pointer":{"x":0,"y":0,"down":5}}})",
    R"({"id":1,"method":"set_input","params":{"buttons":["cross"],"pointer":false}})"};
  for(const auto* request:bad){
    check(!parsed(p.handle_line_now(request)).get("error").is_null(),"bad request rejected");
    check(backend.order.empty()&&p.held_mask_.load()==0&&!p.override_engaged_.load(),"bad request has no effects");
  }
}
struct Deferred : Basic {
  std::mutex mutex;std::condition_variable cv;bool pending=false,done=false,ok=false;
  bool reject_pointer=true,throw_before=false,stop_after_commit=false;
  InputRequest request{};InputCommit commit;InputReceipt supplied{};Producer* producer=nullptr;
  std::thread::id acquired_on{};std::string failure;
  bool input_transaction(const InputRequest& r,InputCommit c,InputReceipt& receipt,std::string& error) override{
    if(throw_before)throw std::runtime_error("before effect");
    if(reject_pointer&&r.pointer.present){error="private digital has no pointer";return false;}
    std::unique_lock<std::mutex> lock(mutex);request=r;commit=std::move(c);pending=true;cv.notify_all();
    cv.wait(lock,[&]{return done;});receipt=supplied;error=failure;return ok;
  }
  void await(){std::unique_lock<std::mutex> lock(mutex);cv.wait(lock,[&]{return pending;});}
  void finish(bool value,const InputReceipt& receipt={},std::string error={}){
    std::lock_guard<std::mutex> lock(mutex);ok=value;supplied=receipt;failure=std::move(error);done=true;cv.notify_all();
  }
};
void deferred_owner(){
  Deferred backend;Producer p(backend);backend.producer=&p;std::string reply;
  const auto service_id=std::this_thread::get_id();
  std::thread service([&]{reply=p.handle_line_now(press);});backend.await();
  check(p.held_mask_.load()==0&&!p.override_engaged_.load()&&backend.buttons==0,"pending changes nothing");
  InputReceipt receipt{};std::string error;
  {
    InputWriter writer;
    check(backend.commit.acquire(p.input_target(),backend.request,InputPurpose::live,writer,error),"owner acquires");
    backend.acquired_on=std::this_thread::get_id();
    check(p.held_mask_.load()==0,"preflight before Common store");
    InputWriter nested;
    check(!backend.commit.acquire(p.input_target(),backend.request,InputPurpose::live,nested,error),"reentrant writer rejected");
    bool foreign=false;std::thread other([&]{InputReceipt wrong;foreign=writer.commit(wrong);});other.join();
    check(!foreign&&p.held_mask_.load()==0,"foreign thread cannot commit owner lease");
    backend.buttons=backend.request.mask;
    check(writer.commit(receipt),"owner commits");
    check(!writer.commit(receipt),"duplicate commit rejected");
  }
  backend.finish(true,receipt);service.join();
  check(backend.acquired_on==service_id,"commit executes owner, not service");
  check(parsed(reply).get("result").get("applied").as_bool(),"owner completion acknowledged");
  check(p.held_mask_.load()==1&&backend.buttons==1,"return observes owner writes");
  InputWriter duplicate;
  check(!backend.commit.acquire(p.input_target(),backend.request,InputPurpose::live,duplicate,error),"copied token remains single use");
}
void rejected_and_foreign(){
  Deferred backend;Producer p(backend);std::string reply;
  std::thread service([&]{reply=p.handle_line_now(press);});backend.await();
  Basic foreign_backend;Producer foreign(foreign_backend);std::string error;
  InputWriter writer;auto wrong=p.input_target();++wrong.session;
  check(!backend.commit.acquire(wrong,backend.request,InputPurpose::live,writer,error),"stale session rejected");
  check(!backend.commit.acquire(foreign.input_target(),backend.request,InputPurpose::live,writer,error),"foreign Producer/target rejected");
  wrong=p.input_target();wrong.backend=&foreign_backend;
  check(!backend.commit.acquire(wrong,backend.request,InputPurpose::live,writer,error),"foreign backend rejected");
  auto changed=backend.request;changed.mask=2;
  check(!backend.commit.acquire(p.input_target(),changed,InputPurpose::live,writer,error),"changed mask rejected");
  check(!backend.commit.acquire(p.input_target(),backend.request,InputPurpose::restore,writer,error),"wrong purpose rejected");
  backend.finish(false,{},"owner rejected");service.join();
  check(!parsed(reply).get("error").is_null(),"owner rejection acknowledged");
  check(p.held_mask_.load()==0&&backend.buttons==0,"rejected token no stores");
  check(!backend.commit.acquire(p.input_target(),backend.request,InputPurpose::live,writer,error),"late callback after reject cannot acquire");
}
void stopped_before_owner(){
  Deferred backend;Producer p(backend);std::string reply;
  std::thread service([&]{reply=p.handle_line_now(press);});backend.await();
  auto old=p.input_target();p.stop();
  InputWriter writer;std::string error;
  check(!backend.commit.acquire(old,backend.request,InputPurpose::live,writer,error),"stop before acquire rejects");
  backend.finish(false,{},"stopped");service.join();
  check(!parsed(reply).get("error").is_null(),"stopped request error");
  check(p.held_mask_.load()==0&&!p.override_engaged_.load(),"stop before commit no stores");
}
void committed_then_cancelled(){
  Deferred backend;Producer p(backend);std::string reply;
  std::thread service([&]{reply=p.handle_line_now(press);});backend.await();InputReceipt receipt;std::string error;
  {InputWriter writer;check(backend.commit.acquire(p.input_target(),backend.request,InputPurpose::live,writer,error),"before stop acquire");
    backend.buttons=1;check(writer.commit(receipt),"before stop commit");}
  p.stop();backend.finish(false,{},"cancel after commit");service.join();
  check(parsed(reply).get("result").get("applied").as_bool(),"cancel cannot erase committed acknowledgement");
  check(p.held_mask_.load()==1&&receipt.status==InputStatus::committed,"committed state retained");
}
void lifetime_and_restore(){
  InputCommit retained;InputRequest request{};InputTarget target{};std::string error;
  Basic backend;
  {auto producer=std::make_unique<Producer>(backend);target=producer->input_target();
    retained=producer->make_input_commit(request,InputPurpose::live,error);}
  InputWriter writer;check(!retained.acquire(target,request,InputPurpose::live,writer,error),"destroyed Producer token safe and revoked");
  Producer p(backend);InputCommit restore;
  check(!p.prepare_restore_input(1,restore,error),"restore unavailable without actual handoff phase");
  p.started_=true;p.restoring_=true;
  check(p.prepare_restore_input(2,restore,error),"actual restore phase creates context");
  InputRequest restored{};restored.mask=2;InputReceipt receipt;
  check(!restore.acquire(p.input_target(),restored,InputPurpose::live,writer,error),"restore cannot masquerade as live");
  {InputWriter owned;check(restore.acquire(p.input_target(),restored,InputPurpose::restore,owned,error),"restore owner acquires");
    check(owned.commit(receipt),"restore explicit commit");}
  check(p.held_mask_.load()==2&&receipt.purpose==InputPurpose::restore,"restore records purpose and state");
  InputCommit duplicate;check(!p.prepare_restore_input(1,duplicate,error),"duplicate restore ingress rejected");
}
void pointer_and_throw(){
  Deferred backend;Producer p(backend);
  check(!parsed(p.handle_line_now(R"({"id":1,"method":"set_input","params":{"buttons":["cross"],"pointer":{"x":1,"y":2}}})")).get("error").is_null(),"private pointer rejected before backend effects");
  check(backend.order.empty()&&!backend.pending&&p.held_mask_.load()==0,"private pointer and buttons untouched");
  backend.throw_before=true;
  check(!parsed(p.handle_line_now(press)).get("error").is_null(),"throw before commit is rejection");
  check(p.held_mask_.load()==0&&!p.override_engaged_.load(),"throw before commit no Common stores");
  Basic legacy;legacy.throw_buttons=true;Producer old(legacy);
  check(!parsed(old.handle_line_now(R"({"id":1,"method":"set_input","params":{"buttons":["cross"],"pointer":{"x":1,"y":2}}})")).get("error").is_null(),"legacy exception reported");
  check(legacy.pointer&&old.held_mask_.load()==0,"legacy pointer effects explicitly not rolled back");
}
void stale_order_forgery_and_phase(){
  Basic backend;Producer p(backend);std::string error;InputRequest first{};first.mask=1;InputRequest second{};second.mask=2;
  auto old=p.make_input_commit(first,InputPurpose::live,error);
  auto newer=p.make_input_commit(second,InputPurpose::live,error);
  InputReceipt receipt;
  {InputWriter writer;check(newer.acquire(p.input_target(),second,InputPurpose::live,writer,error),"newer request acquires");
    check(writer.commit(receipt),"newer request commits");}
  InputWriter stale;
  check(!old.acquire(p.input_target(),first,InputPurpose::live,stale,error),"older pending serial cannot overwrite newer commit");
  check(p.held_mask_.load()==2,"stale serial no store");
  Producer restore_owner(backend);restore_owner.started_=true;restore_owner.restoring_=true;InputCommit restore;
  check(restore_owner.prepare_restore_input(1,restore,error),"restore minted before phase transition");
  check(!restore_owner.notify_restore_validated(),"pending selected restore cannot validate early");
  {InputWriter owned;check(restore.acquire(restore_owner.input_target(),first,InputPurpose::restore,owned,error),"selected restore acquired before validation");
    check(owned.commit(receipt),"selected restore committed before validation");}
  check(restore_owner.notify_restore_validated(),"actual notify advances restore phase");
  check(!restore.acquire(restore_owner.input_target(),first,InputPurpose::restore,stale,error),"phase-closed restore rejected");
  check(restore_owner.held_mask_.load()==1,"phase-closed restore cannot change the already committed value");
  struct Forged : Basic {
    bool input_transaction(const InputRequest& request,InputCommit,InputReceipt& result,std::string&) override{
      result.status=InputStatus::committed;result.request=request;return true;
    }
  } forged;
  Producer forged_owner(forged);
  check(!parsed(forged_owner.handle_line_now(press)).get("error").is_null(),"forged receipt and true cannot invent commit");
  check(forged_owner.held_mask_.load()==0,"forged receipt no store");
  struct ReentrantStop : Basic {Producer* producer=nullptr;void set_buttons(uint64_t) override{producer->stop();}} reentrant;
  Producer outer(reentrant);reentrant.producer=&outer;
  check(!parsed(outer.handle_line_now(press)).get("error").is_null(),"legacy callback stop completes and final commit rejects");
  check(outer.held_mask_.load()==0,"legacy callback stop no Common commit");
  struct ReentrantStart : Basic {Producer* producer=nullptr;void set_buttons(uint64_t) override{producer->start();}} restarting;
  Producer startup(restarting);restarting.producer=&startup;
  check(!parsed(startup.handle_line_now(press)).get("error").is_null(),"legacy callback start invalidates prior session before commit");
  check(startup.held_mask_.load()==0,"legacy callback start no stale Common commit");
}
void startup_cancel_allocation(){
  Basic backend;Producer p(backend);std::string error;InputRequest request{};request.mask=1;
  const auto before=p.input_target();auto token=p.make_input_commit(request,InputPurpose::live,error);
  setenv("EMUCAP_PORT","0",1);
  check(!p.start(),"test start has no managed endpoint");
  check(p.input_target().session!=before.session,"real start changes session epoch");
  InputWriter writer;
  check(!token.acquire(before,request,InputPurpose::live,writer,error),"pre-launch context stale after start");
  check(p.held_mask_.load()==0,"pre-launch stale no stores");
  struct AllocationReject : Basic {
    bool input_transaction(const InputRequest&,InputCommit,InputReceipt&,std::string&) override{throw std::bad_alloc();}
  } allocation;
  Producer rejected(allocation);
  check(!parsed(rejected.handle_line_now(press)).get("error").is_null(),"allocation failure before acquire rejected");
  check(rejected.held_mask_.load()==0&&allocation.order.empty(),"allocation rejection has no input effects");
  struct Cancel : Deferred {
    bool revoked_before_cancel=false;
    bool self_paced() const override{return true;}
    void cancel_pending() override {
      InputWriter w;std::string e;
      revoked_before_cancel=!commit.acquire(producer->input_target(),request,InputPurpose::live,w,e);
      finish(false,{},"cancelled");
    }
  } cancelled;
  Producer owner(cancelled);cancelled.producer=&owner;owner.started_=true;owner.startup_done_=true;std::string reply;
  std::thread service([&]{reply=owner.handle_line_now(press);});cancelled.await();owner.stop();service.join();
  check(cancelled.revoked_before_cancel,"stop revokes before invoking cancellation/drain");
  check(!parsed(reply).get("error").is_null()&&owner.held_mask_.load()==0,"cancel pending request no commit");
}
void legacy_restore_source_ingress(){
  Basic legacy;Producer original(legacy);
  original.restore_input_override(1);
  check(original.held_mask_.load()==1&&original.override_engaged_.load(),"legacy actual entry preserves Common override");
  check(legacy.order.empty()&&legacy.buttons==0,"legacy restore does not reapply Native buttons");
  struct Strict : Basic {
    unsigned rejected=0;
    bool legacy_restore_input(const InputRequest&,InputCommit,InputReceipt&,std::string& error) override{
      ++rejected;error="strict restore requires actual retained boundary/token";return false;
    }
  } strict;
  Producer p(strict);bool threw=false;
  try{p.restore_input_override(1);}catch(const std::runtime_error&){threw=true;}
  check(threw&&strict.rejected==1,"actual compatibility entry dispatches strict Source rejection");
  check(p.held_mask_.load()==0&&!p.override_engaged_.load()&&strict.order.empty(),"strict legacy rejection before every store");
  p.started_=true;p.restoring_=true;InputCommit context;std::string error;
  check(p.prepare_restore_input(2,context,error),"strict future path has separate internal context");
  InputRequest request{};request.mask=2;InputReceipt receipt;
  {InputWriter writer;check(context.acquire(p.input_target(),request,InputPurpose::restore,writer,error),"explicit restore context acquires without legacy entry");
    check(writer.commit(receipt),"explicit restore commits Common without fake Native proof");}
  check(p.held_mask_.load()==2&&strict.rejected==1,"internal path does not reopen rejected legacy API");
}
}
int main(){
  static_assert(std::is_trivially_copyable<InputRequest>::value,"typed request");
  static_assert(std::is_trivially_copyable<InputReceipt>::value,"no allocation receipt");
  static_assert(!std::is_copy_constructible<InputWriter>::value,"exclusive writer");
  defaults();invalid_requests();deferred_owner();rejected_and_foreign();stopped_before_owner();committed_then_cancelled();lifetime_and_restore();pointer_and_throw();stale_order_forgery_and_phase();startup_cancel_allocation();legacy_restore_source_ingress();
  std::printf("%d checks, %d failures\n",checks,failures);return failures?1:0;
}

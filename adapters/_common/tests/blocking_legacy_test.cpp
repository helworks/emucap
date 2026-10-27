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
void check(bool ok,const char* message){++checks;if(!ok){++failures;std::fprintf(stderr,"FAIL: %s\n",message);}}
enum class WaitIn { buttons, pointer, has_pointer };
struct BlockingLegacyBackend : Backend {
  WaitIn locus;
  std::vector<Region> rs;
  mutable std::promise<void> callback_entered;
  mutable std::mutex wait_mutex;
  mutable std::condition_variable cancellation;
  bool cancelled=false;
  unsigned cancel_calls=0,button_effects=0,pointer_effects=0;
  InputCommit captured;InputRequest request{};
  explicit BlockingLegacyBackend(WaitIn at):locus(at){}
  void wait_for_cancel() const {
    std::unique_lock<std::mutex> lock(wait_mutex);
    callback_entered.set_value();
    cancellation.wait(lock,[&]{return cancelled;});
  }
  std::string system() const override{return "test";}
  std::string adapter() const override{return "blocking-legacy";}
  std::string build() const override{return "prototype-p1";}
  std::string content_path() const override{return {};}
  std::vector<Region>& regions() override{return rs;}
  std::vector<std::string> button_names() const override{return {"cross"};}
  bool self_paced() const override{return true;}
  bool has_pointer() const override{if(locus==WaitIn::has_pointer)wait_for_cancel();return true;}
  bool set_pointer(bool,int,int) override{if(locus==WaitIn::pointer)wait_for_cancel();++pointer_effects;return true;}
  void set_buttons(uint64_t) override{if(locus==WaitIn::buttons)wait_for_cancel();++button_effects;}
  void cancel_pending() override{
    std::lock_guard<std::mutex> lock(wait_mutex);++cancel_calls;cancelled=true;cancellation.notify_all();
  }
  bool input_transaction(const InputRequest& r,InputCommit token,InputReceipt& receipt,std::string& error) override{
    // Capture instrumentation only: the actual default ingress executes intact.
    request=r;captured=token;
    return Backend::input_transaction(r,std::move(token),receipt,error);
  }
  void cpu_state(std::vector<CpuState>&) override{}
  bool save_state(std::vector<uint8_t>&,std::string&) override{return false;}
  bool load_state(const std::vector<uint8_t>&,std::string&) override{return false;}
  bool capture(FrameImage&,std::string&) override{return false;}
};
bool one(WaitIn locus){
  BlockingLegacyBackend backend(locus);Producer producer(backend);
  // Controlled Common lifecycle fixture, using the real stop/service join.
  producer.started_=true;producer.startup_done_=true;
  const auto expected=producer.input_target();
  auto entered=backend.callback_entered.get_future();std::string reply;
  producer.service_=std::thread([&]{
    reply=producer.handle_line_now(locus==WaitIn::buttons
      ? R"({"id":1,"method":"set_input","params":{"buttons":["cross"]}})"
      : R"({"id":1,"method":"set_input","params":{"buttons":["cross"],"pointer":{"x":1,"y":2}}})");
  });
  entered.get(); // No polling, sleeps or timeout defines success/failure.
  bool callback_unleased=false;
  {InputWriter probe;std::string error;
    callback_unleased=backend.captured.acquire(expected,backend.request,InputPurpose::live,probe,error);
    check(callback_unleased,"default virtual callback retains no Common writer mutex");}
  if(!callback_unleased){
    // Deterministic RED: observing the held mutex proves stop cannot acquire
    // it to reach cancellation. Direct cancel below is cleanup ONLY, never PASS.
    std::puts("RED: writer held across blocking legacy callback; direct test cancel is cleanup, not stop proof");
    backend.cancel_pending();producer.service_.join();producer.stop();return false;
  }
  std::promise<void> stopped;auto done=stopped.get_future();
  const auto callback_thread=producer.service_.get_id();std::thread::id stop_thread;
  std::thread stopper([&]{stop_thread=std::this_thread::get_id();producer.stop();stopped.set_value();});
  done.get();stopper.join(); // Real stop must cancel AND join the blocked service.
  check(stop_thread!=callback_thread,"stop executes on a different thread from the blocked callback");
  check(!producer.service_.joinable(),"real stop joined the service");
  check(backend.cancel_calls==1,"only actual Producer stop triggered cancellation");
  check(producer.held_mask_.load()==0&&!producer.override_engaged_.load(),"post-cancel revalidation prevents Common stores");
  Json result;std::string error;check(Json::parse(reply,result,error),"rejected response parses");
  check(!result.get("error").is_null(),"stopped legacy operation is not acknowledged as committed");
  if(locus!=WaitIn::buttons)check(backend.button_effects==0,"stop between pointer callbacks prevents a later button callback");
  if(locus==WaitIn::has_pointer)check(backend.pointer_effects==0,"stop during has_pointer prevents set_pointer");
  // A setter may already have device effects: this is NOT a device rollback claim.
  return true;
}
}
int main(){
  for(auto locus:{WaitIn::buttons,WaitIn::pointer,WaitIn::has_pointer})if(!one(locus))break;
  std::printf("blocking legacy: %d checks, %d failures\n",checks,failures);return failures?1:0;
}

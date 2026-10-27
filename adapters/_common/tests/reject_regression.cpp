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
struct RejectBackend : Backend {
  std::vector<Region> rs;
  std::string system() const override{return "test";}
  std::string adapter() const override{return "isolated";}
  std::string build() const override{return "prototype";}
  std::string content_path() const override{return {};}
  std::vector<Region>& regions() override{return rs;}
  std::vector<std::string> button_names() const override{return {"cross"};}
  void set_buttons(uint64_t) override{throw std::runtime_error("preflight reject");}
  void cpu_state(std::vector<CpuState>&) override{}
  bool save_state(std::vector<uint8_t>&,std::string&) override{return false;}
  bool load_state(const std::vector<uint8_t>&,std::string&) override{return false;}
  bool capture(FrameImage&,std::string&) override{return false;}
};
int main(){
  RejectBackend backend;Producer producer(backend);
  try{producer.handle_line_now(R"({"id":1,"method":"set_input","params":{"buttons":["cross"]}})");}catch(...){}
  if(producer.held_mask_.load()!=0||producer.override_engaged_.load()){
    std::puts("FAIL: backend rejected, but Common input changed before preflight");return 1;
  }
  std::puts("PASS: rejected input leaves Common unchanged");return 0;
}

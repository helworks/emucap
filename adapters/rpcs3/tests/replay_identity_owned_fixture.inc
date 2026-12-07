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
#include "mcp_transaction.h"
#include <cstdio>
#include <cstdlib>
#include <new>
static std::atomic<bool> fail_next_allocation{false};
void* operator new(std::size_t n){if(fail_next_allocation.exchange(false))throw std::bad_alloc();
 if(auto* p=std::malloc(n?n:1))return p;
 throw std::bad_alloc();}
void operator delete(void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}
using namespace emucap_producer;
namespace mcp=emucap_rpcs3::mcp;
namespace replay=emucap_rpcs3_replay;
namespace {
unsigned checks=0,failures=0;
void check(bool ok,const char* why){++checks;if(!ok){++failures;std::fprintf(stderr,"FAIL %s\n",why);}}
struct BackendFixture:Backend {
  std::vector<Region> rs;
  std::string system()const override{return "controlled";}
  std::string adapter()const override{return "owned-replay";}
  std::string build()const override{return "pure-actual-common";}
  std::string content_path()const override{return {};}
  std::vector<Region>& regions()override{return rs;}
  std::vector<std::string> button_names()const override{return {"cross","circle"};}
  void set_buttons(uint64_t)override{std::abort();}
  void cpu_state(std::vector<CpuState>&)override{}
  bool save_state(std::vector<uint8_t>&,std::string&)override{return false;}
  bool load_state(const std::vector<uint8_t>&,std::string&)override{return false;}
  bool capture(FrameImage&,std::string&)override{return false;}
};
// Pure C++ cut, never a Native renderer/PPU/Frozen or four-domain Native proof.
struct Cut {
  mcp::Stamp value{7,{0,0,0},this,&value,this,std::this_thread::get_id()};
  mutable bool held=true;
  mutable unsigned calls=0;unsigned revoke_at=0;
  mcp::Stamp stamp()const{return value;}
  bool actual(std::string&)const{return held;}
  bool check(std::string&)const{++calls;if(revoke_at&&calls==revoke_at){held=false;return true;}return held;}
};
struct Fixture {
  std::atomic<bool> active{false};std::atomic<uint32_t> d1{0},d2{0};
  mcp::Gate gate;Cut cut;BackendFixture backend;Producer common{backend};mcp::Replay owned;
  std::string error;
  Fixture(){
    // Common-only handoff phase setup, as in its frozen readiness fixture.
    // Context and commit receipt themselves are made by the REAL Common API.
    common.started_=true;common.restoring_=true;
    check(gate.starting(common.input_target(),{&active,&d1,&d2},error),"actual Common target bound");
    check(gate.activate(cut,common.input_target(),error),"controlled initial cut activated");
  }
  ~Fixture(){std::string e;check(gate.close(e),"close after all checkpoint borrows end");}
  std::vector<uint8_t> bytes(bool ram=false){
    replay::Snapshot snapshot;snapshot.frame=0;snapshot.position={20,7,2};snapshot.witness={11,22,33,44};
    replay::Event event;event.frame=0;event.position={10,7,1};event.address=1;
    if(ram){event.kind=1;event.region=0;event.address=0x30008;event.data={1};}
    snapshot.events.push_back(event);std::vector<uint8_t> out;
    check(replay::encode(snapshot,out,error),"real RPL2 codec encodes controlled fixture");return out;
  }
};

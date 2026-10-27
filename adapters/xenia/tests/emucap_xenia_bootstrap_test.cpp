#include "../host/emucap_xenia_scheduler.h"
#include <atomic>
#include <cassert>
#include <thread>
#include <vector>

static std::vector<uint64_t> Bootstrap(bool delayed_worker) {
  emucap_xenia::Scheduler s;
  std::atomic<bool> start{!delayed_worker},work{false},finish{false},entered{false};
  s.Register(1,1,0,true);
  std::thread cp([&]{
    while(!start.load())std::this_thread::yield();
    s.Enter(1);entered=true;
    s.Await([&]{return work.load();});
    work=false;
    s.Await([&]{return finish.load();});
    s.Leave(1);
  });
  std::thread starter([&]{start=true;});
  // The external bootstrap caller owns neither guest token nor native lock.
  s.WaitForPark(1);
  assert(entered);
  work=true;s.Notify();
  // Queue-empty alone is insufficient: the callback may still be executing.
  // Wait for its next actual idle enrollment before registering the guest.
  s.WaitForPark(1,[&]{return !work.load();});
  s.Register(6,0,13,true);s.Enter(6);
  auto words=s.SemanticWords();
  bool rejected=false;
  try{s.WaitForPark(1);}catch(const std::logic_error&){rejected=true;}
  assert(rejected);assert(s.Now()==0);s.Leave(6);
  s.EnterHostCritical();rejected=false;
  try{s.WaitForPark(1);}catch(const std::logic_error&){rejected=true;}
  assert(rejected);s.LeaveHostCritical();
  finish=true;s.Notify();cp.join();starter.join();
  return words;
}
int main(){
  auto expected=Bootstrap(false);
  for(unsigned i=0;i<16;++i)assert(Bootstrap(i%2)==expected);
  std::puts("emucap_xenia_bootstrap_test: ok");
}

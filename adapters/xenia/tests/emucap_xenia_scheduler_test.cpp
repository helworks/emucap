// The production scheduler must arbitrate guest execution, never host wake order.
#include "emucap_xenia_scheduler.h"
#include <cassert>
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <thread>
#include <vector>
using emucap_xenia::Scheduler;
static void PublicationOrder(bool delayed) {
  Scheduler s(2); s.Register(1,0,8,true);
  s.CreateObject(50,Scheduler::ObjectKind::ManualEvent,0);
  std::promise<void> submitted, release, completed;
  auto gate=release.get_future(); auto done=completed.get_future();
  uint64_t boundary=Scheduler::Forever;
  std::thread guest([&] {
    s.Enter(1);
    auto first=s.ReservePublication(); assert(first==1); auto second=s.ReservePublication();
    s.Publish(second,[&]{assert(boundary==1);s.Set(50,1);});
    submitted.set_value();
    if (!delayed) gate.wait();
    s.Poll();
    assert(boundary==1);
    assert(s.Wait({50},false,1,false)==0);
    s.Exit(1); completed.set_value();
  });
  submitted.get_future().wait();
  if (delayed) {
    // Watchdog only: guest progress must park at the reserved boundary, even
    // with another completion already present and a timeout otherwise due.
    while(s.Now()<1)std::this_thread::yield();
    assert(s.Now()==1);
    assert(done.wait_for(std::chrono::milliseconds(0))==std::future_status::timeout);
  }
  s.Publish(1,[&]{boundary=s.Now();});
  release.set_value(); guest.join();
}
static void WaitAllAbandoned() {
  Scheduler s; s.Register(1,0,8,true);s.Enter(1);
  s.CreateObject(60,Scheduler::ObjectKind::Mutant,0,1,2);
  s.CreateObject(61,Scheduler::ObjectKind::ManualEvent,1);
  s.Register(2,0,8,false);s.Exit(2);
  assert(s.Wait({60,61},true,0,false)==0x80);
  s.Exit(1);
}
static void DuplicatesAndNesting() {
  Scheduler s(2);s.Register(1,0,8,true);s.Enter(1);s.Enter(1);
  s.CreateObject(70,Scheduler::ObjectKind::Semaphore,1,2);
  assert(s.Wait({70,70},true,0,false)==0xC000000D);
  assert(s.Value(70)==1);
  assert(s.Wait({70,70},false,0,false)==0);
  assert(s.Value(70)==0);
  s.Poll();s.Leave(1);assert(s.Owns());s.Poll();assert(s.Now()==2);
  s.Leave(1);assert(!s.Owns());s.Exit(1);
}
static void PublicationTimeout(bool reverse) {
  Scheduler s(2);s.Register(1,0,8,true);
  s.CreateObject(80,Scheduler::ObjectKind::ManualEvent,0);
  std::promise<void> reserved,release;
  auto gate=release.get_future();
  uint64_t callback_time=0;uint32_t result=Scheduler::Timeout;
  std::thread guest([&]{
    s.Enter(1);auto id=s.ReservePublication(5);assert(id==1);
    reserved.set_value();if(!reverse)gate.wait();
    result=s.Wait({80},false,5,false);assert(s.Now()==5);
    s.Exit(1);
  });
  reserved.get_future().wait();
  if(reverse){
    // Wait until the actor reaches its logical deadline before completing I/O.
    while(s.Now()<5)std::this_thread::yield();
  }
  s.Publish(1,[&]{callback_time=s.Now();s.Set(80,1);});
  release.set_value();guest.join();
  assert(callback_time==5);assert(result==0);
}
static void RecursiveHostCriticalRegion() {
  Scheduler s(2);s.Register(1,0,8,true);s.Register(2,0,8,true);
  std::vector<int> order;
  std::thread a([&]{s.Enter(1);s.EnterHostCritical();s.EnterHostCritical();
    s.Poll(2);assert(s.Owns());order.push_back(1);
    s.LeaveHostCritical();assert(s.Owns());order.push_back(2);
    bool rejected=false;try{s.Sleep(1);}catch(const std::logic_error&){rejected=true;}
    assert(rejected);s.LeaveHostCritical();order.push_back(4);s.Exit(1);});
  std::thread b([&]{s.Enter(2);order.push_back(3);s.Exit(2);});
  a.join();b.join();assert((order==std::vector<int>{1,2,3,4}));
}
static void NativeCompletionPermutation(bool reverse) {
  Scheduler s(2);s.Register(1,0,8,true);
  s.CreateObject(95,Scheduler::ObjectKind::ManualEvent,0);
  std::promise<void> reserved,first_gate,second_gate,first_ready,second_ready;
  auto first_release=first_gate.get_future(),second_release=second_gate.get_future();
  std::vector<int> commits;
  std::thread guest([&]{s.Enter(1);assert(s.ReservePublication(3)==1);
    assert(s.ReservePublication(3)==2);reserved.set_value();
    assert(s.Wait({95},false,3,false)==0);assert(s.Now()==3);s.Exit(1);});
  std::thread first([&]{first_release.wait();s.Publish(1,[&]{assert(s.Now()==3);commits.push_back(1);});first_ready.set_value();});
  std::thread second([&]{second_release.wait();s.Publish(2,[&]{assert(s.Now()==3);commits.push_back(2);s.Set(95,1);});second_ready.set_value();});
  reserved.get_future().wait();while(s.Now()<3)std::this_thread::yield();
  if(reverse){second_gate.set_value();second_ready.get_future().wait();first_gate.set_value();}
  else{first_gate.set_value();first_ready.get_future().wait();second_gate.set_value();}
  first.join();second.join();guest.join();assert((commits==std::vector<int>{1,2}));
}
static void CommandProcessorHandoff() {
  Scheduler s(2);s.Register(1,0,8,true);s.Register(2,0,8,true);
  int ring=0,fence=0;std::vector<int> order;
  std::promise<void> parked,allow_native;auto gate=allow_native.get_future();
  std::thread cpu([&]{
    s.Enter(1);order.push_back(1);ring=7;parked.set_value();
    s.Await([&]{return fence==9;});assert(s.Owns());order.push_back(4);s.Exit(1);
  });
  std::thread cp([&]{gate.wait();s.Enter(2);assert(s.Owns());assert(ring==7);
    order.push_back(2);
    // CP is stalled on a guest memory write, allowing CPU to progress.
    fence=9;s.Await([&]{return ring==8;});assert(s.Owns());order.push_back(5);s.Exit(2);
  });
  parked.get_future().wait();allow_native.set_value();
  // A second CPU transaction wakes the parked CP only at a guest boundary.
  cpu.join();s.Register(3,0,8,true);
  std::thread writer([&]{s.Enter(3);ring=8;order.push_back(3);s.Poll(2);s.Exit(3);});
  writer.join();cp.join();assert((order==std::vector<int>{1,2,4,3,5}));
}
static void PublicationDueOrder() {
  Scheduler s;s.Register(1,0,8,true);s.Enter(1);
  auto slow=s.ReservePublication(10),fast=s.ReservePublication(5);
  std::vector<uint64_t> due;
  s.Publish(slow,[&]{due.push_back(s.Now());});
  s.Publish(fast,[&]{due.push_back(s.Now());});
  s.Sleep(20);assert((due==std::vector<uint64_t>{5,10}));s.Exit(1);
}
static void SuspendWaiter() {
  Scheduler s(2);s.Register(1,0,8,true);s.Register(2,0,8,true);
  s.CreateObject(90,Scheduler::ObjectKind::AutoEvent,0);
  std::vector<int> order;
  std::thread a([&]{s.Enter(1);s.Wait({90},false,Scheduler::Forever,false);order.push_back(1);s.Exit(1);});
  std::thread b([&]{s.Enter(2);s.Ready(1,false);s.Set(90,1);s.Poll(2);order.push_back(2);s.Ready(1);s.Exit(2);});
  a.join();b.join();assert((order==std::vector<int>{2,1}));
}
int main() {
  PublicationOrder(false); PublicationOrder(true); WaitAllAbandoned();
  DuplicatesAndNesting();PublicationTimeout(false);PublicationTimeout(true);SuspendWaiter();PublicationDueOrder();CommandProcessorHandoff();
  NativeCompletionPermutation(false);NativeCompletionPermutation(true);RecursiveHostCriticalRegion();
  Scheduler s(2);
  s.Register(1, 0, 8, true); s.Register(2, 0, 8, true);
  std::vector<int> order;
  std::thread b([&] { s.Enter(2); for (int i=0;i<4;i++) { order.push_back(2); s.Poll(2); } s.Exit(2); });
  std::thread a([&] { s.Enter(1); for (int i=0;i<4;i++) { order.push_back(1); s.Poll(2); } s.Exit(1); });
  a.join(); b.join();
  assert((order==std::vector<int>{1,2,1,2,1,2,1,2}));
  assert(s.Now()==16);
  // Auto-reset: registration order wins even when native arrival is reversed.
  Scheduler w(2); w.Register(1,0,8,true); w.Register(2,0,8,true); w.Register(3,0,8,true);
  w.CreateObject(10,Scheduler::ObjectKind::AutoEvent,0,1);
  std::vector<int> wakes;
  std::thread c([&] { w.Enter(3); w.Set(10,1); w.Yield(); w.Set(10,1); w.Exit(3); });
  std::thread d([&] { w.Enter(2); assert(w.Wait({10},false,Scheduler::Forever,false)==0); wakes.push_back(2); w.Exit(2); });
  std::thread e([&] { w.Enter(1); assert(w.Wait({10},false,Scheduler::Forever,false)==0); wakes.push_back(1); w.Exit(1); });
  c.join();d.join();e.join();assert((wakes==std::vector<int>{1,2}));
  // Sleep only blocks the caller. Timer wins at a virtual deadline, no wall timer.
  Scheduler t(2); t.Register(1,0,8,true); t.Register(2,0,8,true);
  t.CreateObject(20,Scheduler::ObjectKind::ManualEvent,0,1);
  t.Schedule(5,0,[&]{t.Set(20,1);},{1,t.LogicalObjectId(20)});
  std::vector<int> phases;
  std::thread f([&]{t.Enter(2);phases.push_back(2);t.Exit(2);});
  std::thread g([&]{t.Enter(1);phases.push_back(1);assert(t.Wait({20},false,10,false)==0);assert(t.Now()==5);phases.push_back(3);t.Exit(1);});
  f.join();g.join();assert((phases==std::vector<int>{1,2,3}));
  Scheduler q; q.Register(1,0,8,true);q.Enter(1);
  q.CreateObject(30,Scheduler::ObjectKind::Semaphore,1,2);
  q.CreateObject(31,Scheduler::ObjectKind::AutoEvent,0,1);
  assert(q.Wait({30,31},true,0,false)==Scheduler::Timeout);
  assert(q.Value(30)==1);q.Set(31,1);
  assert(q.Wait({30,31},true,0,false)==0);assert(q.Value(30)==0);
  q.Schedule(7,0,[&]{q.Alert(1);},{2,1});
  assert(q.Wait({31},false,10,true)==Scheduler::UserApc);assert(q.Now()==7);
  q.ClearAlert(1);assert(q.Wait({31},false,3,false)==Scheduler::Timeout);assert(q.Now()==10);
  q.Exit(1);
  std::cout<<"emucap_xenia_scheduler_test: ok\n";
}

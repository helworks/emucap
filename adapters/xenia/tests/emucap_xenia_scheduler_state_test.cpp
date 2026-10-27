// Hidden scheduler state must be checked even when guest RAM/clock still match.
#include "emucap_xenia_scheduler.h"
#include <cassert>
#include <iostream>
#include <future>
#include <thread>
using emucap_xenia::Scheduler;
static void CanonicalWaitKeys() {
  Scheduler a(4),b(4);
  a.Register(1,0,8,true);a.Register(2,0,8,true);
  b.Register(1,0,8,true);b.Register(2,0,8,true);
  a.CreateObject(123,Scheduler::ObjectKind::AutoEvent,0);
  b.CreateObject(987654,Scheduler::ObjectKind::AutoEvent,0);
  std::promise<void> a_ready,b_ready,release;
  auto gate=release.get_future().share();
  std::thread aw([&]{a.Enter(1);assert(a.Wait({123},false,Scheduler::Forever,false)==0);a.Exit(1);});
  std::thread bw([&]{b.Enter(1);assert(b.Wait({987654},false,Scheduler::Forever,false)==0);b.Exit(1);});
  std::thread as([&]{a.Enter(2);a_ready.set_value();gate.wait();a.Set(123,1);a.Exit(2);});
  std::thread bs([&]{b.Enter(2);b_ready.set_value();gate.wait();b.Set(987654,1);b.Exit(2);});
  a_ready.get_future().wait();b_ready.get_future().wait();
  assert(a.SemanticWords()==b.SemanticWords());
  release.set_value();aw.join();bw.join();as.join();bs.join();
}
int main() {
  CanonicalWaitKeys();
  Scheduler a(4),b(4);
  a.Register(1,0,8,true);b.Register(1,0,8,true);
  // Different native allocation addresses denote identical logical objects.
  a.CreateObject(0x100,Scheduler::ObjectKind::AutoEvent,0);
  b.CreateObject(0x700000,Scheduler::ObjectKind::AutoEvent,0);
  assert(a.SemanticWords()==b.SemanticWords());
  a.Configure(1,2,9);assert(a.Now()==b.Now());
  assert(a.SemanticWords()!=b.SemanticWords());
  b.Configure(1,2,9);assert(a.SemanticWords()==b.SemanticWords());
  a.Enter(1);b.Enter(1);
  a.Yield();assert(a.Now()==b.Now());
  assert(a.SemanticWords()!=b.SemanticWords());
  b.Yield();assert(a.SemanticWords()==b.SemanticWords());
  a.Leave(1);b.Leave(1);
  auto event_a=a.Schedule(7,2,[]{},{1}),event_b=b.Schedule(7,2,[]{},{1});
  assert(event_a==event_b);assert(a.SemanticWords()==b.SemanticWords());
  a.Cancel(event_a);assert(a.SemanticWords()!=b.SemanticWords());
  b.Cancel(event_b);assert(a.SemanticWords()==b.SemanticWords());
  auto id=a.ReservePublication(10,{2});b.ReservePublication(10,{2});
  auto waiting=a.SemanticWords();assert(waiting==b.SemanticWords());
  // Host completion readiness is excluded; due/reservation semantics are not.
  a.Publish(id,[]{});assert(a.SemanticWords()==waiting);
  a.Ready(1,false);assert(a.Now()==b.Now());
  assert(a.SemanticWords()!=b.SemanticWords());
  std::cout<<"emucap_xenia_scheduler_state_test: ok\n";
}

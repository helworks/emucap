// SPDX-License-Identifier: GPL-2.0-or-later
#include "fxo_lifecycle_gate.h"
#include <atomic>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <utility>
using emucap_rpcs3::fxo_lifecycle::Gate;
namespace {
unsigned checks=0;
void check(bool ok){++checks;if(!ok){std::cerr<<"failed lifecycle check "<<checks<<'\n';std::abort();}}
struct Object {
  std::atomic<bool>& destroyed;
  int value=42;
  explicit Object(std::atomic<bool>& state):destroyed(state){}
  ~Object(){destroyed=true;}
};
void identities_and_moves() {
  Gate gate;int container=0,foreign=0;std::string error;
  check(!gate.try_read(&container,error));
  check(!gate.enter(&container,error));
  check(!gate.bind(nullptr,error));
  check(gate.bind(&container,error)&&error.empty());
  check(gate.bind(&container,error));
  check(!gate.bind(&foreign,error));
  check(!gate.try_read(&foreign,error));
  check(!gate.revoke(&foreign,error));
  auto reader=gate.try_read(&container,error);check(reader&&reader->valid());
  const auto epoch=reader->epoch();
  check(!gate.enter(&container,error)); // Reject a same-thread upgrade, never wait on itself.
  check(!gate.try_enter(&container,error));
  check(!gate.reopen(&container,error));
  auto foreign_valid=std::async(std::launch::async,[&]{return reader->valid();});
  check(!foreign_valid.get());
  Gate::Reader moved=std::move(*reader);check(!reader->valid()&&moved.valid());
  reader.reset();check(gate.state().readers==1);
  moved.reset();moved.reset();check(gate.state().readers==0);
  auto operation=gate.try_enter(&container,error);check(bool(operation));
  check(!gate.try_read(&container,error));
  Gate::Operation moved_op=std::move(*operation);
  check(!bool(*operation)&&bool(moved_op));operation.reset();
  check(gate.state().operations==1);moved_op.reset();
  auto next=gate.try_read(&container,error);check(next&&next->valid()&&next->epoch()>epoch);
}
void actual_storage_retention() {
  Gate gate;int container=0;std::string error;check(gate.bind(&container,error));
  std::atomic<bool> destroyed=false,writer_started=false;
  auto object=std::make_unique<Object>(destroyed);Object* actual=object.get();
  auto reader=gate.try_read(&container,error);check(reader&&reader->valid());
  auto busy=std::async(std::launch::async,[&]{std::string why;return bool(gate.try_enter(&container,why));});
  check(!busy.get());check(reader->valid());
  auto writer=std::async(std::launch::async,[&]{
    std::string why;auto operation=gate.enter(&container,why);
    if(!operation)return false;
    writer_started=true;object.reset();return true;
  });
  // Observe actual mutation intent, not elapsed time. It revokes publication
  // while the old reader still physically prevents object destruction.
  while(!gate.state().operations)std::this_thread::yield();
  check(!reader->valid());check(!destroyed&&!writer_started);
  check(actual->value==42);
  check(!gate.try_read(&container,error));
  reader.reset();check(writer.get());check(destroyed&&writer_started);
  check(gate.state().operations==0&&gate.state().readers==0);
}
void reentrant_and_cross_thread_operations() {
  Gate gate;int container=0;std::string error;check(gate.bind(&container,error));
  auto outer=gate.enter(&container,error);check(bool(outer));
  auto inner=gate.enter(&container,error);check(bool(inner)&&gate.state().operations==2);
  inner.reset();check(gate.state().operations==1);
  // A Native parent can join a child whose constructor also enters the gate.
  // The gate retains exclusion without serializing those writers against one another.
  auto child=std::async(std::launch::async,[&]{
    std::string why;auto operation=gate.enter(&container,why);
    return operation&&gate.state().operations==2&&!gate.try_read(&container,why);
  });
  check(child.get());check(gate.state().operations==1);
  check(!gate.try_read(&container,error));outer.reset();
  auto reader=gate.try_read(&container,error);check(reader&&reader->valid());
}
void teardown_and_native_lock_order() {
  Gate gate;int container=0;std::string error;check(gate.bind(&container,error));
  auto reader=gate.try_read(&container,error);check(reader&&reader->valid());
  std::mutex native_lock;
  auto foreign=std::async(std::launch::async,[&]{
    std::lock_guard lock(native_lock);std::string why;
    return !gate.try_enter(&container,why); // Never block holding a lock sought by the reader.
  });
  check(foreign.get());{std::lock_guard lock(native_lock);check(reader->valid());}
  check(gate.revoke(&container,error));check(!reader->valid());
  check(!gate.try_read(&container,error));check(!gate.reopen(&container,error));
  std::atomic<bool> semi_destructed=false;
  auto teardown=std::async(std::launch::async,[&]{
    std::string why;auto operation=gate.enter(&container,why);
    if(!operation)return false;
    semi_destructed=true;return true;
  });
  while(!gate.state().operations)std::this_thread::yield();
  check(!semi_destructed);reader.reset();check(teardown.get()&&semi_destructed);
  check(!gate.try_read(&container,error));check(gate.reopen(&container,error));
  auto next=gate.try_read(&container,error);check(next&&next->valid());
}
}
int main(){identities_and_moves();actual_storage_retention();reentrant_and_cross_thread_operations();
  teardown_and_native_lock_order();std::cout<<"FXO lifecycle gate "<<checks<<" checks PASS\n";}

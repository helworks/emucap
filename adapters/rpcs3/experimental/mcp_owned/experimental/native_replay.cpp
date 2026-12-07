// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_replay.h"
#include "native_spu_vertical.h"
#include "native_scheduler.h"
#include "native_mcp_input.h"
#include "emucap_producer.h"
#include "Emu/Memory/vm.h"
#include "Emu/System.h"
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <limits>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace emucap_rpcs3::native_replay {
namespace {
using namespace emucap_rpcs3_replay;
ReplaySession journal;
std::function<uint64_t()> frame_now;
Capture capture;
Held held;
Validated validated;
std::optional<identity::Identity> bound_identity;
struct Key { uint64_t frame; Position position; };
std::vector<Key> boundaries;
size_t next_boundary = 0;
enum class Result { live, pending, restored, failed, cancelled };
std::atomic<bool> replay_active{false};
std::mutex publication;
std::condition_variable completion;
Result result = Result::live;
std::string failure;
struct OwnedCallbacks {
  std::function<uint64_t()> frame;
  OwnedCapture capture;
  OwnedValidated validated;
  CaptureIdentity identity;
};
struct OwnedRuntime {
  std::mutex configuration;
  std::shared_ptr<const OwnedCallbacks> callbacks;
  mcp::Replay replay;
};
OwnedRuntime& owned_runtime(){static auto* value=new OwnedRuntime;return *value;}
std::shared_ptr<const OwnedCallbacks> owned_callbacks() {
  auto& runtime=owned_runtime();std::lock_guard lock(runtime.configuration);
  return runtime.callbacks; // mutex is RELEASED before ANY boundary/callback.
}


bool identity_now(identity::Identity& out,std::string& error) {
  const auto callbacks=owned_callbacks();
  const auto provider=native_mcp_input::requested()&&callbacks?callbacks->identity:CaptureIdentity{};
  if(!provider){error="RPC replay actual artifact identity provider unavailable";return false;}
  identity::Identity candidate;
  try {
    if(!provider(candidate,error)||!identity::valid(candidate,error)) {
      if(error.empty())error="RPC replay artifact identity capture failed";
      return false;
    }
  }catch(...){error="RPC replay artifact identity provider threw";return false;}
  out=candidate;return true;
}
bool decode_bound(const std::vector<uint8_t>& bytes,uint64_t frame,identity::Identity& saved,
                  Snapshot& snapshot,std::vector<uint8_t>& raw,std::string& error) {
  identity::Identity actual;
  if(!identity_now(actual,error)||!identity::unpack(bytes,actual,saved,snapshot,raw,error))return false;
  if(snapshot.frame!=frame){error="RPC identity envelope outer frame mismatch";return false;}
  return true;
}
bool current_bound(std::string& error) {
  identity::Identity actual;
  if(!bound_identity){error="RPC replay identity missing at event boundary";return false;}
  return identity_now(actual,error)&&identity::equal(*bound_identity,actual,error);
}


template<class Operation> bool with_identity(const identity::Identity& expected,Operation operation,std::string& error) {
  identity::Identity before,after;
  if(!identity_now(before,error)||!identity::equal(expected,before,error))return false;
  bool accepted=false;
  try {accepted=operation();}
  catch(...){
    std::string post;(void)identity_now(after,post);
    error="RPC identity-guarded callback threw";return false;
  }
  const bool held=identity_now(after,error)&&identity::equal(expected,after,error);
  return accepted&&held;
}

bool same(const Key& a, const Key& b) {
  return a.frame == b.frame && a.position.tick == b.position.tick &&
         a.position.actor == b.position.actor && a.position.sequence == b.position.sequence;
}
bool before(const Key& now, const Key& target) {
  // Overshoots in any monotonic component must reach ReplaySession's strict
  // mismatch check even if a different component is still behind.
  if (now.frame > target.frame || now.position.tick > target.position.tick ||
      now.position.sequence > target.position.sequence) return false;
  return now.frame < target.frame || now.position.tick < target.position.tick ||
         now.position.sequence < target.position.sequence;
}
void publish(Result state, std::string error = {}) {
  std::lock_guard<std::mutex> lock(publication);
  if (result == Result::cancelled) return;
  result = state; failure = std::move(error);
  replay_active.store(state == Result::pending, std::memory_order_release);
  completion.notify_all();
}
bool evaluate_owned(native_boundary::Frozen& boundary,bool owner_ppu,std::string& error) {
  if(!native_spu_vertical::capture_allowed(error))return false;
  auto callbacks=owned_callbacks();
  if(!callbacks){error="MCP owned replay callbacks missing";publish(Result::failed,error);return false;}
  auto& runtime=owned_runtime();
  if(!current_bound(error)){publish(Result::failed,error);return false;}
  auto result=mcp::Replay::Step::failed;
  try {
  const auto expected=*bound_identity;
  result=runtime.replay.checkpoint_with_frame(mcp::gate(),boundary,[callbacks,&expected,&error]{
      uint64_t frame=0;
      if(!with_identity(expected,[&]{frame=callbacks->frame();return true;},error))throw std::runtime_error(error);
      return frame;
    },
    [&](const mcp::ReadBorrow& borrow,ObservedWitness& observed,std::string& why) {
      return with_identity(expected,[&]{return callbacks->capture(boundary,borrow,observed,why);},why);
    },
    [&](const mcp::ReadBorrow& borrow,const emucap_producer::InputReceipt& receipt,std::string& why) {
      if(!borrow.check(why))return false;
      // Initial Ready already retains its actual backend ControllerHold. CPU
      // targets publish a real handoff BEFORE Common notify/publication.
      return with_identity(expected,[&]{
        return owner_ppu?native_boundary::retain(boundary,receipt.target,why):boundary.actual(why);
      },why);
    },
    [&](const mcp::ReadBorrow& borrow,const emucap_producer::InputReceipt& receipt,std::string& why) {
      return with_identity(expected,[&]{return callbacks->validated(borrow,receipt,why);},why);
    },error);
  }catch(...){(void)boundary.actual(error);error="MCP owned replay preparation/callback copy threw";}
  if(result==mcp::Replay::Step::failed) {
    std::string held_error;
    if(owner_ppu&&boundary.actual(held_error))
      (void)native_boundary::retain(boundary,runtime.replay.target(),held_error);
    publish(Result::failed,error);return false;
  }
  if(result==mcp::Replay::Step::restored)publish(Result::restored);
  return true;
}
bool apply(const native_boundary::Frozen& boundary, const Event& event, std::string& error) {
  if (!boundary.valid()) { error = "RPC replay event lost its frozen generation"; return false; }
  if (event.kind == 0) {
    if (!held) { error = "RPC replay input callback unavailable"; return false; }
    held(event.address); return true;
  }
  const auto size = event.data.size();
  if (event.kind != 1 || event.region > 1 || !size || event.address >= (uint64_t{1} << 32) ||
      size > (uint64_t{1} << 32) - event.address ||
      (event.region == 1 && event.address + size > 0x10000000) ||
      !vm::check_addr(static_cast<u32>(event.address), vm::page_writable, static_cast<u32>(size))) {
    error = "RPC replay RAM event is outside its live writable mapping"; return false;
  }
  std::memcpy(vm::g_base_addr + event.address, event.data.data(), size);
  return true;
}
bool evaluate(native_boundary::Frozen& boundary, std::string& error) {
  if (!boundary.valid() || !frame_now || !capture) {
    error = "RPC replay checkpoint has no complete frozen observer contract";
    publish(Result::failed, error); return false;
  }
  if(!current_bound(error)){
    native_boundary::retain(boundary);publish(Result::failed,error);return false;
  }
  const Key now{frame_now(), boundary.position};
  const auto outcome = journal.checkpoint(now.frame, now.position,
    [&](const Event& event, std::string& e) { return apply(boundary, event, e); },
    [&](ObservedWitness& observed, std::string& e) { return capture(boundary, observed, e); }, error);
  if (outcome == ReplaySession::Checkpoint::failed) {
    native_boundary::retain(boundary);
    publish(Result::failed, error); return false;
  }
  if (outcome == ReplaySession::Checkpoint::restored) {
    // No marker can escape before all four present/equal witness domains and
    // the observable held input have been accepted by the producer callback.
    if (held) held(journal.held_mask());
    if (!validated || !validated(journal.held_mask())) {
      error = "RPC producer rejected validated replay handoff";
      native_boundary::retain(boundary);
      publish(Result::failed, error); return false;
    }
    native_boundary::retain(boundary);
    publish(Result::restored); return true;
  }
  while (next_boundary < boundaries.size() && same(boundaries[next_boundary], now)) ++next_boundary;
  return true;
}
}
void configure(std::function<uint64_t()> frame, Capture observer, Held input, Validated notify, CaptureIdentity provider) {
  frame_now = std::move(frame); capture = std::move(observer);
  held = std::move(input); validated = std::move(notify);
  (void)provider; // Identity-bound replay is admitted only by the selected owned MCP path.
}
bool configure_owned(std::function<uint64_t()> frame,OwnedCapture capture,OwnedValidated validated,std::string& error,CaptureIdentity identity_provider) {
  if(!frame||!capture||!validated){error="incomplete MCP owned replay callbacks";return false;}
  auto prepared=std::make_shared<const OwnedCallbacks>(OwnedCallbacks{std::move(frame),std::move(capture),std::move(validated),std::move(identity_provider)});
  auto& runtime=owned_runtime();std::lock_guard lock(runtime.configuration);
  if(runtime.callbacks){error="MCP owned replay callbacks already configured";return false;}
  runtime.callbacks=std::move(prepared);error.clear();return true;
}
bool begin_owned(native_boundary::Frozen& boundary,mcp::Target target,const std::vector<uint8_t>& bytes,
                 uint64_t frame,const emucap_producer::InputCommit& context,std::string& error) {
  if(!native_spu_vertical::capture_allowed(error))return false;
  if(!native_mcp_input::requested()||!boundary.check(error)||!Emu.IsReady()){
    error="MCP owned replay requires actual Ready boundary before Guest execution";return false;
  }
  if(!owned_callbacks()){error="MCP owned replay callbacks missing";return false;}
  {
    std::lock_guard lock(publication);
    if(result!=Result::live){error="native replay unavailable for owned begin";return false;}
  } // No publication mutex while acquiring MCP/Context or invoking callbacks.
  identity::Identity saved;Snapshot decoded;std::vector<uint8_t> raw;
  if(!decode_bound(bytes,frame,saved,decoded,raw,error))return false;
  try {
    if(!owned_runtime().replay.begin(mcp::gate(),boundary,target,raw,frame,context,error))return false;
    bound_identity=saved;
  }catch(...){(void)boundary.actual(error);error="MCP replay begin preparation threw";return false;}
  publish(Result::pending);return true;
}
bool save_owned(native_boundary::Frozen& boundary,mcp::Target target,std::vector<uint8_t>& bytes,std::string& error) {
  if(!native_spu_vertical::capture_allowed(error))return false;
  auto callbacks=owned_callbacks();
  if(!native_mcp_input::requested()||!callbacks){error="MCP owned replay observer missing";return false;}
  identity::Identity actual;
  if(!identity_now(actual,error))return false;
  try {
    return owned_runtime().replay.save_prepared(mcp::gate(),boundary,target,[&]{
        uint64_t frame=0;
        if(!with_identity(actual,[&]{frame=callbacks->frame();return true;},error))throw std::runtime_error(error);
        return frame;
      },
      [&](const mcp::ReadBorrow& borrow,ObservedWitness& observed,std::string& why){
        return with_identity(actual,[&]{return callbacks->capture(boundary,borrow,observed,why);},why);
      },
      [&](const mcp::ReadBorrow& borrow,const std::vector<uint8_t>& raw,std::vector<uint8_t>& encoded,std::string& why){
        if(!borrow.verify(why))return false;
        return with_identity(actual,[&]{return identity::pack(actual,raw,encoded,why);},why);
      },bytes,error);
  }catch(...){(void)boundary.actual(error);error="MCP owned replay save preparation threw";return false;}
}
bool admit_identity(const std::vector<uint8_t>& bytes,uint64_t frame,std::vector<uint8_t>& journal_bytes,std::string& error) {
  identity::Identity saved;Snapshot snapshot;std::vector<uint8_t> raw;
  if(!decode_bound(bytes,frame,saved,snapshot,raw,error))return false;
  journal_bytes=std::move(raw);error.clear();return true;
}

bool begin(const std::vector<uint8_t>&,uint64_t,std::string& error) {
  error="Identity-bound RPC replay requires the selected owned MCP begin path";return false;
}
bool record(Event event, std::string& error) {
  if(native_mcp_input::requested()) {
    error="MCP journal mutation requires its explicit owner write borrow";return false;
  }
  std::lock_guard<std::mutex> lock(publication);
  if (result == Result::failed || result == Result::cancelled) { error = failure.empty() ? "RPC replay cancelled" : failure; return false; }
  const auto current=native_scheduler::checkpoint();
  if(!frame_now||event.frame!=frame_now()||event.position.tick!=current.tick||
     event.position.actor!=current.actor||event.position.sequence!=current.sequence){
    error="RPC external input does not match the actual causal boundary";return false;
  }
  return journal.record(std::move(event), error);
}
bool save(uint64_t,Position,const ObservedWitness&,std::vector<uint8_t>&,std::string& error) {
  error="Identity-bound RPC replay requires the selected owned MCP save path";return false;
}
std::vector<Event> events() {
  if(native_mcp_input::requested()) {
    mcp::Gate::Reader reader;std::string error;
    if(!mcp::gate().read(reader,error))throw std::runtime_error(error);
    auto result=reader.journal().events();
    if(!reader.check(error))throw std::runtime_error(error);
    return result;
  }
  std::lock_guard<std::mutex> lock(publication);return journal.events();
}
bool active() { return replay_active.load(std::memory_order_acquire); }
template<class NativeCpu> static bool checkpoint_impl(NativeCpu& ppu, bool blocked) {
  if (!active()) return true;
  if(native_mcp_input::requested()) {
    std::string error;
    // No Gate/publication/configuration mutex spans visit's actual CPU/RSX
    // ACK. The frame getter is invoked later UNDER the acquired writer.
    native_boundary::Action work=[](native_boundary::Frozen& boundary,std::string& why){return evaluate_owned(boundary,true,why);};
    return blocked?native_boundary::visit_wait(ppu,work,error):native_boundary::visit(ppu,work,error);
  }
  const auto p = native_scheduler::checkpoint();
  const Key now{frame_now(), {p.tick, p.actor, p.sequence}};
  if (next_boundary < boundaries.size() && before(now, boundaries[next_boundary])) return true;
  std::string error;
  native_boundary::Action work=[](native_boundary::Frozen& boundary, std::string& e) {
    return evaluate(boundary, e);
  };
  return blocked?native_boundary::visit_wait(ppu,work,error):native_boundary::visit(ppu,work,error);
}
bool checkpoint(ppu_thread& ppu) { return checkpoint_impl(ppu, false); }
bool checkpoint_wait(ppu_thread& ppu) { return checkpoint_impl(ppu, true); }
bool checkpoint(cpu_thread& source) {return checkpoint_impl(source,false);}
bool checkpoint_wait(cpu_thread& source) {return checkpoint_impl(source,true);}
bool initial_checkpoint(native_boundary::Frozen& boundary, std::string& error) {
  if(!native_spu_vertical::capture_allowed(error))return false;
  if (!active()) return true;
  if(native_mcp_input::requested())return evaluate_owned(boundary,false,error);
  const Key now{frame_now(), boundary.position};
  if (next_boundary < boundaries.size() && before(now, boundaries[next_boundary])) return true;
  return evaluate(boundary, error);
}
bool wait_until_target(std::string& error) {
  std::unique_lock<std::mutex> lock(publication);
  completion.wait(lock, [] { return result != Result::pending; });
  error = failure;
  if (result == Result::cancelled && error.empty()) error = "RPC replay cancelled";
  return result == Result::restored;
}
bool restart(const std::vector<uint8_t>& bytes, uint64_t outer_frame,
             const std::string& content, std::string& error) {
  if(!native_mcp_input::requested()){error="Identity-bound RPC restart requires selected owned MCP";return false;}
  Snapshot snapshot;identity::Identity saved;std::vector<uint8_t> raw;
  if(!decode_bound(bytes,outer_frame,saved,snapshot,raw,error))return false;
  identity::Digest target;
  if(!identity::file(content,target,error))return false;
  if(target!=saved.domains[0]){error="RPC restart target content differs from bound journal";return false;}
  if (snapshot.frame != outer_frame) { error = "RPC restart outer frame mismatch"; return false; }
#ifdef _WIN32
  error = "RPC restart replay requires POSIX exec"; return false;
#else
  const char* wrapper = std::getenv("EMUCAP_RPCS3_WRAPPER");
  const char* base = std::getenv("EMUCAP_RPCS3_BASE_HOME");
  if (!native_scheduler::enabled() || !wrapper || !*wrapper || !base || !*base) {
    error = "RPC restart wrapper/base/development scheduler configuration unavailable"; return false;
  }
  uint64_t generation = 0;
  if (const char* text = std::getenv("EMUCAP_RPCS3_RESTARTS")) {
    const auto end = text + std::strlen(text);
    const auto parsed = std::from_chars(text, end, generation);
    if (parsed.ec != std::errc{} || parsed.ptr != end) { error = "invalid RPC restart generation"; return false; }
  }
  std::string home;
  for (;;) {
    if (generation == std::numeric_limits<uint64_t>::max()) { error = "RPC restart generation overflow"; return false; }
    home = std::string(base) + "/restart-" + std::to_string(++generation);
    if (::mkdir(home.c_str(), 0700) == 0) break;
    if (errno != EEXIST) { error = "RPC restart mkdir: " + std::string(std::strerror(errno)); return false; }
  }
  const std::string path = home + ".replay";
  if (!emucap_producer::write_file_atomic(path, bytes, error)) return false;
  const std::vector<std::pair<std::string, std::string>> updates{
    {"EMUCAP_RPCS3_REPLAY", path}, {"EMUCAP_RPCS3_RESTARTS", std::to_string(generation)},
    {"EMUCAP_GENERATION_HOME", home}};
  std::vector<std::optional<std::string>> old;
  for (const auto& update : updates) {
    const char* value = std::getenv(update.first.c_str());
    old.push_back(value ? std::optional<std::string>(value) : std::nullopt);
  }
  auto rollback = [&] {
    for (size_t i = 0; i < updates.size(); ++i) {
      if (old[i]) ::setenv(updates[i].first.c_str(), old[i]->c_str(), 1);
      else ::unsetenv(updates[i].first.c_str());
    }
  };
  // Copy before setenv: POSIX permits environment updates to invalidate pointers.
  const std::string executable(wrapper);
  for (const auto& update : updates) {
    if (::setenv(update.first.c_str(), update.second.c_str(), 1) != 0) {
      error = "RPC restart setenv: " + std::string(std::strerror(errno)); rollback(); return false;
    }
  }
  std::fflush(stderr);
  ::execl(executable.c_str(), executable.c_str(), "--rom", content.c_str(), static_cast<char*>(nullptr));
  error = "RPC restart exec: " + std::string(std::strerror(errno));
  rollback();
  return false;
#endif
}
void cancel() {
  // Denial only; no gate acquisition or publication lock around callbacks.
  // Backend stop closes MCP first, then invokes this signal before its joins.
  if(native_mcp_input::requested())owned_runtime().replay.cancel();
  std::lock_guard<std::mutex> lock(publication);
  result = Result::cancelled; failure = "RPC replay cancelled";
  replay_active.store(false, std::memory_order_release); completion.notify_all();
}
}

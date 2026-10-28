// EXTERNAL PREPARATION ONLY. Same-capture diagnostic, never a Root witness.
#pragma once
#ifndef EMUCAP_SYSIO_DIAGNOSTIC_PUBLICATION_V1_H
#define EMUCAP_SYSIO_DIAGNOSTIC_PUBLICATION_V1_H
#include "native_lifecycle.h"
#include "sysio_continuation.h"
#include "emucap_rpcs3_observation_guard.h"
#include "emucap_producer.h"
#include "Emu/RSX/RSXThread.h"
namespace emucap_rpcs3::sysio_native {
class Publication {
  const native_root::NativeIdentityCut& cut_;
  const observe::Partial& source_;
  const observe::IdentityOrigin origin_;
  const uint64_t generation_,serial_;
  const bool exact_;
  const std::thread::id owner_=std::this_thread::get_id();
  CaptureLease lease_;
  sysio_continuation::Snapshot snapshot_;
  DiagnosticNative native_;
  observation_guard::Guard<&::rsx::get_current_renderer> boundary_;
  bool captured_=false,revoked_=false,attempted_=false;
  std::string reason_;
public:
  // Caller MUST validate cut.actual BEFORE construction: boundary_ resolves
  // the actual renderer and therefore may access FXO-owned storage.
  Publication(const native_root::NativeIdentityCut& cut,const observe::Partial& source,
      const std::function<bool()>& frozen)
    :cut_(cut),source_(source),origin_(source.identity_origin),
     generation_(source.capture_generation),serial_(source.capture_serial),
     exact_(source.exact_identity_complete),boundary_(generation_,frozen){}
  Publication(const Publication&)=delete;Publication& operator=(const Publication&)=delete;
  bool actual(std::string& error) {
    if(owner_!=std::this_thread::get_id()){error="SysIO publication belongs to another thread";return false;}
    const auto& o=source_.identity_origin;
    if(revoked_||!generation_||!serial_||origin_.generation!=generation_||origin_.serial!=serial_||
       !source_.capture_complete||!exact_||source_.exact_identity_complete!=exact_||
       source_.capture_generation!=generation_||source_.capture_serial!=serial_||
       o.generation!=origin_.generation||o.serial!=origin_.serial||
       o.reader!=origin_.reader||o.idm_lock!=origin_.idm_lock) {
      revoked_=true;error="SysIO companion complete-mode/origin changed";return false;
    }
    if(!cut_.actual(origin_,error)||!boundary_.actual(error)||!cut_.actual(origin_,error)) {
      revoked_=true;return false;
    }
    return true;
  }
  bool acquire(const std::function<bool()>& frozen,std::string& error) {
    if(!actual(error))return false;
    if(attempted_){error="SysIO companion acquisition cannot be repeated";return false;}attempted_=true;
    captured_=try_capture(cut_,source_,frozen,lease_,reason_)&&
      lease_.snapshot(snapshot_,reason_)&&lease_.diagnostic(native_,reason_);
    if(!captured_) {snapshot_={};native_={};if(reason_.empty())reason_="SysIO provider unavailable";}
    // Unsupported has no typed payload/receipt. No origin restamp or fake ACK.
    return actual(error);
  }
  bool bound(const native_root::Status& status,std::string& error) {
    if(!actual(error))return false;
    if(status.generation!=generation_||status.capture_serial!=serial_) {
      revoked_=true;error="SysIO companion Root publication belongs to another capture";return false;
    }
    return true;
  }
  bool check(std::string& error,native_lifecycle::NativeRawFrame* raw) {
    if(!actual(error))return false;
    if(raw&&(!raw->bound(cut_,source_,error)||!raw->check(error)))return false;
    // Raw callbacks occur first; SysIO callbacks are last. The last checks of
    // both common physical cuts after those callbacks invoke no arbitrary code.
    if(captured_?!lease_.check(error):!boundary_.check(error))return false;
    if(raw&&!raw->actual(error))return false;
    return actual(error);
  }
  emucap_producer::Json json()const {
    using emucap_producer::Json;
    auto u=[](uint64_t v){return Json(static_cast<unsigned long long>(v));};
    auto event=[&](const sysio_continuation::Event& e){auto j=Json::object();
      j.set("source",u(e.source));j.set("data1",u(e.data1));j.set("data2",u(e.data2));j.set("data3",u(e.data3));return j;};
    auto result=Json::object();result.set("schema",u(1));
    result.set("status",Json(captured_?"captured":"unsupported"));result.set("reason",Json(reason_));
    result.set("generation",u(generation_));result.set("capture_serial",u(serial_));
    result.set("diagnostic_only",Json(true));result.set("pad_receipt",Json(false));result.set("kernel_witness",Json(false));
    auto records=Json::array();
    for(const auto& r:snapshot_.records){auto row=Json::object();row.set("ppu",u(r.key.ppu));row.set("queue",u(r.key.queue));
      row.set("phase",u(static_cast<uint64_t>(r.phase)));row.set("delivery",u(static_cast<uint64_t>(r.delivery)));
      row.set("pending",Json(r.pending));row.set("event",event(r.event));
      auto owner=Json::object();owner.set("tick",u(r.owner.tick));owner.set("actor",u(r.owner.actor));owner.set("sequence",u(r.owner.sequence));row.set("owner",owner);
      row.set("start_us",u(r.start_us));row.set("end_us",u(r.end_us));row.set("requested_us",u(r.requested_us));
      row.set("receive_result",u(r.receive_result));row.set("receive_returned",Json(r.receive_returned));
      row.set("notify_ok",Json(r.notify_ok));row.set("notify_invoked",Json(r.notify_invoked));row.set("exit_result",u(r.exit_result));records.push(row);}
    result.set("records",records);
    if(captured_){auto native=Json::object();auto config=Json::object();
      config.set("present",Json(native_.config_present));config.set("counter",Json(static_cast<long long>(native_.config_counter)));
      config.set("ppu",u(native_.ppu));config.set("queue",u(native_.queue));native.set("config",config);
      auto cpu=Json::object();cpu.set("gpr4",u(native_.gpr[0]));cpu.set("gpr5",u(native_.gpr[1]));cpu.set("gpr6",u(native_.gpr[2]));cpu.set("gpr7",u(native_.gpr[3]));
      cpu.set("start_us",u(native_.start));cpu.set("end_us",u(native_.end));native.set("ppu",cpu);
      auto queue=Json::object();queue.set("exists",Json(native_.queue_exists));queue.set("id",u(native_.queue));
      queue.set("spu_waiter",Json(native_.spu_waiter));queue.set("ppu_waiter",u(native_.ppu_waiter));auto events=Json::array();
      for(const auto& e:native_.events)events.push(event(e));queue.set("events",events);native.set("queue",queue);
      auto core=Json::object();core.set("phase",u(static_cast<uint64_t>(native_.core.phase)));core.set("deadline",u(native_.core.deadline));core.set("transition",u(native_.core.transition));native.set("core",core);
      result.set("native",native);}
    return result;
  }
};
}
#endif

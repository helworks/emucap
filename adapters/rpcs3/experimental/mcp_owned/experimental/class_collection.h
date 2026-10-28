// Owner-local collecting contract. Payloads are data, never admission receipts.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>
namespace emucap_rpcs3::class_collection {
using Words=std::vector<std::pair<std::string,uint64_t>>;
struct Payload {
  std::string family;
  Words words;
  bool operator==(const Payload&)const=default;
};
inline Words usb_schema(bool hotplug) {
  Words words{{"handled_devices",0},{"pad_to_usb",0},{"is_init",0},{"ppu_waiter_present",0},
    {"hotplug_timeout",std::numeric_limits<uint64_t>::max()},{"hotplug_supported",0},
    {"device_counter",1},{"transfer_counter",0},{"pipe_counter",16},{"ldds",0},
    {"open_pipes",0},{"fake_transfers",0},{"queued_events",0},{"usb_devices",0},
    {"passthrough_devices",0},{"libusb_context_present",0}};
  if(hotplug)words.emplace_back("hotplug_callback_handle",0);
  for(unsigned i=0;i<7;++i)words.emplace_back("location."+std::to_string(i),0);
  for(unsigned i=0;i<68;++i) {
    const auto prefix="transfer."+std::to_string(i)+".";
    for(const auto* key:{"assigned_number","transfer_id","result","count","iso_buffer","iso_start",
        "iso_count","setup_bytes","libusb_transfer_present","busy","control_destination_present","fake",
        "expected_time","expected_result","expected_count"})words.emplace_back(prefix+key,0);
    for(unsigned packet=0;packet<8;++packet)words.emplace_back(prefix+"packet."+std::to_string(packet),0);
  }
  words.insert(words.end(),{{"worker.state",3},{"worker.os_born",1},{"worker.tasks_present",0},{"worker.control_pending",0}});
  return words;
}
inline Words wd_schema() {
  return {{"schema",1},{"present",1},{"policy",1},{"birth.entry_seen",1},{"birth.joined",1},
    {"control.needs_restart",0},{"control.active",0},{"control.timeout",0},
    {"worker.state",3},{"worker.os_born",1},{"worker.tasks_present",0},{"worker.control_pending",0}};
}
// Schema words are exact supported values, not a source/provider of state. The
// actual ClassLease snapshot must match EVERY key/value and its build layout.
// Native bindings fix all template parameters; callers cannot pass receipts.
template<class Cut,class Source,class Guard,class Lease,class Receipt,class Policy,class Acquire>
class Frame {
  const Cut& cut_;const Source& source_;Guard& guard_;
  const decltype(std::declval<Source>().identity_origin) origin_;
  const uint64_t generation_,serial_;
  const std::thread::id owner_=std::this_thread::get_id();
  const std::function<bool()> frozen_;
  const std::function<bool(std::string&)> physical_;
  Lease lease_;
  Receipt receipt_{};
  Payload payload_;
  std::atomic<bool> revoked_{false};
  bool attempted_=false,ready_=false,projected_=false,prepared_=false,complete_=false,busy_=false,verifying_=false;
  size_t trace_begin_=0;
  Words prepared_trace_;
  std::optional<uint64_t> kernel_;
  bool reject(std::string& error,const char* why){revoked_=true;error=why;return false;}
  bool owner(std::string& error)const {
    if(owner_==std::this_thread::get_id())return true;
    error="collecting frame belongs to another owner";return false;
  }
  bool same(bool expected_complete,std::string& error) {
    if(!owner(error))return false; // BEFORE any borrowed access
    if(revoked_){error="collecting frame revoked";return false;}
    const auto& o=source_.identity_origin;
    if(!generation_||!serial_||origin_.generation!=generation_||origin_.serial!=serial_||
       !origin_.reader||!origin_.idm_lock||!source_.exact_identity_complete||
       source_.capture_generation!=generation_||source_.capture_serial!=serial_||
       source_.capture_complete!=expected_complete||o.generation!=origin_.generation||
       o.serial!=origin_.serial||o.reader!=origin_.reader||o.idm_lock!=origin_.idm_lock)
      return reject(error,"collecting source mode/origin changed");
    if(!cut_.actual(origin_,error)){revoked_=true;return false;}
    if(projected_) {
      const auto& trace=source_.semantic_trace;
      if(trace.size()<trace_begin_+payload_.words.size())return reject(error,"collecting payload lost from trace");
      size_t found=0;
      for(size_t i=0;i<trace.size();++i)if(trace[i].first.starts_with(Policy::prefix())) {
        if(found>=payload_.words.size()||i!=trace_begin_+found||trace[i]!=payload_.words[found])
          return reject(error,"collecting trace schema/payload changed or duplicated");
        ++found;
      }
      if(found!=payload_.words.size())return reject(error,"collecting trace payload missing");
    }
    if(prepared_&&(source_.kernel_subset!=kernel_||source_.semantic_trace!=prepared_trace_))
      return reject(error,"collecting sealed bytes changed");
    return true;
  }
  template<class Action> bool invoke(Action&& action,std::string& error) {
    if(!owner(error))return false;
    if(busy_)return reject(error,"collecting callback reentered");
    if(!actual(error))return false;
    bool accepted=false,threw=false;busy_=true;
#if defined(__cpp_exceptions)
    try {
#endif
      accepted=action();
#if defined(__cpp_exceptions)
    }catch(...){threw=true;}
#endif
    busy_=false;
    const bool retained=actual(error); // POST true, false and throw
    if(threw)return reject(error,"collecting callback threw");
    if(!accepted||!retained)return reject(error,"collecting callback/hold rejected");
    return true;
  }
  bool current(std::string& error) {
    // ClassLease invokes this bridge inside acquire/snapshot. That expected
    // nesting is distinct from arbitrary caller reentry into the frame API.
    if(!owner(error))return false;
    if(verifying_)return reject(error,"collecting verifier reentered");
    if(!actual(error))return false;
    bool accepted=false,threw=false;verifying_=true;
#if defined(__cpp_exceptions)
    try {
#endif
      accepted=frozen_&&frozen_();
#if defined(__cpp_exceptions)
    }catch(...){threw=true;}
#endif
    verifying_=false;
    const bool retained=actual(error);
    if(!accepted||!retained||threw)return reject(error,"collecting frozen verifier rejected/threw");
    return true;
  }
  bool snapshot_matches(const Receipt& candidate,std::string& error) {
    if(candidate.generation!=generation_||candidate.serial!=serial_||!candidate.birth_epoch||
       !Policy::receipt(candidate)||candidate.words!=Policy::schema())
      return reject(error,"collecting actual class snapshot/schema unsupported or foreign");
    if(ready_&&(candidate.birth_epoch!=receipt_.birth_epoch||candidate.words!=receipt_.words))
      return reject(error,"collecting class birth/payload changed");
    return true;
  }
public:
  Frame(const Cut& cut,const Source& source,Guard& guard,std::function<bool()> frozen,
      std::function<bool(std::string&)> physical)
    :cut_(cut),source_(source),guard_(guard),origin_(source.identity_origin),
     generation_(source.capture_generation),serial_(source.capture_serial),
     frozen_(std::move(frozen)),physical_(std::move(physical)){}
  Frame(const Frame&)=delete;Frame&operator=(const Frame&)=delete;
  Frame(Frame&&)=delete;Frame&operator=(Frame&&)=delete;
  bool actual(std::string& error) {
    if(!same(complete_,error))return false;
    // Guard.actual and physical are callback-free in the Native binding. The
    // source/cut relation is nevertheless checked after both for focal attacks.
    if(!guard_.actual(error)||!same(complete_,error))return reject(error,"collecting caller Guard revoked");
    if(!physical_||!physical_(error)||!same(complete_,error))return reject(error,"collecting physical hold revoked");
    if(ready_&&!lease_.actual_collection_v1(error))return reject(error,"collecting physical class lease revoked");
    return true;
  }
  bool acquire(std::string& error) {
    if(!actual(error))return false;
    if(complete_||source_.kernel_subset||attempted_)return reject(error,"collecting acquisition is early and single-use");
    attempted_=true;
    const auto verifier=[this]{std::string why;return current(why);};
    if(!invoke([&]{return Acquire::hold(cut_,origin_,verifier,lease_,error);},error))return false;
    Receipt candidate;
    if(!invoke([&]{return Policy::snapshot(lease_,candidate,error);},error)||!snapshot_matches(candidate,error))return false;
    receipt_=std::move(candidate);
    payload_.family=Policy::family();
    payload_.words={{Policy::prefix()+"schema",1},{Policy::prefix()+"layout",Policy::layout()},
      {Policy::prefix()+"profile",1}};
    for(const auto& word:receipt_.words)payload_.words.emplace_back(Policy::prefix()+"field."+word.first,word.second);
    ready_=true;return actual(error);
  }
  bool check(std::string& error) {
    if(!owner(error))return false;
    if(!ready_)return reject(error,"collecting frame lacks actual class lease");
    Receipt current_snapshot;
    return invoke([&]{return Policy::snapshot(lease_,current_snapshot,error);},error)&&snapshot_matches(current_snapshot,error);
  }
  template<class Hash> bool append(Hash& hash,Words& trace,std::string& error) {
    if(!check(error))return false;
    if(complete_||prepared_||projected_||source_.kernel_subset||&trace!=&source_.semantic_trace)
      return reject(error,"collecting projection is single-use before kernel seal on the same source");
    for(const auto& word:trace)if(word.first.starts_with(Policy::prefix()))
      return reject(error,"collecting projection prefix already present");
    trace_begin_=trace.size();
    hash.text(Policy::family());hash.word(payload_.words.size());
    for(const auto& word:payload_.words){hash.text(word.first);hash.word(word.second);trace.push_back(word);}
    projected_=true;return actual(error);
  }
  bool prepare_complete(std::string& error) {
    if(!check(error))return false;
    if(complete_||prepared_||!projected_||!source_.kernel_subset)
      return reject(error,"collecting completion needs projected sealed kernel bytes");
    kernel_=source_.kernel_subset;prepared_trace_=source_.semantic_trace;prepared_=true;return actual(error);
  }
  // Only the collector owner calls this immediately beside the source store.
  // No class/frozen/guard/physical callback between expected and source modes.
  bool owner_completed(std::string& error) {
    if(!owner(error))return false;
    if(!prepared_||complete_||!same(true,error))return reject(error,"collecting premature/duplicate completion");
    complete_=true;return true;
  }
  bool bound(const Cut& cut,const Source& source,std::string& error) {
    if(!owner(error))return false;
    if(&cut!=&cut_||&source!=&source_)return reject(error,"collecting Root has foreign cut/source");
    return complete_&&projected_&&actual(error);
  }
  bool bound(uint64_t generation,uint64_t serial,std::string& error) {
    if(!actual(error))return false;
    if(!complete_||generation!=generation_||serial!=serial_)return reject(error,"collecting Root has foreign generation/serial");
    return true;
  }
  const Payload& payload()const{return payload_;} // read-only data, not a proof
};
// Shared Root consumer body. Every arbitrary callback is fenced by BOTH live
// frames, including the last lease verifier and serializer. No receipt overload.
template<class USB,class WD> class LivePair {
  USB* usb_;WD* wd_;
  const std::thread::id owner_=std::this_thread::get_id();
  std::atomic<bool> revoked_{false};
public:
  LivePair(USB* usb,WD* wd):usb_(usb),wd_(wd){}
  LivePair(const LivePair&)=delete;LivePair&operator=(const LivePair&)=delete;
  LivePair(LivePair&&)=delete;LivePair&operator=(LivePair&&)=delete;
  bool actual(std::string& error){
    if(owner_!=std::this_thread::get_id()){error="collecting pair belongs to another owner";return false;}
    if(revoked_){error="collecting pair revoked";return false;}
    const bool held=(!usb_||usb_->actual(error))&&(!wd_||wd_->actual(error));
    if(!held)revoked_=true;return held;
  }
  template<class Action> bool check(Action&& action,std::string& error) {
    if(!actual(error))return false;
    bool accepted=false,threw=false;
#if defined(__cpp_exceptions)
    try {
#endif
      accepted=action();
#if defined(__cpp_exceptions)
    }catch(...){threw=true;}
#endif
    const bool post=actual(error);
    if(!accepted||!post||threw){revoked_=true;return false;}
    // Each ClassLease snapshot includes its own final callback. POST the whole
    // pair after each, so the last family cannot revoke its earlier sibling.
    if(usb_){const bool held=usb_->check(error);const bool retained=actual(error);if(!held||!retained){revoked_=true;return false;}}
    if(wd_){const bool held=wd_->check(error);const bool retained=actual(error);if(!held||!retained){revoked_=true;return false;}}
    return actual(error);
  }
  template<class Cut,class Source> bool bound(const Cut& cut,const Source& source,std::string& error) {
    return (!usb_||usb_->bound(cut,source,error))&&(!wd_||wd_->bound(cut,source,error));
  }
  bool bound(uint64_t generation,uint64_t serial,const std::vector<Payload>& payloads,std::string& error) {
    if((usb_&&!usb_->bound(generation,serial,error))||(wd_&&!wd_->bound(generation,serial,error)))return false;
    if(payloads!=this->payloads()){error="Root collecting payload does not belong to live frames";return false;}
    return actual(error);
  }
  std::vector<Payload> payloads()const {
    std::vector<Payload> result;if(usb_)result.push_back(usb_->payload());if(wd_)result.push_back(wd_->payload());return result;
  }
};
}

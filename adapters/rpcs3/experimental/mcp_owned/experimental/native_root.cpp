// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_root.h"
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
#include "native_class_collection.h"
#endif
#include "native_observe.h"
#include "native_lifecycle.h"
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
#include "native_nousb_publication.h"
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
#include "native_nowd_publication.h"
#endif
#ifdef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
#include "native_mcp_input.h"
#include "mcp_publication.h"
#endif
#ifdef EMUCAP_RPCS3_SYSIO_CONTINUATION
#include "sysio_publication.h"
#endif
#include "admission_observer.h"
#include "emucap_rpcs3_fxo_admission.h"
#include "emucap_rpcs3_observation_guard.h"
#include "emucap_producer.h"
#include "Emu/RSX/RSXThread.h"
#include <algorithm>
#include <map>
#include <filesystem>

namespace emucap_rpcs3::native_root {
#if defined(EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1) && !defined(EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1)
struct NoUSBUnavailable {
  bool bound(const Status&,std::string&){return false;}
  template<class Callback>bool check(Callback,const Status&,std::string&){return false;}
};
#endif
static bool capture_impl(uint64_t generation,const std::function<bool()>& frozen,
             const observe::Partial& captured,Status& output,std::string& error,
             const NativeIdentityCut* cut,native_lifecycle::NativeRawFrame* raw_frame,
             fxo_admission::ClassContext* context) {
  output={};
  if(!generation||!captured.capture_complete||!captured.capture_serial||
     captured.capture_generation!=generation) {
    error="Native Root capture provenance is incomplete or belongs to another generation";
    return false;
  }
  if(cut&&!captured.exact_identity_complete) {
    error="exact diagnostic capture provenance incomplete for retained cut";return false;
  }
  if(captured.exact_identity_complete&&(!cut||!validate_exact_origin(generation,captured,*cut,error))) {
    if(!cut)error="exact identity receipts require their current retained capture cut";
    return false;
  }
  // EMUCAP_ROOT_RETAINED_BEGIN
  const bool expected_exact=captured.exact_identity_complete;
  const auto expected_generation=captured.capture_generation;
  const auto expected_serial=captured.capture_serial;
  const auto expected_origin=captured.identity_origin;
  const auto expected_lifecycle=captured.lifecycle;
  const auto same_capture=[&] {
    const auto& origin=captured.identity_origin;
    if(!captured.capture_complete||captured.capture_generation!=expected_generation||
       expected_generation!=generation||captured.capture_serial!=expected_serial||
       captured.exact_identity_complete!=expected_exact||
       origin.generation!=expected_origin.generation||origin.serial!=expected_origin.serial||
       origin.reader!=expected_origin.reader||origin.idm_lock!=expected_origin.idm_lock||
       captured.lifecycle!=expected_lifecycle) {
      error="Native Root capture provenance changed during callback";return false;
    }
    if(expected_exact&&(!cut||!validate_exact_origin(generation,captured,*cut,error)))return false;
    if(raw_frame&&(!cut||!raw_frame->bound(*cut,captured,error)))return false;
    return true;
  };
  const auto retained=[&] {
    if(!same_capture())return false;
    bool accepted=false;
#if defined(__cpp_exceptions)
    try {
#endif
      if(frozen)accepted=frozen();
#if defined(__cpp_exceptions)
    }catch(...) {
      (void)same_capture();error="Native Root retained callback threw";return false;
    }
#endif
    const bool still_retained=same_capture();
    if(!accepted&&still_retained)error="Native Root retained callback rejected";
    return accepted&&still_retained&&(!raw_frame||raw_frame->check(error));
  };
  // EMUCAP_ROOT_RETAINED_END
  observation_guard::Guard<&::rsx::get_current_renderer> guard(generation,retained);
  if(!guard.check(error))return false;
  Status result;result.generation=captured.capture_generation;
  result.capture_serial=captured.capture_serial;result.attempted=true;
  std::vector<admission_observer::Proof> proofs;
  std::map<std::string,uint64_t> typed;
  auto measured=[&](const auto& statuses) {
    for(const auto& status:statuses) {
      // These are successful individual typed helper calls performed by the
      // current inventory capture, never a reconstructed aggregate hash/count.
      if(status.status!="captured"||!status.words)continue;
      // These two classes have ONLY the live Frames contextual producer. A
      // count/status/receipt cannot impersonate either typed class projection.
      if(status.family=="named_thread<usb_handler_thread>"||status.family=="named_thread<watchdog_t>")return false;
      if(!typed.emplace(status.family,status.words).second)return false;
      proofs.push_back({status.family,captured.capture_generation,status.words,true});
    }
    return true;
  };
  if(!measured(captured.own_fields_status)||!measured(captured.service_status)) {
    error="duplicate or untrusted actual typed Root capture receipt";return false;
  }
  if(captured.lifecycle) {
    const lifecycle_state::Origin expected{captured.identity_origin.generation,
      captured.identity_origin.serial,captured.identity_origin.reader,captured.identity_origin.idm_lock};
    if(!cut||!captured.exact_identity_complete||captured.lifecycle->origin!=expected||
       captured.lifecycle->families.size()!=3) {
      error="individual lifecycle producer origin/completeness unavailable";return false;
    }
    std::array<bool,3> seen{};
    for(const auto& family:captured.lifecycle->families) {
      const auto kind=static_cast<uint32_t>(family.family);
      if(kind<1||kind>3||seen[kind-1]||family.origin!=expected||!family.presence_known) {
        error="stale/foreign/duplicate individual lifecycle receipt";return false;
      }
      seen[kind-1]=true;
      if(family.family==lifecycle_state::Family::raw_spu_cleanup&&
         family.outcome!=lifecycle_state::Outcome::unsupported) {
        if(!raw_frame||!raw_frame->raw().engaged()||!raw_frame->check(error)||family.words.size()!=7) {
          error="Raw lifecycle receipt lacks the local retained class mutex/six globals";return false;
        }
        for(size_t i=1;i<7;++i) {
          const auto key=i==1?std::string("g_raw_spu_ctr"):"g_raw_spu_id."+std::to_string(i-2);
          if(family.words[i].first!=key||family.words[i].second!=0) {
            error="Raw lifecycle globals differ from the supported exact zero class";return false;
          }
        }
      }
      if(family.outcome==lifecycle_state::Outcome::captured) {
        const auto name=std::string(lifecycle_state::family_name(family.family));
        if(!family.present||family.words.empty()||!typed.emplace(name,family.words.size()).second) {
          error="invalid individual initialized lifecycle receipt";return false;
        }
        proofs.push_back({name,captured.capture_generation,family.words.size(),true});
      } else if(family.outcome==lifecycle_state::Outcome::absent) {
        if(family.present||family.words.empty()) {
          error="invalid individual lifecycle absence";return false;
        }
      } else if(!family.words.empty()) {
        error="unsupported lifecycle family cannot publish typed words";return false;
      }
    }
    result.lifecycle_status=captured.lifecycle->families;
  }
  std::map<uint64_t,const observe::Partial::ExactIdentity*> exact;
  if(captured.exact_identity_complete) {
    for(const auto& identity:captured.exact_identities) {
      if(identity.raw_index>=captured.raw_fxo_types.size()||
         captured.raw_fxo_types[identity.raw_index]!="logged_t"||
         !identity.size||!identity.alignment||
         fxo_admission::classify(identity.family).kind!=fxo_admission::Kind::typed_diagnostic||
         !exact.emplace(identity.raw_index,&identity).second||
         !typed.emplace(identity.family,3).second) {
        error="duplicate or contradictory exact diagnostic Root receipt";return false;
      }
      proofs.push_back({identity.family,captured.capture_generation,3,true});
    }
    result.exact_identity_diagnostics=true;
  }
  result.typed_count=proofs.size();
  const auto& raw=captured.raw_fxo_types.empty()?captured.fxo_types:captured.raw_fxo_types;
  auto sorted_raw=raw;std::sort(sorted_raw.begin(),sorted_raw.end());
  if(sorted_raw!=captured.fxo_types) {
    error="raw FXO census changed names/cardinality during identity recognition";return false;
  }
  result.raw_count=raw.size();
  for(size_t index=0;index<raw.size();++index) {
    const auto found_identity=exact.find(index);
    const std::string name=found_identity==exact.end()?raw[index]:found_identity->second->family; // owned across contextual verifier callbacks
    if(captured.exact_identity_complete&&raw[index]=="logged_t"&&found_identity==exact.end()) {
      error="raw diagnostic FXO entry has no exact identity";return false;
    }
    auto rule=fxo_admission::classify(name);
    uint64_t contextual_words=0;
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
    if(context&&!fxo_admission::classify(name,*context,generation,captured.capture_serial,
        rule,contextual_words,error))return false;
#else
    (void)context;
#endif
    Family row;row.name=name;row.raw_name=raw[index];row.raw_index=index;
    row.generation=captured.capture_generation;
    const auto found=typed.find(name);
    if(found!=typed.end()){row.typed_capture=true;row.words=found->second;}
    if(contextual_words) {
      if(found!=typed.end()){error="duplicate contextual class projection";return false;}
      row.typed_capture=true;row.canonical_eligible=true;row.words=contextual_words;
      ++result.typed_count;
    }
    switch(rule.kind) {
    case fxo_admission::Kind::projected:
      row.category="projected";
      if(!row.typed_capture)row.reason="eligible family lacks a wired individual typed capture receipt";
      break;
    case fxo_admission::Kind::host_diagnostic:row.category="host_diagnostic";break;
    case fxo_admission::Kind::typed_diagnostic:
      row.category="typed_diagnostic";
      if(!row.typed_capture)row.reason="exact native descriptor receipt not wired";
      break;
    case fxo_admission::Kind::guest_state:
      row.category="guest_state";row.reason="guest state lacks reviewed complete projection";break;
    case fxo_admission::Kind::unreviewed:
      row.category="unreviewed";row.reason="initialized family remains unreviewed";break;
    default:
      row.category="unknown";
      row.reason=name=="logged_t"?"raw diagnostic identity must be recognized by exact descriptor":"outside reviewed Native census";
    }
    result.families.push_back(std::move(row));
  }
  result.missing_contracts={
    "global Native Root writer exclusion is not established by CPU/HLE/RSX pause",
    "complete FXO lifecycle emitter/alias/callback coverage remains uncertified",
    "strict admission global cut/provider wiring remains unavailable",
    "kernel and device witnesses remain incomplete; partial digests cannot substitute"
  };
  // Actual coordinator/generation are supplied, but no invented lease bits.
  // In particular the family-specific observer holds do not close Native pad,
  // USB, Vulkan auxiliary producers, or global FXO lifecycle writers.
  admission_observer::Guard requested;
  requested.coordinator=emucap_rpcs3_pause_coordinator();
  requested.generation=generation;
  requested.verify_retained=[](uint64_t,std::string& why) {
    why="Native Root global writer/FXO lifetime contract remains unknown";return false;
  };
  admission_observer::Result strict;
  std::string admission_error;
  result.admitted=admission_observer::capture(requested,proofs,strict,admission_error);
  result.admission_error=std::move(admission_error);
  if(result.admitted) {
    error="Native Root unexpectedly admitted without its global contracts";return false;
  }
  if(!guard.check(error))return false;
  output=std::move(result);error.clear();return true;
}
bool capture(uint64_t generation,const std::function<bool()>& frozen,
    const observe::Partial& captured,Status& output,std::string& error,
    const NativeIdentityCut* cut,native_lifecycle::NativeRawFrame* raw_frame) {
  return capture_impl(generation,frozen,captured,output,error,cut,raw_frame,nullptr);
}
static bool write_trace_impl(native_class_collection::Frames* collected,const Status& status,uint64_t tick,uint64_t actor,uint64_t sequence,
                 const std::string& path,std::string& error,native_lifecycle::NativeRawFrame* raw_frame
#if defined(EMUCAP_RPCS3_SYSIO_CONTINUATION) || defined(EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1)
                 ,sysio_native::Publication* sysio
#endif
#ifdef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
                 ,native_mcp_input::CaptureRead* input
                 ,const std::function<bool(std::string&)>& physical
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
                 ,private_nousb::Publication* nousb
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
                 ,nowd_publication::Companion* nowd
#endif
) {
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
  if(!collected&&private_nousb::guest_unavailable_v1()!=bool(nousb)){
    error="NoUSB Root publication lost its actual mode/class companion";return false;
  }
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
  if(!collected&&private_watchdog::guest_unavailable_v1()!=bool(nowd)){
    error="NoWD Root publication lost its actual mode/class companion";return false;
  }
#ifndef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
  NoUSBUnavailable* usb_companion=nullptr;
#else
  auto* usb_companion=nousb;
#endif
#endif
#ifdef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
  if(native_mcp_input::requested()&&!input){error="MCP Root publication lost its retained input companion";return false;}
  using InputHold=InputPublication<native_mcp_input::CaptureRead,mcp::Observation>;
  std::optional<InputHold> input_publication;
  if(input){input_publication.emplace(*input,physical);if(!input_publication->acquire(error))return false;}
#ifndef EMUCAP_RPCS3_SYSIO_CONTINUATION
  struct NoSysio {
    bool bound(const Status&,std::string&){return true;}
    bool check(std::string& why,native_lifecycle::NativeRawFrame* raw){return !raw||raw->check(why);}
  };
  if(sysio){error="SysIO companion implementation is not compiled";return false;}
  NoSysio* actual_sysio=nullptr;
#else
  auto* actual_sysio=sysio;
#endif
  const auto diagnostic_held=[&](std::string& why){
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
    return retain_device_diagnostic_publication(status,raw_frame,actual_sysio,
      input_publication?&*input_publication:nullptr,usb_companion,nowd,why);
#elif defined(EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1)
    return retain_nousb_diagnostic_publication(status,raw_frame,actual_sysio,
      input_publication?&*input_publication:nullptr,nousb,why);
#else
    return retain_diagnostic_publication(status,raw_frame,actual_sysio,
      input_publication?&*input_publication:nullptr,why);
#endif
  };
#elif defined(EMUCAP_RPCS3_SYSIO_CONTINUATION)
  const auto diagnostic_held=[&](std::string& why){
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
    return retain_device_diagnostic_publication(status,raw_frame,sysio,usb_companion,nowd,why);
#elif defined(EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1)
    return retain_nousb_diagnostic_publication(status,raw_frame,sysio,nousb,why);
#else
    return retain_diagnostic_publication(status,raw_frame,sysio,why);
#endif
  };
#else
#if defined(EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1) || defined(EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1)
  struct NoSysio {
    bool bound(const Status&,std::string&){return false;}
    bool check(std::string&,native_lifecycle::NativeRawFrame*){return false;}
  };
  const auto diagnostic_held=[&](std::string& why){
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
    return retain_device_diagnostic_publication(status,raw_frame,static_cast<NoSysio*>(nullptr),usb_companion,nowd,why);
#else
    return retain_nousb_diagnostic_publication(status,raw_frame,static_cast<NoSysio*>(nullptr),nousb,why);
#endif
  };
#else
  const auto diagnostic_held=[&](std::string& why){
    bool has_raw=false;
    for(const auto& family:status.lifecycle_status)if(family.family==lifecycle_state::Family::raw_spu_cleanup&&
        family.outcome!=lifecycle_state::Outcome::unsupported)has_raw=true;
    if(has_raw&&(!raw_frame||!raw_frame->raw().engaged())){why="Raw Root publication lost its class hold";return false;}
    if(!raw_frame)return true;
    const auto origin=raw_frame->origin();
    const auto& lifecycle=raw_frame->lifecycle();
    if(origin.generation!=status.generation||origin.serial!=status.capture_serial||
       (lifecycle?lifecycle->families!=status.lifecycle_status:!status.lifecycle_status.empty())) {
      why="Raw Root publication is foreign or changed";return false;
    }
    return raw_frame->check(why);
  };
#endif
#endif
  const auto held=[&](std::string& why){
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
    if(collected) {
      auto* context=collected->policy(why);
      if(!context||!context->rows(status,why))return false;
      if(!collected->selected(why)||!collected->bound(status.generation,status.capture_serial,status.collected_payloads,why))return false;
      const bool accepted=collected->check([&]{return diagnostic_held(why);},why);
      const bool retained=collected->bound(status.generation,status.capture_serial,status.collected_payloads,why);
      return accepted&&retained&&context->rows(status,why);
    }
#else
    (void)collected;
#endif
    if(!status.collected_payloads.empty()){why="Root collecting payload requires live frames";return false;}
    for(const auto& row:status.families)if(row.canonical_eligible||
        ((row.name=="named_thread<usb_handler_thread>"||row.name=="named_thread<watchdog_t>")&&row.typed_capture)) {
      why="Root contextual typed row requires live frames";return false;
    }
    return diagnostic_held(why);
  };
  return publish_retained(held,[&]{
  using emucap_producer::Json;
  Json root=Json::object();root.set("schema",Json(1));
  root.set("generation",Json(static_cast<unsigned long long>(status.generation)));
  root.set("capture_serial",Json(static_cast<unsigned long long>(status.capture_serial)));
  root.set("provenance_is_metadata_only",Json(true));
  root.set("tick",Json(static_cast<unsigned long long>(tick)));
  root.set("actor",Json(static_cast<unsigned long long>(actor)));
  root.set("sequence",Json(static_cast<unsigned long long>(sequence)));
  root.set("attempted",Json(status.attempted));root.set("admitted",Json(status.admitted));
  root.set("raw_count",Json(static_cast<unsigned long long>(status.raw_count)));
  root.set("typed_count",Json(static_cast<unsigned long long>(status.typed_count)));
  root.set("raw_metadata_only",Json(true));root.set("canonical_admission_census",Json(false));
  root.set("exact_identity_diagnostics",Json(status.exact_identity_diagnostics));
  Json lifecycle=Json::array();
  for(const auto& family:status.lifecycle_status) {
    Json row=Json::object();row.set("family",Json(std::string(lifecycle_state::family_name(family.family))));
    row.set("status",Json(family.outcome==lifecycle_state::Outcome::captured?"captured":
                         family.outcome==lifecycle_state::Outcome::absent?"absent":"unsupported"));
    row.set("presence_known",Json(family.presence_known));row.set("present",Json(family.present));
    row.set("generation",Json(static_cast<unsigned long long>(family.origin.generation)));
    row.set("capture_serial",Json(static_cast<unsigned long long>(family.origin.serial)));
    row.set("words",Json(static_cast<unsigned long long>(family.words.size())));
    Json values=Json::array();
    for(const auto& word:family.words) {
      Json item=Json::object();item.set("key",Json(word.first));
      item.set("value",Json(static_cast<unsigned long long>(word.second)));values.push(std::move(item));
    }
    row.set("values",values);
    row.set("reason",Json(family.reason));lifecycle.push(std::move(row));
  }
  root.set("lifecycle_status",lifecycle);
  root.set("missing_contracts",Json::strings(status.missing_contracts));
  root.set("verified_provenance_negatives",Json::strings(status.verified_provenance_negatives));
  root.set("admission_error",Json(status.admission_error));
  Json families=Json::array();
  for(const auto& family:status.families) {
    Json row=Json::object();row.set("family",Json(family.name));row.set("category",Json(family.category));
    row.set("raw_family",Json(family.raw_name));
    row.set("raw_index",Json(static_cast<unsigned long long>(family.raw_index)));
    row.set("reason",Json(family.reason));row.set("generation",Json(static_cast<unsigned long long>(family.generation)));
    row.set("words",Json(static_cast<unsigned long long>(family.words)));row.set("typed_capture",Json(family.typed_capture));
    row.set("canonical_eligible",Json(family.canonical_eligible));
    families.push(std::move(row));
  }
  root.set("families",families);
  Json collected_values=Json::array();
  for(const auto& payload:status.collected_payloads) {
    Json row=Json::object();row.set("family",Json(payload.family));
    const auto family=std::find_if(status.families.begin(),status.families.end(),[&](const auto& f){return f.name==payload.family;});
    const bool eligible=family!=status.families.end()&&family->canonical_eligible;
    row.set("canonical_eligible",Json(eligible));
    row.set("alias_closure",Json(eligible?"retained_class_registry":"pending_parent_proof"));
    auto words=Json::array();
    for(const auto& word:payload.words) {
      auto item=Json::object();item.set("key",Json(word.first));
      item.set("value",Json(static_cast<unsigned long long>(word.second)));words.push(std::move(item));
    }
    row.set("values",words);collected_values.push(std::move(row));
  }
  if(!status.collected_payloads.empty())root.set("collecting_class_payloads",collected_values);
#ifdef EMUCAP_RPCS3_SYSIO_CONTINUATION
  if(sysio)root.set("sysio_continuation",sysio->json());
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
  if(nousb)root.set("NoUSBSnapshot",nousb->json());
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
  if(nowd)root.set("NoWDSnapshot",nowd->json());
#endif
  const auto text=root.dump()+"\n";
  return std::vector<uint8_t>(text.begin(),text.end());
  },[&](const auto& bytes,std::string& why){
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(),ec);
    if(ec){why="cannot create Native Root diagnostic directory: "+ec.message();return false;}
    return emucap_producer::write_file_atomic(path,bytes,why);
  },error);
}
bool write_trace(const Status& status,uint64_t tick,uint64_t actor,uint64_t sequence,
                 const std::string& path,std::string& error,native_lifecycle::NativeRawFrame* raw_frame
#if defined(EMUCAP_RPCS3_SYSIO_CONTINUATION) || defined(EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1)
                 ,sysio_native::Publication* sysio
#endif
#ifdef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
                 ,native_mcp_input::CaptureRead* input
                 ,const std::function<bool(std::string&)>& physical
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
                 ,private_nousb::Publication* nousb
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
                 ,nowd_publication::Companion* nowd
#endif
) {
  return write_trace_impl(nullptr,status,tick,actor,sequence,path,error,raw_frame
#if defined(EMUCAP_RPCS3_SYSIO_CONTINUATION) || defined(EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1)
    ,sysio
#endif
#ifdef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
    ,input,physical
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
    ,nousb
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
    ,nowd
#endif
);
}
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
bool capture_collected(uint64_t generation,const std::function<bool()>& frozen,const observe::Partial& source,
    Status& output,std::string& error,native_class_collection::Frames& collected,const NativeIdentityCut* cut,
    native_lifecycle::NativeRawFrame* raw) {
  output={};
  if(!collected.selected(error)||!cut||!collected.bound(*cut,source,error))return false;
  auto* context=collected.policy(*cut,source,error);
  if(!context)return false;
  // Root can only consume the payload with its SAME live producer frame.
  const auto retained=[&]{return collected.check([&]{return frozen&&frozen();},error);};
  Status candidate;
  if(!capture_impl(generation,retained,source,candidate,error,cut,raw,context))return false;
  if(!collected.check([&]{return true;},error)||!collected.bound(*cut,source,error))return false;
  candidate.collected_payloads=collected.payloads();
  if(!collected.bound(candidate.generation,candidate.capture_serial,candidate.collected_payloads,error))return false;
  if(!context->rows(candidate,error))return false;
  output=std::move(candidate);return true;
}
bool write_trace_collected(native_class_collection::Frames& collected,const Status& status,uint64_t tick,uint64_t actor,uint64_t sequence,
                 const std::string& path,std::string& error,native_lifecycle::NativeRawFrame* raw_frame
#if defined(EMUCAP_RPCS3_SYSIO_CONTINUATION) || defined(EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1)
                 ,sysio_native::Publication* sysio
#endif
#ifdef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
                 ,native_mcp_input::CaptureRead* input
                 ,const std::function<bool(std::string&)>& physical
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
                 ,private_nousb::Publication* nousb
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
                 ,nowd_publication::Companion* nowd
#endif
) {
  return write_trace_impl(&collected,status,tick,actor,sequence,path,error,raw_frame
#if defined(EMUCAP_RPCS3_SYSIO_CONTINUATION) || defined(EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1)
    ,sysio
#endif
#ifdef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
    ,input,physical
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
    ,nousb
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
    ,nowd
#endif
);
}
#endif
bool test_provenance_rejections(uint64_t generation,const std::function<bool()>& frozen,
    const observe::Partial& current,std::vector<std::string>& verified,std::string& error) {
  verified.clear();
  for(unsigned test=0;test<3;++test) {
    observe::Partial probe;
    probe.capture_generation=current.capture_generation;
    probe.capture_serial=current.capture_serial;probe.capture_complete=true;
    probe.fxo_types=current.fxo_types;
    probe.own_fields_status=current.own_fields_status;probe.service_status=current.service_status;
    if(test==0)probe.capture_generation=generation==1?2:generation-1;
    if(test==1)probe.capture_serial=0;
    if(test==2)probe.capture_complete=false;
    Status rejected;rejected.admitted=true;rejected.families.push_back({});
    std::string why;
    if(capture(generation,frozen,probe,rejected,why)||rejected.admitted||!rejected.families.empty()||
       why.find("capture provenance")==std::string::npos) {
      error="Native Root provenance negative did not reject atomically";return false;
    }
    verified.push_back(test==0?"stale_generation":test==1?"zero_serial":"incomplete_capture");
  }
  error.clear();return true;
}
}

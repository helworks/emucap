// Read-only observations at a caller-owned CPU/timer/VBlank/RSX frozen boundary.
// Unsupported kernel/device coverage is explicit; no upstream serializer is used.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_observe.h"
#include "native_mcp_input.h"
#include "native_root.h"
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
#include "native_class_collection.h"
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
#include "native_nousb_publication.h"
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
#include "native_nowd_publication.h"
#endif
#ifdef EMUCAP_RPCS3_SYSIO_CONTINUATION
#include "sysio_publication.h"
#endif
#include "native_lifecycle.h"
#include "native_fxo_lifetime.h"
#include "native_scheduler.h"
#include "native_resources.h"
#include "native_lv2.h"
#include "native_vm.h"
#include "native_ppu.h"
#include "native_prx.h"
#include "native_ipc.h"
#include "native_audio.h"
#include "native_timers.h"
#include "emucap_rpcs3_observation_guard.h"
#ifdef EMUCAP_RPCS3_STATIC_PROFILE
#include "native_runtime.h"
#include "native_profile.h"
#endif
#ifdef EMUCAP_RPCS3_OWN_FIELDS
#include "native_services.h"
#include "native_own_fields.h"
#endif
#include "emucap_rpcs3_vm_globals.h"
#include "emucap_rpcs3_sysutil.h"
#include "emucap_rpcs3_npdrm_keys.h"
#include "emucap_rpcs3_pagefault.h"
#include "emucap_rpcs3_bgm_state.h"
#include "emucap_rpcs3_spu_group_state.h"
#include "Emu/Cell/lv2/sys_mmapper.h"
#include "Crypto/unedat.h"
#include "Emu/Cell/lv2/sys_memory.h"
#include "emucap_rpcs3_foreign_idm.h"
#include "emucap_producer.h"
#include "Emu/emucap/emucap_rpcs3_cpu.h"
#include "Emu/emucap/emucap_rpcs3_memory.h"
#include "Emu/emucap/emucap_rpcs3_kernel.h"
#include "Emu/emucap/emucap_rpcs3_rsx.h"
#include "emucap_rpcs3_device.h"
#include "Emu/IdManager.h"
#include "Emu/Memory/vm.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/lv2/sys_mutex.h"
#include "Emu/Cell/lv2/sys_cond.h"
#include "Emu/Cell/lv2/sys_event_flag.h"
#include "Emu/Cell/lv2/sys_rwlock.h"
#include "Emu/Cell/lv2/sys_lwmutex.h"
#include "Emu/Cell/lv2/sys_lwcond.h"
#include "Emu/Cell/lv2/sys_semaphore.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/lv2/sys_timer.h"
#include "Emu/RSX/rsx_methods.h"
#include "Emu/RSX/RSXThread.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <fstream>
#include <cstdio>
#include <atomic>

namespace emucap_rpcs3::observe {
namespace {
struct Hash {
  uint64_t value = 14695981039346656037ull;
  void byte(uint8_t b) { value ^= b; value *= 1099511628211ull; }
  void word(uint64_t n) { for (unsigned i = 0; i < 8; ++i) byte(static_cast<uint8_t>(n >> (i * 8))); }
  void text(const std::string& s) { word(s.size()); for (auto c : s) byte(static_cast<uint8_t>(c)); }
};
}
bool enabled() {
  const char* text = std::getenv("EMUCAP_RPCS3_NATIVE_OBSERVE");
  return native_scheduler::enabled() && text && std::strcmp(text, "1") == 0;
}
bool write_trace(const Partial& state, uint64_t tick, uint64_t actor, uint64_t sequence,
                 const std::string& path, std::string& error) {
  using emucap_producer::Json;
  Json metadata = Json::object();
  metadata.set("tick", Json(static_cast<unsigned long long>(tick)));
  metadata.set("actor", Json(static_cast<unsigned long long>(actor)));
  metadata.set("sequence", Json(static_cast<unsigned long long>(sequence)));
  metadata.set("error", Json(state.coverage_error));
  metadata.set("fxo_types", Json::strings(state.fxo_types));
  metadata.set("id_map_types", Json::strings(state.id_map_types));
  metadata.set("own_fields_attempted",Json(state.own_fields_attempted));
  metadata.set("own_fields_complete",Json(state.own_fields_complete));
  auto statuses=[](const auto& values){
    Json array=Json::array();
    for(const auto& value:values){Json row=Json::object();row.set("family",Json(value.family));
      row.set("status",Json(value.status));row.set("reason",Json(value.reason));
      row.set("words",Json(static_cast<unsigned long long>(value.words)));array.push(std::move(row));}
    return array;
  };
  metadata.set("own_fields_status",statuses(state.own_fields_status));
  metadata.set("service_status",statuses(state.service_status));
  Json lifecycle=Json::array();
  if(state.lifecycle)for(const auto& value:state.lifecycle->families) {
    Json row=Json::object();row.set("family",Json(std::string(lifecycle_state::family_name(value.family))));
    row.set("status",Json(value.outcome==lifecycle_state::Outcome::captured?"captured":
                         value.outcome==lifecycle_state::Outcome::absent?"absent":"unsupported"));
    row.set("presence_known",Json(value.presence_known));row.set("present",Json(value.present));
    row.set("generation",Json(static_cast<unsigned long long>(value.origin.generation)));
    row.set("capture_serial",Json(static_cast<unsigned long long>(value.origin.serial)));
    row.set("words",Json(static_cast<unsigned long long>(value.words.size())));
    Json values=Json::array();
    for(const auto& word:value.words) {
      Json item=Json::object();item.set("key",Json(word.first));
      item.set("value",Json(static_cast<unsigned long long>(word.second)));values.push(std::move(item));
    }
    row.set("values",values);
    row.set("reason",Json(value.reason));lifecycle.push(std::move(row));
  }
  metadata.set("lifecycle_status",lifecycle);
  std::string header = metadata.dump();
  header.pop_back();
  const std::string temporary = path + ".tmp";
  std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
  if (!stream) { error = "cannot open native semantic trace"; return false; }
  stream << header << ",\"words\":[";
  bool first = true;
  for (const auto& word : state.semantic_trace) {
    Json row = Json::object(); row.set("key", Json(word.first));
    row.set("value", Json(static_cast<unsigned long long>(word.second)));
    if (!first) stream << ',';
    first = false;
    stream << row.dump();
  }
  stream << "]}";
  stream.close();
  if (!stream || std::rename(temporary.c_str(), path.c_str()) != 0) {
    error = "cannot publish complete native semantic trace"; return false;
  }
  error.clear(); return true;
}
bool capture_ram_cpu_inventory(const std::function<bool()>& original_frozen,uint64_t generation,Partial& output,
    std::string& error,const mcp::ReadBorrow* input_borrow,mcp::Observation* input_observation) {
  if(input_observation)*input_observation={};
  native_mcp_input::CaptureRead input_read;
  if(!input_read.begin(generation,input_borrow,error))return false;
  // Must precede even the Guard/get_renderer access. The local token is first
  // constructed and last destroyed, after all Native references/locks and IO.
  native_fxo_lifetime::Reader fxo_reader;
  const bool enrolled_lifetime=native_fxo_lifetime::enabled();
  if(enrolled_lifetime&&!native_fxo_lifetime::try_read(fxo_reader,error))return false;
  const auto retained=[&]{
    if(enrolled_lifetime&&!fxo_reader.valid())return false;
    bool allowed=false;
#if defined(__cpp_exceptions)
    try {
#endif
      allowed=original_frozen();
#if defined(__cpp_exceptions)
    } catch(...) {
      if(enrolled_lifetime)(void)fxo_reader.valid();
      throw;
    }
#endif
    const bool still_retained=!enrolled_lifetime||fxo_reader.valid();
    return allowed&&still_retained;
  };
  observation_guard::Guard<&::rsx::get_current_renderer> guard(generation,retained);
  const auto frozen=[&]{return input_read.check([&]{return guard.check(error);},error);};
  if (!frozen()) return false;
  Partial result;
  static std::atomic<uint64_t> capture_serial{0};
  result.capture_generation=generation;
  result.capture_serial=++capture_serial;
  if(!result.capture_serial){error="native observation serial overflow";return false;}
  // Native reader_lock cannot be unlocked/moved by this frame. It precedes
  // both the claimed census and provider calls, and outlives Root publication.
  reader_lock lifetimes(id_manager::g_mutex);
  std::optional<native_root::NativeIdentityCut> identity_cut;
#ifdef EMUCAP_RPCS3_RAW_SPU_LEASE
  // Nonmovable owner-local class lease: destroyed BEFORE cut/IDM/FXO Reader.
  std::optional<native_lifecycle::NativeRawFrame> raw_frame;
#endif
  if(enrolled_lifetime) {
    identity_cut.emplace(generation,result.capture_serial,fxo_reader,lifetimes);
    result.identity_origin=identity_cut->origin();
  } else result.exact_identity_error="exact identities require a local enrolled FXO Reader";
  std::vector<diagnostic_identity::Entry> diagnostic_entries;
  std::vector<uint64_t> diagnostic_indices;
  // Diagnostic inventory only: no unknown FXO object is dereferenced, serialized
  // or treated as covered. Every emitted name comes from static native typeinfo.
  if (g_fxo->is_init()) {
    for (const auto& entry : *g_fxo) {
      const std::string name(entry.first.name);
      const auto raw_index=result.raw_fxo_types.size();
      result.raw_fxo_types.push_back(name);
      result.fxo_types.push_back(name);
      if(name=="logged_t") {
        diagnostic_entries.push_back({entry.first.name,&entry.first,entry.first.destroy,entry.second});
        diagnostic_indices.push_back(raw_index);
      }
      if (name.find("id_manager::id_map<") != std::string::npos) result.id_map_types.push_back(name);
    }
    std::sort(result.fxo_types.begin(), result.fxo_types.end());
    std::sort(result.id_map_types.begin(), result.id_map_types.end());
  }
  if(identity_cut) {
    diagnostic_identity::Identification identified;
    if(!native_root::identify_at_cut(diagnostic_entries,*identity_cut,result.identity_origin,
                                    frozen,identified,error))return false;
    if(identified.entry_families.size()!=diagnostic_indices.size()) {
      error="exact identity provider changed raw entry cardinality";return false;
    }
    for(size_t i=0;i<diagnostic_indices.size();++i) {
      const auto& family=identified.entry_families[i];
      const auto receipt=std::find_if(identified.receipts.begin(),identified.receipts.end(),
                                    [&](const auto& r){return r.family==family&&r.present;});
      if(receipt==identified.receipts.end()) {
        error="exact initialized identity has no present receipt";return false;
      }
      result.exact_identities.push_back({diagnostic_indices[i],receipt->size,receipt->alignment,family});
    }
    result.exact_identity_complete=true;
  }
  // Freeze collecting + exact identity before projection callbacks. bind checks
  // thread/lease BEFORE touching this borrowed Partial.
  if(!input_read.bind(result,error))return false;
#ifdef EMUCAP_RPCS3_RAW_SPU_LEASE
  if(identity_cut)raw_frame.emplace(*identity_cut,result,frozen,
      [&](std::string& why){return guard.actual(why);});
#endif
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
  // Lifetime: both class frames die before Raw/cut/IDM/Reader, after all IO.
  std::optional<native_class_collection::USBFrame> usb_collecting;
  std::optional<native_class_collection::WDFrame> wd_collecting;
  const auto class_physical=[&](std::string& why){
    if(!identity_cut||!identity_cut->actual(result.identity_origin,why)||!input_read.actual(why))return false;
#ifdef EMUCAP_RPCS3_RAW_SPU_LEASE
    if(raw_frame&&!raw_frame->actual(why))return false;
#endif
    return guard.actual(why);
  };
  if(private_nousb::guest_unavailable_v1()) {
    if(!identity_cut||!identity_cut->actual(result.identity_origin,error))return false;
    usb_collecting.emplace(*identity_cut,result,guard,frozen,class_physical);
    if(!usb_collecting->acquire(error))return false;
  }
  if(private_watchdog::guest_unavailable_v1()) {
    if(!identity_cut||!identity_cut->actual(result.identity_origin,error))return false;
    wd_collecting.emplace(*identity_cut,result,guard,frozen,class_physical);
    if(!wd_collecting->acquire(error))return false;
  }
  native_class_collection::Frames collected(usb_collecting?&*usb_collecting:nullptr,wd_collecting?&*wd_collecting:nullptr);
  if(!collected.selected(error))return false;
#endif
  Hash ram;
  ram.text("rpcs3-full-allocated-vm-v1");
  auto flags = [](uint64_t address) { return vm::get_addr_flags(static_cast<u32>(address)); };
  auto read = [&](uint64_t address, uint8_t* bytes, size_t size) {
    if (!frozen()) return false;
    std::memcpy(bytes, vm::g_sudo_addr + address, size);
    return true;
  };
  auto page = [&](uint64_t address, uint8_t bits, const uint8_t* bytes, size_t size) {
    ram.word(address); ram.byte(bits); ram.word(size);
    for (size_t i = 0; i < size; ++i) ram.byte(bytes[i]);
    ++result.allocated_pages;
    return true;
  };
  if (!emucap_rpcs3_memory::scan_allocated_ram(emucap_rpcs3_memory::kGuestPages, flags, read, page, error)) return false;
  ram.word(result.allocated_pages);
  result.ram = ram.value;

  // One read lock pins every collected native object/reference for this boundary.
  std::vector<cpu::State> cpus;
  kernel::References refs;
  bool refs_ok = true;
  if (g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>()) {
    idm::select<named_thread<ppu_thread>>([&](u32 id, ppu_thread& ppu) {
      cpus.push_back(cpu::capture_ppu(id, ppu));
      refs_ok &= refs.add_ppu(ppu, error);
    }, idm::unlocked);
  }
  if (g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>()) {
    idm::select<named_thread<spu_thread>>([&](u32 id, spu_thread& spu) {
      cpus.push_back(cpu::capture_spu(id, spu));
    }, idm::unlocked);
  }
  if (!refs_ok || !cpu::canonicalize(cpus)) { error = "invalid canonical CPU/reference inventory"; return false; }
  Hash architectural;
  architectural.text("rpcs3-all-architectural-cpus-v1"); architectural.word(cpus.size());
  for (const auto& state : cpus) {
    architectural.word(static_cast<uint64_t>(state.kind)); architectural.word(state.native_id);
    architectural.text(state.cpu_id); architectural.word(state.registers.size());
    for (const auto& word : state.registers) { architectural.text(word.first); architectural.word(word.second); }
  }
  result.cpu = architectural.value;
  result.cpu_count = cpus.size();

  // Inventory the entire shared LV2 ID map, not just the four supported kinds.
  // Other native ID-map families/devices are outside this diagnostic's coverage.
  if (g_fxo->is_init<id_manager::id_map<lv2_obj>>()) {
    std::vector<uint32_t> present, known;
    std::vector<kernel::State> states;
    idm::select<lv2_obj>([&](u32 id, lv2_obj&) { present.push_back(id); }, idm::unlocked);
    idm::select<lv2_obj, lv2_event_queue>([&](u32, lv2_event_queue& queue) { refs_ok &= refs.add_event_queue(queue, error); }, idm::unlocked);
    idm::select<lv2_obj, lv2_lwmutex>([&](u32 id, lv2_lwmutex& mutex) { refs_ok &= refs.add_lwmutex(id, mutex, error); }, idm::unlocked);
    idm::select<lv2_obj, lv2_mutex>([&](u32 id, lv2_mutex& mutex) { refs_ok &= refs.add_mutex(id, mutex, error); }, idm::unlocked);
    auto keep = [&](u32 id, bool ok, kernel::State& state) {
      if (ok) { states.push_back(std::move(state)); known.push_back(id); }
      else if (result.coverage_error.empty()) result.coverage_error = error;
    };
    idm::select<lv2_obj, lv2_mutex>([&](u32 id, lv2_mutex& object) {
      kernel::State state; keep(id, kernel::capture_mutex(id, object, refs, state, error), state);
    }, idm::unlocked);
    idm::select<lv2_obj, lv2_sema>([&](u32 id, lv2_sema& object) {
      kernel::State state; keep(id, kernel::capture_semaphore(id, object, refs, state, error), state);
    }, idm::unlocked);
    idm::select<lv2_obj, lv2_event_queue>([&](u32 id, lv2_event_queue& object) {
      kernel::State state; keep(id, kernel::capture_event_queue(id, object, refs, state, error), state);
    }, idm::unlocked);
    idm::select<lv2_obj, lv2_timer>([&](u32 id, lv2_timer& object) {
      kernel::State state; keep(id, kernel::capture_timer(id, object, refs, state, error), state);
    }, idm::unlocked);
    idm::select<lv2_obj, lv2_lwmutex>([&](u32 id, lv2_lwmutex& object) {
      kernel::State state; keep(id, kernel::capture_lwmutex(id, object, refs, state, error), state);
    }, idm::unlocked);
    idm::select<lv2_obj, lv2_lwcond>([&](u32 id, lv2_lwcond& object) {
      kernel::State state; keep(id, kernel::capture_lwcond(id, object, refs, state, error), state);
    }, idm::unlocked);
    idm::select<lv2_obj, lv2_event_port>([&](u32 id, lv2_event_port& object) {
      kernel::State state; keep(id, kernel::capture_event_port(id, object, refs, state, error), state);
    }, idm::unlocked);
    idm::select<lv2_obj, lv2_event_flag>([&](u32 id, lv2_event_flag& object) {
      kernel::State state; keep(id, kernel::capture_event_flag(id, object, refs, state, error), state);
    }, idm::unlocked);
    idm::select<lv2_obj, lv2_rwlock>([&](u32 id, lv2_rwlock& object) {
      kernel::State state; keep(id, kernel::capture_rwlock(id, object, refs, state, error), state);
    }, idm::unlocked);
    idm::select<lv2_obj, lv2_cond>([&](u32 id, lv2_cond& object) {
      kernel::State state; keep(id, kernel::capture_cond(id, object, refs, state, error), state);
    }, idm::unlocked);
    if (!refs_ok || !kernel::canonicalize(states, error)) { error = "invalid native kernel subset inventory"; return false; }
    result.known_kernel_objects = states.size();
    Hash kernel_words;
    auto trace = [&](const std::string& prefix, const auto& words) {
      for (const auto& word : words) result.semantic_trace.emplace_back(prefix + word.first, word.second);
    };
    kernel_words.text("rpcs3-kernel-subset-and-core-v1"); kernel_words.word(states.size());
    for (const auto& state : states) {
      kernel_words.word(static_cast<uint64_t>(state.kind)); kernel_words.word(state.guest_id);
      kernel_words.word(state.words.size());
      for (const auto& word : state.words) { kernel_words.text(word.first); kernel_words.word(word.second); }
      trace("lv2." + std::to_string(static_cast<uint64_t>(state.kind)) + "." + std::to_string(state.guest_id) + ".", state.words);
    }
    resources::Shared shared;
    if (resources::capture_shared(frozen, shared, error)) {
      kernel_words.word(shared.states.size());
      for (const auto& state : shared.states) {
        kernel_words.word(state.native_type); kernel_words.word(state.guest_id); kernel_words.word(state.words.size());
        for (const auto& word : state.words) { kernel_words.text(word.first); kernel_words.word(word.second); }
        trace("resource." + std::to_string(state.native_type) + "." + std::to_string(state.guest_id) + ".", state.words);
        if (state.native_type == 0x08000000) { known.push_back(state.guest_id); ++result.known_kernel_objects; }
        else ++result.container_count;
      }
      result.shared_backing_bytes = shared.backing_bytes; result.shared_backing_count = shared.backing_count;
    } else {
      kernel_words.word(0); result.coverage_error = error;
    }
    const auto semantic = native_scheduler::semantic_words();
    native_prx::Captured prx_capture;
    if (native_prx::capture(frozen, prx_capture, error)) {
      result.prx_count = prx_capture.modules.size(); kernel_words.word(prx_capture.modules.size());
      for (const auto& state : prx_capture.modules) {
        known.push_back(state.guest_id); ++result.known_kernel_objects;
        kernel_words.word(state.guest_id); kernel_words.word(state.words.size());
        for (const auto& word : state.words) { kernel_words.text(word.first); kernel_words.word(word.second); }
        trace("prx." + std::to_string(state.guest_id) + ".", state.words);
      }
      kernel_words.word(prx_capture.main.has_value());
      result.semantic_trace.emplace_back("main_module.present", prx_capture.main.has_value());
      if (prx_capture.main) {
        result.main_module_words_count = prx_capture.main->words.size();
        kernel_words.word(prx_capture.main->words.size());
        for (const auto& word : prx_capture.main->words) { kernel_words.text(word.first); kernel_words.word(word.second); }
        trace("main_module.", prx_capture.main->words);
      }
      result.linkage_words_count = prx_capture.linkage.words.size();
      kernel_words.word(prx_capture.linkage.words.size());
      for (const auto& word : prx_capture.linkage.words) { kernel_words.text(word.first); kernel_words.word(word.second); }
      trace("linkage.", prx_capture.linkage.words);
    } else {
      kernel_words.word(0);
      if (!result.coverage_error.empty()) result.coverage_error += "; ";
      result.coverage_error += error;
    }
    kernel_words.word(semantic.size());
    for (const auto& word : semantic) { kernel_words.text(word.first); kernel_words.word(word.second); }
    trace("core.", semantic);
    auto append_error = [&](const std::string& text) {
      if (!result.coverage_error.empty()) result.coverage_error += "; ";
      result.coverage_error += text;
    };
    native_lv2::Words native_words;
    result.native_lv2_observed = native_lv2::capture(native_words, error);
    kernel_words.word(result.native_lv2_observed);
    if (result.native_lv2_observed) {
      kernel_words.word(native_words.size());
      for (const auto& word : native_words) { kernel_words.text(word.first); kernel_words.word(word.second); }
      trace("", native_words);
    } else append_error(error);
    native_vm::Words reservation_words;
    foreign_idm::Words foreign_words;
    result.foreign_idm_observed = foreign_idm::capture(foreign_words, error);
    kernel_words.word(result.foreign_idm_observed);
    if (result.foreign_idm_observed) {
      result.foreign_idm_words_count = foreign_words.size(); kernel_words.word(foreign_words.size());
      for (const auto& word : foreign_words) { kernel_words.text(word.first); kernel_words.word(word.second); }
      trace("", foreign_words);
    } else append_error(error);
    native_lv2::Words ipc_words;
    if (native_ipc::capture(ipc_words, error)) {
      result.ipc_words_count = ipc_words.size(); kernel_words.word(ipc_words.size());
      for (const auto& word : ipc_words) { kernel_words.text(word.first); kernel_words.word(word.second); }
      trace("", ipc_words);
    } else { kernel_words.word(0); append_error(error); }
    if (!native_vm::capture_reservations(frozen, reservation_words, error)) return false;
    result.reservation_words_count = reservation_words.size();
    kernel_words.word(reservation_words.size());
    for (const auto& word : reservation_words) { kernel_words.text(word.first); kernel_words.word(word.second); }
    trace("", reservation_words);
    std::vector<ppu_state::State> control_states;
    if (native_ppu::capture(result.native_lv2_observed, control_states, error)) {
      result.ppu_control_count = control_states.size(); kernel_words.word(control_states.size());
      for (const auto& state : control_states) {
        kernel_words.word(state.guest_id); kernel_words.word(state.words.size());
        for (const auto& word : state.words) { kernel_words.text(word.first); kernel_words.word(word.second); }
        trace("ppu_control." + std::to_string(state.guest_id) + ".", state.words);
      }
    } else { kernel_words.word(0); append_error(error); }
    // These host-side tables alter future guest dispatch/allocation/callbacks.
    // They are not inferred from RAM equality or from an empty LV2 inventory.
    auto project_words = [&](const char* prefix, const auto& words) {
      kernel_words.text(prefix); kernel_words.word(words.size());
      for (const auto& word : words) { kernel_words.text(word.first); kernel_words.word(word.second); }
      trace(prefix, words);
    };
    dispatch::Words dispatch_words;
    if (native_ppu::capture_dispatch(frozen, dispatch_words, error)) {
      result.dispatch_words_count = dispatch_words.size(); project_words("ppu_dispatch.", dispatch_words);
    } else append_error(error);
    std::vector<std::pair<std::string, uint64_t>> names_words;
    if (native_prx::capture_names(frozen, names_words, error)) {
      result.prx_names_words_count = names_words.size(); project_words("prx_names.", names_words);
    } else append_error(error);
    std::vector<std::pair<uint32_t, const lv2_memory_container*>> container_refs;
    if (g_fxo->is_init<lv2_memory_container>())
      container_refs.emplace_back(UINT32_MAX, &g_fxo->get<lv2_memory_container>());
    if (g_fxo->is_init<id_manager::id_map<lv2_memory_container>>()) {
      idm::select<lv2_memory_container>([&](u32 id, const lv2_memory_container& container) {
        container_refs.emplace_back(id, &container);
      }, idm::unlocked);
    }
    std::sort(container_refs.begin(), container_refs.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    if(identity_cut) {
      std::vector<lifecycle_state::ContainerRef> lifecycle_refs;
      // This helper accepts actual IDM containers, not the separate global
      // FXO allocator alias UINT32_MAX. Unknown family IDs remain unsupported.
      for(const auto& entry:container_refs)if(entry.first!=UINT32_MAX)
        lifecycle_refs.push_back({entry.second,entry.first});
      lifecycle_state::Individual lifecycle;
      if(!native_lifecycle::capture(*identity_cut,result,frozen,lifecycle_refs,lifecycle,error
#ifdef EMUCAP_RPCS3_RAW_SPU_LEASE
          ,raw_frame?&*raw_frame:nullptr
#endif
          ))return false;
      result.lifecycle=std::move(lifecycle);
    }
    vm_globals::ResolveContainer resolve_container = [&](const lv2_memory_container* pointer) -> std::optional<uint32_t> {
      for (const auto& entry : container_refs) if (entry.second == pointer) return entry.first;
      return std::nullopt;
    };
    vm_globals::State vm_state;
    const vm_globals::FrozenBoundary vm_boundary{generation, true, true};
    if (vm_globals::capture_memory(vm_boundary, resolve_container, vm_state, error)) {
      result.vm_globals_words_count += vm_state.words.size(); project_words("vm_globals.memory.", vm_state.words);
    } else append_error(error);
    if (vm_globals::capture_vm(vm_boundary, vm_state, error)) {
      result.vm_globals_words_count += vm_state.words.size(); project_words("vm_globals.vm.", vm_state.words);
    } else append_error(error);
    sysutil::State sysutil_state;
    if (sysutil::capture({generation, true}, sysutil_state, error)) {
      result.sysutil_words_count = sysutil_state.words.size(); project_words("sysutil.", sysutil_state.words);
    } else append_error(error);
    pagefault::State page_faults;
    std::vector<pagefault::QueueRef> queue_refs;
    std::vector<pagefault::PortRef> port_refs;
    std::vector<std::pair<const cpu_thread*, uint32_t>> cpu_refs;
    if (g_fxo->is_init<id_manager::id_map<lv2_obj>>()) {
      idm::select<lv2_obj, lv2_event_queue>([&](u32 id, lv2_event_queue& queue) { queue_refs.push_back({&queue, id}); }, idm::unlocked);
      idm::select<lv2_obj, lv2_event_port>([&](u32 id, lv2_event_port& port) { port_refs.push_back({&port, id}); }, idm::unlocked);
    }
    if (g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>())
      idm::select<named_thread<ppu_thread>>([&](u32 id, const ppu_thread& cpu) { cpu_refs.emplace_back(&cpu, id); }, idm::unlocked);
    if (g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>())
      idm::select<named_thread<spu_thread>>([&](u32 id, const spu_thread& cpu) { cpu_refs.emplace_back(&cpu, id); }, idm::unlocked);
    const auto* notifications = g_fxo->is_init<page_fault_notification_entries>() ? &g_fxo->get<page_fault_notification_entries>() : nullptr;
    const auto* faults = g_fxo->is_init<page_fault_event_entries>() ? &g_fxo->get<page_fault_event_entries>() : nullptr;
    auto resolve_cpu = [&](const cpu_thread* pointer) -> std::optional<uint32_t> {
      for (const auto& cpu : cpu_refs) if (cpu.first == pointer) return cpu.second;
      return std::nullopt;
    };
    if (pagefault::capture(notifications, faults, queue_refs, port_refs, {generation, true, true, true}, resolve_cpu, page_faults, error)) {
      result.pagefault_words_count = page_faults.words.size(); project_words("pagefault.", page_faults.words);
    } else append_error(error);
    bgm_state::State bgm;
    if (bgm_state::capture({generation, true}, bgm, error)) {
      result.bgm_words_count = bgm.words.size(); project_words("bgm.", bgm.words);
    } else append_error(error);
    spu_group_state::Words spu_scalar;
    if (spu_group_state::capture([&](uint64_t requested) { return requested == generation && frozen(); }, generation, spu_scalar, error)) {
      result.spu_group_words_count = spu_scalar.size(); project_words("spu_group.", spu_scalar);
    } else append_error(error);
    std::vector<std::pair<const lv2_timer*, uint32_t>> timer_refs;
    idm::select<lv2_obj, lv2_timer>([&](u32 id, lv2_timer& timer) {timer_refs.emplace_back(&timer, id);}, idm::unlocked);
    native_timers::Words timer_worker;
    auto resolve_timer = [&](const lv2_timer* pointer) -> std::optional<uint32_t> {
      for (const auto& timer : timer_refs) if (timer.first == pointer) return timer.second;
      return std::nullopt;
    };
    if (native_timers::capture_worker(frozen, resolve_timer, timer_worker, error)) {
      result.timer_worker_words_count = timer_worker.size(); project_words("timer_worker.", timer_worker);
    } else append_error(error);
#ifdef EMUCAP_RPCS3_STATIC_PROFILE
    if(native_profile::requested()) {
      native_runtime::Words runtime;
      if(native_runtime::capture(frozen,generation,runtime,error)) {
        result.runtime_words_count=runtime.size();project_words("runtime.",runtime);
      } else append_error(error);
    }
#endif
#ifdef EMUCAP_RPCS3_OWN_FIELDS
    if(native_profile::requested()) {
      result.own_fields_attempted=true;
      native_own_fields::Lease lease;lease.generation=generation;lease.renderer=::rsx::get_current_renderer();
      lease.verify_leases=[&](uint64_t requested,std::string& reason){
        native_profile::Receipt profile;
        if(requested!=generation||!frozen()||!result.runtime_words_count||!native_profile::read(profile,reason)) {
          if(reason.empty())reason="retained native controller/runtime/IDM/FXO lease unavailable";return false;
        }
        reason.clear();return true;
      };
      lease.get_avconf_manager=native_services::get_avconf;
      // NO USB verifier: no claim that generic actor pause excludes USB/file/
      // device writers. That family has an explicit durable unsupported status.
      native_own_fields::Result own;
      const bool complete=native_own_fields::capture(lease,own,error);
      result.own_fields_complete=complete;
      if(complete!=own.complete())append_error("invalid native own-fields completion contract");
      for(const auto& family:own.families) {
        const auto name=std::string(native_own_fields::family_name(family.family));
        const bool captured=family.status==native_own_fields::Status::captured;
        result.own_fields_status.push_back({name,captured?"captured":"unsupported",family.reason,family.words.size()});
        if(captured) {
          const auto prefix="own_fields."+name+".";
          result.own_fields_words_count+=family.words.size();project_words(prefix.c_str(),family.words);
        }
      }
      native_services::Result services;
      if(native_services::capture(frozen,generation,services,error)) {
        result.service_words_count=services.words.size();project_words("services.",services.words);
        for(const auto& family:services.families)
          result.service_status.push_back({family.family,"captured","",family.words.size()});
      } else append_error(error);
    }
#endif
    npdrm_keys::State private_keys;
    const auto* keys = g_fxo->is_init<loaded_npdrm_keys>() ? &g_fxo->get<loaded_npdrm_keys>() : nullptr;
    if (npdrm_keys::capture(keys, {generation, true}, private_keys, error)) {
      // Private crypto material contributes ALL canonical words to the witness,
      // but never to the diagnostic JSON trace or stderr.
      kernel_words.text("npdrm_keys"); kernel_words.word(private_keys.words.size());
      Hash private_digest; private_digest.text("rpcs3-private-npdrm-v1");
      for (const auto& word : private_keys.words) {
        kernel_words.text(word.first); kernel_words.word(word.second);
        private_digest.text(word.first); private_digest.word(word.second);
      }
      result.npdrm_words_count = private_keys.words.size();
      result.semantic_trace.emplace_back("npdrm_keys.private_words_count", private_keys.words.size());
      result.semantic_trace.emplace_back("npdrm_keys.private_digest", private_digest.value);
    } else append_error(error);
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
    // Schema + ALL actual class fields enter semantic bytes before this seal.
    if(usb_collecting&&!usb_collecting->append(kernel_words,result.semantic_trace,error))return false;
    if(wd_collecting&&!wd_collecting->append(kernel_words,result.semantic_trace,error))return false;
#endif
    result.kernel_subset = kernel_words.value;
    std::sort(present.begin(), present.end()); std::sort(known.begin(), known.end());
    std::set_difference(present.begin(), present.end(), known.begin(), known.end(), std::back_inserter(result.unsupported_lv2_ids));
    const auto& native_map = g_fxo->get<id_manager::id_map<lv2_obj>>();
    for (size_t index = 0; index < native_map.vec_data.size(); ++index) {
      const auto& key = native_map.vec_keys[index];
      if (native_map.vec_data[index].observe()) {
        result.lv2_types.emplace_back(key.value(), key.type());
        if (std::binary_search(result.unsupported_lv2_ids.begin(), result.unsupported_lv2_ids.end(), key.value()))
          result.unsupported_lv2_types.emplace_back(key.value(), key.type());
      }
    }
    if (!result.unsupported_lv2_ids.empty() && result.coverage_error.empty()) result.coverage_error = "unsupported present LV2 object IDs";
  }
  std::vector<uint32_t> rsx_words;
  if (!::emucap_rpcs3::rsx::capture_method_bank(::rsx::method_registers, rsx_words, error)) return false;
  Hash bank;
  bank.text("rpcs3-rsx-method-bank-subset-v1"); bank.word(rsx_words.size());
  for (auto word : rsx_words) bank.word(word);
  result.rsx_bank_subset = bank.value;
  if (const auto* renderer = ::rsx::get_current_renderer()) {
    device::FrozenBoundary boundary;
    boundary.generation = generation;
    boundary.phase = renderer->is_initialized ? device::Phase::initialized : device::Phase::ready;
    // The caller's guard attests CPU/HLE/auxiliary actors plus the independent
    // renderer hold. The native accessor itself rejects unknown GPU backing.
    boundary.all_writers_excluded = frozen();
    boundary.workers_acknowledged = boundary.all_writers_excluded;
    std::vector<uint32_t> device_words;
    if (device::capture(*renderer, boundary, device_words, result.device_error)) {
      Hash projected;
      projected.text("rpcs3-rsx-native-device-subset-v2"); projected.word(device_words.size());
      for (auto word : device_words) projected.word(word);
      result.rsx_device_subset = projected.value;
    }
  } else result.device_error = "RSX renderer unavailable";
  native_audio::Words audio_words;
  if (native_audio::capture(generation, audio_words, error)) {
    Hash audio;
    audio.text("rpcs3-native-NoAudio-v1"); audio.word(audio_words.size());
    for (const auto& word : audio_words) {
      audio.text(word.first); audio.word(word.second);
      result.semantic_trace.emplace_back("device." + word.first, word.second);
    }
    result.audio_subset = audio.value;
  } else {
    if (!result.device_error.empty()) result.device_error += "; ";
    result.device_error += error;
  }
  if (!frozen()) { error = "native observation invalidated by cancellation/resume"; return false; }
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
  if(usb_collecting&&!usb_collecting->prepare_complete(error))return false;
  if(wd_collecting&&!wd_collecting->prepare_complete(error))return false;
#endif
  // PRE the actual collector's source completion assignment, including Raw OFF.
  if(!guard.actual(error)||!input_read.actual(error))return false;
  native_lifecycle::NativeRawFrame* raw_publication=nullptr;
#ifdef EMUCAP_RPCS3_RAW_SPU_LEASE
  if(raw_frame) {
    if(!raw_frame->complete(error))return false;
    raw_publication=&*raw_frame;
  } else
#endif
    result.capture_complete=true;
  // RawFrame.complete owns its assignment with its own actual-before-store.
  // NO callback between that assignment and this exact companion transition.
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
  // Callback-free acknowledgement adjacent to the actual owner store above.
  if(usb_collecting&&!usb_collecting->owner_completed(error))return false;
  if(wd_collecting&&!wd_collecting->owner_completed(error))return false;
#endif
  if(!input_read.owner_completed(error))return false;
#ifdef EMUCAP_RPCS3_SYSIO_CONTINUATION
  // Companion only AFTER the owner completed the capture envelope above.
  // No field of sealed result (RAM/CPU/lifecycle/digests) is changed below.
  std::unique_ptr<sysio_native::Publication> sysio_publication;
  if(sysio_native::enabled()) {
    if(!identity_cut||!identity_cut->actual(result.identity_origin,error))return false;
    sysio_publication=std::make_unique<sysio_native::Publication>(*identity_cut,result,frozen);
    if(!sysio_publication->acquire(frozen,error))return false;
  }
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
  // Declared first, so BOTH owner-local class holds outlive Root publication.
  std::optional<nowd_publication::Companion> nowd_publication;
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
  // New class companion joins the SAME already-complete capture. No source
  // mode/restamp or Native resource initialization is permitted here.
  std::optional<private_nousb::Publication> nousb_publication;
  if(
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
     false&&
#endif
     private_nousb::guest_unavailable_v1()){
    if(!identity_cut||!identity_cut->actual(result.identity_origin,error))return false;
    nousb_publication.emplace(*identity_cut,result,frozen,guard,[&](std::string& why){
      if(!identity_cut->actual(result.identity_origin,why)||!input_read.actual(why))return false;
      if(raw_publication&&!raw_publication->actual(why))return false;
#ifdef EMUCAP_RPCS3_SYSIO_CONTINUATION
      if(sysio_publication&&!sysio_publication->actual(why))return false;
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
      if(nowd_publication&&!nowd_publication->actual(why))return false;
#endif
      return identity_cut->actual(result.identity_origin,why)&&input_read.actual(why);
    });
    if(!nousb_publication->acquire(error))return false;
  }
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
  if(
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
     false&&
#endif
     private_watchdog::guest_unavailable_v1()){
    if(!identity_cut||!identity_cut->actual(result.identity_origin,error))return false;
    nowd_publication.emplace(*identity_cut,result,guard);
    const auto snapshot_current=[&]{
      const auto actual=[&]{
        if(!guard.actual(error)||!identity_cut->actual(result.identity_origin,error)||!input_read.actual(error))return false;
        if(raw_publication&&!raw_publication->actual(error))return false;
#ifdef EMUCAP_RPCS3_SYSIO_CONTINUATION
        if(sysio_publication&&!sysio_publication->actual(error))return false;
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
        if(nousb_publication&&!nousb_publication->actual(error))return false;
#endif
        return nowd_publication->actual(error)&&guard.actual(error)&&identity_cut->actual(result.identity_origin,error);
      };
      if(!actual())return false;
      const bool accepted=frozen();const bool retained=actual();return accepted&&retained;
    };
    if(!nowd_publication->acquire(snapshot_current,error))return false;
  }
#endif
  native_root::Status root_status;
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
  if (!native_root::capture_collected(generation,frozen,result,root_status,error,collected,
#else
  if (!native_root::capture(generation,frozen,result,root_status,error,
#endif
                           identity_cut?&*identity_cut:nullptr,raw_publication)) return false;
  if(const char* test=std::getenv("EMUCAP_RPCS3_ROOT_PROVENANCE_TEST");
     test&&std::strcmp(test,"stale-generation-v1")==0) {
    if(!native_root::test_provenance_rejections(generation,frozen,result,
        root_status.verified_provenance_negatives,error))return false;
  }
  if (const char* directory=std::getenv("EMUCAP_RPCS3_NATIVE_WORDS_DIR");directory&&*directory) {
    const auto position=native_scheduler::checkpoint();
    const auto path=std::string(directory)+"/root/generation-"+std::to_string(generation)+
      "-capture-"+std::to_string(result.capture_serial)+".json";
#ifndef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
    if(native_mcp_input::requested()) {
      error="MCP Root publication requires the retained input companion";return false;
    }
#endif
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
    if(!native_root::write_trace_collected(collected,root_status,position.tick,position.actor,position.sequence,path,error,raw_publication
#else
    if(!native_root::write_trace(root_status,position.tick,position.actor,position.sequence,path,error,raw_publication
#endif
#ifdef EMUCAP_RPCS3_SYSIO_CONTINUATION
      ,sysio_publication.get()
#elif defined(EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1)
      ,nullptr
#endif
#ifdef EMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1
      ,&input_read,[&](std::string& why){
        if(!guard.actual(why))return false;
        if(enrolled_lifetime&&(!identity_cut||!identity_cut->actual(result.identity_origin,why)))return false;
        return guard.actual(why);
      }
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
      ,nousb_publication?&*nousb_publication:nullptr
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
      ,nowd_publication?&*nowd_publication:nullptr
#endif
      ))return false;
  } else {
    // FINAL for owned results uses the same retained input envelope and all
    // active Raw/Sysio callbacks. No verifier runs after file publication.
    const auto complete_other_holds=[&]{return input_read.check([&]{
#ifdef EMUCAP_RPCS3_SYSIO_CONTINUATION
      if(sysio_publication)return sysio_publication->check(error,raw_publication);
#endif
      return raw_publication?raw_publication->check(error):guard.check(error);
    },error);};
    const auto complete_usb_hold=[&](std::string& why){
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
      if(nousb_publication)return nousb_publication->check(complete_other_holds,root_status,why);
#endif
      (void)why;return complete_other_holds();
    };
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
    if(nowd_publication){
      if(!nowd_publication->check(complete_usb_hold,root_status,error))return false;
    }else
#endif
    if(!complete_usb_hold(error))return false;
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
    if(!collected.check([&]{return complete_other_holds();},error))return false;
    if(!collected.bound(root_status.generation,root_status.capture_serial,root_status.collected_payloads,error))return false;
#endif
  }

#ifdef EMUCAP_RPCS3_SYSIO_CONTINUATION
  if(sysio_publication&&!sysio_publication->actual(error))return false;
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
  if(nousb_publication&&!nousb_publication->bound(root_status,error))return false;
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
  if(nowd_publication&&!nowd_publication->bound(root_status,error))return false;
#endif
  if(raw_publication) {
    // The last arbitrary callback was POSTserialize/PREpublication above.
    // Only actual physical checks here; never invoke a stale callback AFTER
    // the file was committed. Class mutex/cut still remain in this frame.
    if(!raw_publication->actual(error))return false;
  }
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
  else if(usb_collecting||wd_collecting){
    // A collecting class frame is the live companion in this mode. Keep the
    // post-commit tail physical even when Raw and MCP input are absent.
    if(!guard.actual(error)||!input_read.actual(error)||!collected.actual(error))return false;
  }
#endif
#ifdef EMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1
  else if(nousb_publication){
    // Callback-free AFTER the file commit. The class lease still lives here.
    if(!guard.actual(error)||!input_read.actual(error))return false;
  }
#endif
#ifdef EMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1
  else if(nowd_publication){
    if(!guard.actual(error)||!input_read.actual(error))return false;
  }
#endif
  else if(native_mcp_input::requested()) {
    if(!guard.actual(error)||!input_read.actual(error))return false;
  } else if(!frozen()){error="native observation invalidated during Root diagnostic publication";return false;}
#ifdef EMUCAP_RPCS3_CLASS_COLLECTION_V1
  // Callback-free after commit; actual ClassLease/caller/cut still retained.
  if(!collected.actual(error))return false;
#endif
  if(!input_read.publish(input_observation,error))return false;
  output = std::move(result);
  error.clear();
  return true;
}
}

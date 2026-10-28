// Diagnostic partial observation. This never certifies a four-domain snapshot.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "emucap_rpcs3_lifecycle_state.h"
namespace emucap_rpcs3::mcp {class ReadBorrow;struct Observation;}
namespace emucap_rpcs3::observe {
struct IdentityOrigin {
  uint64_t generation=0,serial=0;
  const void* reader=nullptr;
  const void* idm_lock=nullptr;
}; // Internal provenance only; addresses NEVER serialized/hashed.
struct Partial {
  // Observation provenance only. Never part of a Guest semantic digest or
  // replay witness; observation counts may differ across processes/callers.
  uint64_t capture_generation=0, capture_serial=0;
  bool capture_complete=false;
  IdentityOrigin identity_origin;
  struct ExactIdentity {
    uint64_t raw_index=0,size=0,alignment=0;
    std::string family;
  };
  bool exact_identity_complete=false;
  std::string exact_identity_error;
  std::vector<ExactIdentity> exact_identities;
  std::vector<std::string> raw_fxo_types;
  std::optional<lifecycle_state::Individual> lifecycle;
  struct ProjectionStatus {std::string family,status,reason;uint64_t words=0;};
  std::optional<uint64_t> ram, cpu, rsx_bank_subset, rsx_device_subset, kernel_subset, audio_subset;
  uint64_t allocated_pages = 0, cpu_count = 0, known_kernel_objects = 0;
  uint64_t shared_backing_bytes = 0, shared_backing_count = 0, container_count = 0;
  uint64_t ppu_control_count = 0, reservation_words_count = 0;
  uint64_t prx_count = 0, linkage_words_count = 0;
  uint64_t ipc_words_count = 0;
  uint64_t foreign_idm_words_count = 0;
  uint64_t timer_worker_words_count = 0;
  uint64_t runtime_words_count = 0;
  uint64_t own_fields_words_count = 0, service_words_count = 0;
  bool own_fields_attempted = false, own_fields_complete = false;
  std::vector<ProjectionStatus> own_fields_status, service_status;
  uint64_t main_module_words_count = 0, npdrm_words_count = 0;
  uint64_t pagefault_words_count = 0, bgm_words_count = 0, spu_group_words_count = 0;
  uint64_t dispatch_words_count = 0, prx_names_words_count = 0;
  uint64_t vm_globals_words_count = 0, sysutil_words_count = 0;
  bool foreign_idm_observed = false;
  bool native_lv2_observed = false;
  std::vector<uint32_t> unsupported_lv2_ids;
  std::vector<std::pair<uint32_t, uint32_t>> unsupported_lv2_types;
  std::vector<std::pair<uint32_t, uint32_t>> lv2_types;
  std::string coverage_error;
  std::string device_error;
  std::vector<std::pair<std::string, uint64_t>> semantic_trace;
  std::vector<std::string> fxo_types, id_map_types;
};
bool enabled();
bool capture_ram_cpu_inventory(const std::function<bool()>& still_frozen,uint64_t generation,Partial&,
    std::string& error,const mcp::ReadBorrow* input_borrow=nullptr,mcp::Observation* input_observation=nullptr);
bool write_trace(const Partial&, uint64_t tick, uint64_t actor, uint64_t sequence,
                 const std::string& path, std::string& error);
}

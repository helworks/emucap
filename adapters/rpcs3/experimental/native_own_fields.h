// Read-only aggregation of exactly five typed native FXO projections.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct avconf_manager;
namespace rsx { class thread; }
namespace emucap_rpcs3::native_own_fields {
using Words = std::vector<std::pair<std::string, std::uint64_t>>;
enum class Family { gcm, usio, avconf_manager, rsx_avconf, cell_resc };
enum class Status { unsupported, captured };
std::string_view family_name(Family);
struct FamilyState {
  Family family;
  Status status = Status::unsupported;
  Words words;
  std::string reason = "not captured";
};
struct Result {
  std::uint64_t generation = 0;
  std::array<FamilyState, 5> families{{{Family::gcm}, {Family::usio},
    {Family::avconf_manager}, {Family::rsx_avconf}, {Family::cell_resc}}};
  bool complete() const;
};
using VerifyLeases = std::function<bool(std::uint64_t, std::string&)>;
using VerifyUsbWriters = std::function<bool(std::uint64_t, std::string&)>;
using GetAvconfManager = std::function<bool(const ::avconf_manager*&, std::string&)>;
struct Lease {
  std::uint64_t generation = 0;
  ::rsx::thread* renderer = nullptr;
  // Read-only proof, retained through capture: FXO creation/destruction and
  // object/container lifetimes, ALL CPU/HLE/file/UI/auxiliary producer writers
  // of these fields, with the additional USB exclusion verified separately.
  // Quiescent core actors alone do not establish these external leases.
  VerifyLeases verify_leases;
  // Missing/false is UNKNOWN: do not call the USIO helper, even for absence.
  // Must exclude actual USB handler/device/load_backup/write_memory producers;
  // those writers are not covered by a core-actor acknowledgement. It also
  // retains the USB/file/UI buffers and FXO lifetimes through return.
  VerifyUsbWriters verify_usb_writers;
  // Defining-TU const getter supplied by integration, no constructor/service.
  // true + nullptr means verified FXO absence; false means unknown/unsupported.
  GetAvconfManager get_avconf_manager;
};
// Checks the actual coordinator identity/generation and actual current RSX
// hold+ack before/after EVERY callback, including the proof callbacks. Caller
// keeps all leases alive; this function neither acquires nor fabricates them.
// Always replaces Result. true iff all five families captured, error empty.
// false always has error + per-family reasons: unsupported families have NO
// words, never a false absent/zero receipt. Other successful families may be
// inspected as partial results, never certified as a complete witness. Any
// common boundary/proof revocation discards ALL words, including prior rows.
// With compiler exception support, callback exceptions become explicit failure.
// Under native -fno-exceptions, callbacks MUST NOT throw; return false instead.
// No pointer/padding or
// diagnostic reason is serialized into the typed Words.
bool capture(const Lease&, Result&, std::string& error);
} // namespace emucap_rpcs3::native_own_fields

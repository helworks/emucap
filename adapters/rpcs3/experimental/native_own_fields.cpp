// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_own_fields.h"
#include "emucap_rpcs3.h"
#include "emucap_rpcs3_gcm_config.h"
#include "emucap_rpcs3_usio_state.h"
#include "emucap_rpcs3_avconf.h"
#include "emucap_rpcs3_video_config.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/Modules/cellGcmSys.h"
#include "Emu/Cell/Modules/cellResc.h"
#include "Emu/RSX/Utils/rsx_utils.h"
#include "Emu/RSX/RSXThread.h"

namespace emucap_rpcs3::native_own_fields {
std::string_view family_name(Family family) {
  switch (family) {
  case Family::gcm: return "gcm_config";
  case Family::usio: return "usio_memory";
  case Family::avconf_manager: return "avconf_manager";
  case Family::rsx_avconf: return "rsx::avconf";
  case Family::cell_resc: return "cell_resc_manager";
  }
  return "unknown";
}
bool Result::complete() const {
  if (!generation) return false;
  constexpr std::array order{Family::gcm, Family::usio, Family::avconf_manager,
    Family::rsx_avconf, Family::cell_resc};
  for (std::size_t i = 0; i < families.size(); ++i) {
    const auto& family = families[i];
    if (family.family != order[i] || family.status != Status::captured ||
        family.words.empty() || !family.reason.empty()) return false;
  }
  return true;
}
namespace {
bool fail(std::string& error, const char* reason) { error = reason; return false; }
class Boundary {
  const Lease& lease_;
  const PauseCoordinator* pause_ = emucap_rpcs3_pause_coordinator();
  std::string revoked_;
public:
  explicit Boundary(const Lease& lease) : lease_(lease) {}
  const std::string& revoked() const { return revoked_; }
  bool actual(std::string& error) {
    if (!revoked_.empty()) { error = revoked_; return false; }
    if (!lease_.generation || !pause_ || pause_ != emucap_rpcs3_pause_coordinator() ||
        !pause_->is_quiescent(lease_.generation) || !lease_.renderer ||
        lease_.renderer != ::rsx::get_current_renderer() ||
        !lease_.renderer->external_interrupt_lock || !lease_.renderer->external_interrupt_ack) {
      revoked_ = "actual coordinator generation or current RSX hold/ack is unavailable/revoked";
      error = revoked_; return false;
    }
    return true;
  }
  template<class Callback>
  bool invoke(const Callback& callback, std::string& error) {
    if (!actual(error)) return false;
    bool ok = false;
#if defined(__cpp_exceptions)
    try { ok = callback(); }
    catch (...) { error = "native own-fields callback threw"; }
#else
    ok = callback();
#endif
    if (!actual(error)) return false;
    if (!ok && error.empty()) error = "native own-fields callback rejected/unknown";
    return ok;
  }
  bool valid(std::string& error) {
    if (!actual(error)) return false;
    if (!lease_.verify_leases) {
      revoked_ = "FXO/lifetime/all-producer writer lease proof is missing/unknown";
      error = revoked_; return false;
    }
    std::string proof_error;
    if (!invoke([&] { return lease_.verify_leases(lease_.generation, proof_error); }, proof_error)) {
      if (revoked_.empty()) revoked_ = "FXO/lifetime/all-producer writer lease invalid: " + proof_error;
      error = revoked_; return false;
    }
    return true;
  }
  template<class Callback>
  bool read(const Callback& callback, std::string& error) {
    if (!valid(error)) return false;
    const bool ok = invoke(callback, error);
    if (!valid(error)) return false;
    return ok;
  }
};
void invalidate(Result& result, const std::string& reason) {
  for (auto& family : result.families) {
    family.status = Status::unsupported;
    family.words.clear(); family.reason = reason;
  }
}
}
bool capture(const Lease& lease, Result& output, std::string& error) {
  Result result;
  result.generation = lease.generation;
  Boundary boundary(lease);
  auto usb_proof = [&](std::string& reason) {
    if (!lease.verify_usb_writers)
      return fail(reason, "USB handler/device/load_backup/write_memory writer proof missing/unknown");
    return boundary.read([&] { return lease.verify_usb_writers(lease.generation, reason); }, reason);
  };
  for (auto& family : result.families) {
    Words words;
    std::string reason;
    bool ok = boundary.valid(reason);
    if (ok) switch (family.family) {
    case Family::gcm:
      ok = boundary.read([&] {
        auto* native = g_fxo->is_init<::gcm_config>() ? &g_fxo->get<::gcm_config>() : nullptr;
        gcm_config_state::State state;
        if (!gcm_config_state::capture(native, {lease.generation, true, true}, state, reason)) return false;
        words = std::move(state.words); return true;
      }, reason);
      break;
    case Family::usio:
      ok = usb_proof(reason);
      if (ok) ok = boundary.read([&] {
        usio_state::State state;
        if (!usio_state::capture({lease.generation, true}, state, reason)) return false;
        words = std::move(state.words); return true;
      }, reason);
      if (ok) ok = usb_proof(reason);
      break;
    case Family::avconf_manager: {
      const ::avconf_manager* native = nullptr;
      if (!lease.get_avconf_manager) {
        ok = fail(reason, "typed defining-TU avconf_manager getter missing/unknown");
        break;
      }
      ok = boundary.read([&] { return lease.get_avconf_manager(native, reason); }, reason);
      if (ok) ok = boundary.read([&] {
        avconf::State state;
        if (!avconf::capture(native, {lease.generation, true, true}, state, reason)) return false;
        words = std::move(state.words); return true;
      }, reason);
      break;
    }
    case Family::rsx_avconf:
      ok = boundary.read([&] {
        const auto* native = g_fxo->is_init<::rsx::avconf>() ? &g_fxo->get<::rsx::avconf>() : nullptr;
        return video_config::project_avconf(g_fxo->is_init(), native, words, reason);
      }, reason);
      break;
    case Family::cell_resc:
      ok = boundary.read([&] {
        const auto* native = g_fxo->is_init<::cell_resc_manager>() ? &g_fxo->get<::cell_resc_manager>() : nullptr;
        return video_config::project_resc(g_fxo->is_init(), native, words, reason);
      }, reason);
      break;
    }
    if (ok && !words.empty()) {
      family.status = Status::captured;
      family.words = std::move(words); family.reason.clear();
    } else {
      family.reason = reason.empty() ? "typed helper produced no complete field projection" : std::move(reason);
    }
    if (!boundary.revoked().empty()) break;
  }
  std::string final_error;
  boundary.valid(final_error);
  if (!boundary.revoked().empty()) invalidate(result, boundary.revoked());
  error.clear();
  for (const auto& family : result.families) {
    if (family.status == Status::captured) continue;
    if (error.empty()) error = "native own-fields incomplete";
    error += "; " + std::string(family_name(family.family)) + ": " + family.reason;
  }
  const bool complete = result.complete();
  output = std::move(result);
  return complete;
}
} // namespace emucap_rpcs3::native_own_fields

// Causal command progress; guest count/phase is never a completion receipt.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
namespace emucap_rpcs3::hle_command {
class Ledger {
public:
  enum class Command { args, call, sleep };
  enum class Stage : uint64_t { born, waiting, queued, args, call, returned, sleeping };
  bool wait(bool empty_reset) {
    if (!empty_reset || (stage_ != Stage::born && stage_ != Stage::waiting && stage_ != Stage::sleeping)) return false;
    if (stage_ == Stage::sleeping) ++completed_;
    stage_ = Stage::waiting;
    return true;
  }
  bool publish(uint32_t opd) {
    if (!opd || !idle()) return false;
    opd_ = opd; ++posted_; stage_ = Stage::queued; return true;
  }
  bool consume(Command cmd) {
    if (stage_ == Stage::queued && cmd == Command::args) stage_ = Stage::args;
    else if (stage_ == Stage::args && cmd == Command::call) stage_ = Stage::call;
    else if (stage_ == Stage::returned && cmd == Command::sleep) stage_ = Stage::sleeping;
    else return false;
    return true;
  }
  bool returned() {
    if (stage_ != Stage::call) return false;
    stage_ = Stage::returned; return true;
  }
  bool idle() const { return stage_ == Stage::waiting; }
  bool callback_active() const { return stage_ == Stage::call; }
  Stage stage() const { return stage_; }
  uint32_t opd() const { return opd_; }
  uint64_t posted() const { return posted_; }
  uint64_t completed() const { return completed_; }
private:
  Stage stage_ = Stage::born;
  uint32_t opd_ = 0;
  uint64_t posted_ = 0, completed_ = 0;
};
}

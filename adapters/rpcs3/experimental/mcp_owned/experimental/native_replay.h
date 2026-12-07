// Private native integration; public state support stays disabled until all
// witness domains have complete observational coverage on the selected profile.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "native_boundary.h"
#include "../host/emucap_rpcs3_replay_session.h"
#include <functional>
#include "../host/emucap_rpcs3_replay_identity.h"
namespace emucap_rpcs3::native_replay {
using CaptureIdentity=std::function<bool(emucap_rpcs3_replay::identity::Identity&,std::string&)>;
using Capture = std::function<bool(const native_boundary::Frozen&, emucap_rpcs3_replay::ObservedWitness&, std::string&)>;
using Held = std::function<void(uint64_t)>;
using Validated = std::function<bool(uint64_t)>;
using OwnedCapture=std::function<bool(const native_boundary::Frozen&,const mcp::ReadBorrow&,
    emucap_rpcs3_replay::ObservedWitness&,std::string&)>;
using OwnedValidated=std::function<bool(const mcp::ReadBorrow&,const emucap_producer::InputReceipt&,std::string&)>;
// Install before starting the producer/CPU threads. held applies raw input;
// validated restores Producer's observable input, then marks validated handoff.
void configure(std::function<uint64_t()> frame, Capture, Held, Validated, CaptureIdentity = {});
// Install ONCE before birth. Callables are immutable/pinned copies; caller must
// retain their actual Native/Producer/code lifetimes, never infer this from bool.
bool configure_owned(std::function<uint64_t()> frame,OwnedCapture,OwnedValidated,std::string&,CaptureIdentity = {});
// Actual Ready, before the first Guest instruction. Context MUST come from
// Producer::prepare_restore_input(decoded target mask); no raw restore bypass.
bool begin_owned(native_boundary::Frozen&,mcp::Target,const std::vector<uint8_t>&,
                 uint64_t outer_frame,const emucap_producer::InputCommit&,std::string&);
// Observes under explicit read borrow and emits bytes only after four domains.
bool save_owned(native_boundary::Frozen&,mcp::Target,std::vector<uint8_t>&,std::string&);
// Preflight before Common restore-context preparation; output commits only on success.
bool admit_identity(const std::vector<uint8_t>&,uint64_t,std::vector<uint8_t>&,std::string&);
bool begin(const std::vector<uint8_t>&, uint64_t outer_frame, std::string&);
bool record(emucap_rpcs3_replay::Event, std::string&);
bool save(uint64_t frame, emucap_rpcs3_replay::Position,
          const emucap_rpcs3_replay::ObservedWitness&, std::vector<uint8_t>&, std::string&);
// Owned snapshot, never a reference escaping its publication/MCP read scope.
std::vector<emucap_rpcs3_replay::Event> events();
bool active();
// CPU owner, outside host/native locks, before its next guest mutation.
bool checkpoint(ppu_thread&);
bool checkpoint(cpu_thread&);
bool checkpoint_wait(cpu_thread&);
bool checkpoint_wait(ppu_thread&);
// Service-owned initial Ready hold, before Run/any guest instruction.
bool initial_checkpoint(native_boundary::Frozen&, std::string&);
bool wait_until_target(std::string&);
bool restart(const std::vector<uint8_t>&, uint64_t outer_frame,
             const std::string& content, std::string& error);
void cancel();
}

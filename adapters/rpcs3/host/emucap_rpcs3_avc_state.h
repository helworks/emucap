// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
struct avc_settings;
struct avc2_settings;
struct cross_controller;
namespace emucap_rpcs3::avc_state {
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false;
  bool fxo_hle_ui_callback_lifetimes_pinned=false;
};
// Mandatory even for three absences. Prove no queued, detached or in-flight
// external UI/dialog/AVC/CrossController work, and retain all native FXO/HLE/
// CPU/loader/UI/callback/teardown producer and lifetime leases through return.
// Unknown/default is false. A pause ACK or empty published queue is not proof.
// The verifier must not execute callbacks, service work or mutate native state.
using VerifyDependencies=std::function<bool(std::uint64_t,std::string&)>;
struct Avc {
  bool present=false;
  std::uint32_t callback=0,argument=0,request_counter=0;
  bool operator==(const Avc&) const=default;
};
struct Avc2 {
  bool present=false;
  std::uint32_t callback=0,argument=0,streaming_mode=0,total_video_bitrate=0;
  std::uint8_t mic_out_stream_sharing=0,video_stream_sharing=0;
  std::vector<std::uint16_t> voice_muting_players;
  bool voice_muting=false,video_muting=false,speaker_muting=false;
  std::uint32_t speaker_volume_bits=0;
  bool operator==(const Avc2&) const=default;
};
struct Cross {
  bool present=false,thread_nonnull=false;
  std::int32_t status=0;
  std::uint32_t callback=0,argument=0;
  bool operator==(const Cross&) const=default;
};
struct View {Avc avc;Avc2 avc2;Cross cross;bool operator==(const View&) const=default;};
struct State {
  std::vector<std::pair<std::string,std::uint64_t>> words;
  bool operator==(const State&) const=default;
};
bool valid_boundary(const FrozenBoundary&,std::string&);
// Field projection only. Native admission must use capture, which also checks
// actual Sysutil queue/abort handles and native CheckCallback frame coverage.
bool project(const View&,const FrozenBoundary&,const VerifyDependencies&,State&,std::string&);
struct NativeAccess {
  static bool avc(const ::avc_settings&,const FrozenBoundary&,View&,std::string&);
  static bool avc2(const ::avc2_settings&,const FrozenBoundary&,View&,std::string&);
  static bool cross(const ::cross_controller&,const FrozenBoundary&,View&,std::string&);
};
// Exact typed EOF readers; no FXO construction or native save/service/worker.
bool observe_avc(const FrozenBoundary&,View&,std::string&);
bool observe_avc2(const FrozenBoundary&,View&,std::string&);
bool observe_cross(const FrozenBoundary&,View&,std::string&);
// Requires the unchanged actual Sysutil guard overlay and its first-statement
// DispatchCall instrumentation. Sysutil registry words remain an independent
// witness; this bundle does not certify an active AVC/UI/connection profile.
bool capture(const FrozenBoundary&,const VerifyDependencies&,State&,std::string&);
}

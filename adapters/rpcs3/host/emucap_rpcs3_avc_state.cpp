// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_avc_state.h"
#include "emucap_rpcs3_sysutil.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::avc_state {
namespace {
bool fail(std::string& error,const char* reason){error=reason;return false;}
bool dependencies(const FrozenBoundary& b,const VerifyDependencies& verify,std::string& error) {
  if(!verify)return fail(error,"AVC external UI/HLE/callback producer and lifetime dependencies are unknown");
  std::string reason;
  if(!verify(b.generation,reason)) {
    error=reason.empty()?"AVC retains unknown queued/detached/in-flight UI or native producer work":std::move(reason);
    return false;
  }
  return valid_boundary(b,error);
}
}
bool valid_boundary(const FrozenBoundary& b,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.fxo_hle_ui_callback_lifetimes_pinned||
      !pause||!pause->is_quiescent(b.generation))
    return fail(error,"AVC requires actual same-generation quiescence and full FXO/HLE/UI/callback/loader/teardown writer and lifetime leases");
  return true;
}
bool project(const View& view,const FrozenBoundary& b,const VerifyDependencies& verify,State& output,std::string& error) {
  if(!valid_boundary(b,error)||!dependencies(b,verify,error))return false;
  if((!view.avc.present&&view.avc!=Avc{})||(!view.avc2.present&&view.avc2!=Avc2{})||
      (!view.cross.present&&view.cross!=Cross{}))
    return fail(error,"absent AVC/AVC2/CrossController FXO cannot retain native fields");
  if(view.cross.thread_nonnull)
    return fail(error,"NativeCrossController: every nonnull connection worker is unsupported, regardless of status");
  const auto& players=view.avc2.voice_muting_players;
  if(players.size()>65536)return fail(error,"AVC2 player set exceeds the complete native u16 keyspace");
  for(std::size_t i=1;i<players.size();++i)if(players[i]<=players[i-1])
    return fail(error,"AVC2 players must preserve the complete unique ordered native set");
  State state;
  auto word=[&](std::string key,std::uint64_t v){state.words.emplace_back(std::move(key),v);};
  word("schema",0x4156435354415401ull);
  word("avc.present",view.avc.present);
  if(view.avc.present) {
    word("avc.callback",view.avc.callback);word("avc.argument",view.avc.argument);
    word("avc.request_counter",view.avc.request_counter);
  }
  word("avc2.present",view.avc2.present);
  if(view.avc2.present) {
    const auto& v=view.avc2;
    word("avc2.callback",v.callback);word("avc2.argument",v.argument);
    word("avc2.streaming_mode",v.streaming_mode);word("avc2.mic_out_stream_sharing",v.mic_out_stream_sharing);
    word("avc2.video_stream_sharing",v.video_stream_sharing);word("avc2.total_video_bitrate",v.total_video_bitrate);
    word("avc2.players.count",players.size());
    for(std::size_t i=0;i<players.size();++i)word("avc2.player."+std::to_string(i),players[i]);
    word("avc2.voice_muting",v.voice_muting);word("avc2.video_muting",v.video_muting);
    word("avc2.speaker_muting",v.speaker_muting);word("avc2.speaker_volume_bits",v.speaker_volume_bits);
  }
  word("cross.present",view.cross.present);
  if(view.cross.present) {
    word("cross.status",static_cast<std::uint32_t>(view.cross.status));
    word("cross.thread_nonnull",view.cross.thread_nonnull);
    word("cross.callback",view.cross.callback);word("cross.argument",view.cross.argument);
  }
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
bool capture(const FrozenBoundary& b,const VerifyDependencies& verify,State& output,std::string& error) {
  if(!valid_boundary(b,error)||!dependencies(b,verify,error))return false;
  sysutil::State callbacks;
  if(!sysutil::capture({b.generation,b.all_writers_excluded},callbacks,error))return false;
  View view;
  if(!observe_avc(b,view,error)||!observe_avc2(b,view,error)||!observe_cross(b,view,error))return false;
  State state;
  if(!project(view,b,verify,state,error))return false;
  // A verifier is contractually pure; this final actual guard also catches
  // queued/local-frame work if an invalid verifier published it during capture.
  if(!sysutil::capture({b.generation,b.all_writers_excluded},callbacks,error)||!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
}

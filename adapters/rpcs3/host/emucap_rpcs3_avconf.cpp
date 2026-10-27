// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/Modules/cellAudioIn.h"
#include "emucap_rpcs3_avconf.h"
#include "emucap_rpcs3.h"

namespace emucap_rpcs3::avconf::detail {
namespace {
bool fail(std::string& error,const char* why) {error=why;return false;}
void word(State& state,std::string key,std::uint64_t value) {
  state.words.emplace_back(std::move(key),value);
}
template<class Bytes>
void bytes(State& state,const std::string& prefix,const Bytes& data) {
  for(std::size_t i=0;i<std::size(data);++i)
    word(state,prefix+std::to_string(i),static_cast<unsigned char>(data[i]));
}
}

bool valid_boundary(const FrozenBoundary& boundary,const PauseCoordinator* pause,std::string& error) {
  if(!boundary.generation||!boundary.all_writers_excluded||!boundary.fxo_cpu_aux_lifetimes_pinned||
     !pause||pause!=emucap_rpcs3_pause_coordinator()||!pause->is_quiescent(boundary.generation))
    return fail(error,"avconf capture requires same-generation quiescence and pinned FXO/CPU/auxiliary lifetimes with all writers excluded");
  return true;
}

bool project(bool present,std::uint32_t mode,std::span<const DeviceRef> devices,const FrozenBoundary& boundary,
             const PauseCoordinator* pause,State& output,std::string& error) {
  if(!valid_boundary(boundary,pause,error)) return false;
  if(!present&&(mode||!devices.empty())) return fail(error,"absent avconf FXO cannot contain native device state");
  State state;
  state.words={{"schema",0x4156434f4e460001ull},{"version",1},{"present",present},
               {"inDeviceMode",mode},{"devices.count",devices.size()}};
  for(std::size_t i=0;i<devices.size();++i) {
    const auto& device=devices[i];
    if(!device.info) return fail(error,"unknown/null native avconf device reference");
    const auto& info=*device.info;
    const auto prefix="device."+std::to_string(i)+".";
    word(state,prefix+"info.portType",info.portType);
    word(state,prefix+"info.availableModeCount",info.availableModeCount);
    word(state,prefix+"info.state",info.state);
    word(state,prefix+"info.deviceNumber",info.deviceNumber);
    bytes(state,prefix+"info.reserved.",info.reserved);
    word(state,prefix+"info.deviceId",static_cast<std::uint64_t>(info.deviceId));
    word(state,prefix+"info.type",static_cast<std::uint64_t>(info.type));
    bytes(state,prefix+"info.name.",info.name);
    word(state,prefix+"info.availableModes.count",std::size(info.availableModes));
    // copy_device_info returns the complete guest struct: every physical slot
    // and reserved byte matters even beyond the advertised availableModeCount.
    for(std::size_t j=0;j<std::size(info.availableModes);++j) {
      const auto& available=info.availableModes[j];
      const auto mode_prefix=prefix+"info.availableModes."+std::to_string(j)+".";
      word(state,mode_prefix+"type",available.type);
      word(state,mode_prefix+"channel",available.channel);
      word(state,mode_prefix+"fs",static_cast<std::uint16_t>(available.fs));
      bytes(state,mode_prefix+"reserved.",available.reserved);
    }
    // A bounded C-string would lose data used by mic_thread::register_device.
    word(state,prefix+"full_device_name.length",device.full_device_name.size());
    bytes(state,prefix+"full_device_name.",device.full_device_name);
  }
  if(!valid_boundary(boundary,pause,error)) return false;
  output=std::move(state);error.clear();return true;
}
} // namespace emucap_rpcs3::avconf::detail

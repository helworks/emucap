// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_audio.h"
#include "emucap_rpcs3_audio.h"
#include "emucap_rpcs3_rsxaudio.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/Modules/cellAudio.h"
#include "Emu/Cell/Modules/cellAudioOut.h"
#include "Emu/Cell/lv2/sys_rsxaudio.h"
#include "Emu/Audio/audio_utils.h"
#include <mutex>

namespace emucap_rpcs3::native_audio {
bool capture(uint64_t generation, Words& output, std::string& error) {
  if (!g_fxo->is_init<cell_audio>() || !g_fxo->is_init<audio::audio_fxo>() ||
      !g_fxo->is_init<audio_out_configuration>() ||
      !g_fxo->is_init<rsx_audio_data>() || !g_fxo->is_init<rsx_audio_backend>()) {
    error = "NoAudio requires the complete initialized native audio inventory";
    return false;
  }
  auto& audio = g_fxo->get<cell_audio>();
  auto& config = g_fxo->get<audio_out_configuration>();
  // These are the native writer locks, acquired without blocking while the
  // global generation is held. A busy writer is an error, never an ack.
  std::unique_lock<shared_mutex> ports(audio.mutex, std::try_to_lock);
  std::unique_lock<shared_mutex> backend(audio.emu_cfg_upd_m, std::try_to_lock);
  std::unique_lock<shared_mutex> modes(config.mtx, std::try_to_lock);
  if (!ports || !backend || !modes) {
    error = "NoAudio native port/backend/output writer lock still held";
    return false;
  }
  Words words;
  const audio_device::FrozenBoundary boundary{generation, true, true};
  auto append = [&](const char* name, const audio_device::State& state) {
    words.emplace_back(std::string(name) + ".words", state.words.size());
    for (const auto& word : state.words) words.emplace_back(std::string(name) + "." + word.first, word.second);
  };
  audio_device::State state;
  if (!audio_device::capture(audio, boundary, state, error)) return false;
  append("cell_audio", state);
  if (!audio_device::capture_mute(g_fxo->get<audio::audio_fxo>(), boundary, state, error)) return false;
  append("audio_mute", state);
  if (!audio_device::capture_output(config, boundary, state, error)) return false;
  append("audio_output", state);
  rsxaudio::State rsx_state;
  if (!rsxaudio::capture(g_fxo->get<rsx_audio_data>(), g_fxo->get<rsx_audio_backend>(),
      {generation, true, true, audio_device::no_audio_profile()}, rsx_state, error)) return false;
  words.emplace_back("rsx_audio.words", rsx_state.words.size());
  for (size_t i = 0; i < rsx_state.words.size(); ++i)
    words.emplace_back("rsx_audio." + std::to_string(i), rsx_state.words[i]);
  output = std::move(words);
  error.clear();
  return true;
}
}

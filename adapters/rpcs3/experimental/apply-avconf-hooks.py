#!/usr/bin/env python3
"""Append a pure observer of one hidden avconf_manager to a /tmp TU overlay."""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess

PIN = '2d103407f8715a4feff64012bd2d195878965822'
RELATIVE = 'Emu/Cell/Modules/cellAvconfExt.cpp'
NATIVE_DEFINITION = '''struct avconf_manager
{
\tshared_mutex mutex;

\tstruct device_info
\t{
\t\tCellAudioInDeviceInfo info {};
\t\tstd::string full_device_name; // The device name may be too long for CellAudioInDeviceInfo, so we additionally save the full name.
\t};
\tstd::vector<device_info> devices;
\tCellAudioInDeviceMode inDeviceMode = CELL_AUDIO_IN_SINGLE_DEVICE_MODE; // TODO: use somewhere

\tvoid copy_device_info(u32 num, vm::ptr<CellAudioInDeviceInfo> info) const;
\tstd::optional<device_info> get_device_info(vm::cptr<char> name) const;

\tavconf_manager();

\tavconf_manager(const avconf_manager&) = delete;

\tavconf_manager& operator=(const avconf_manager&) = delete;
};'''
AUDIO_DEFINITIONS = ('''struct CellAudioInSoundMode
{
\tu8 type;
\tu8 channel;
\tbe_t<u16> fs;
\tu8 reserved[4];
};''', '''struct CellAudioInDeviceInfo
{
\tu8 portType;
\tu8 availableModeCount;
\tu8 state;
\tu8 deviceNumber;
\tu8 reserved[12];
\tbe_t<u64> deviceId;
\tbe_t<u64> type;
\tchar name[64]; // Not necessarily null terminated!
\tCellAudioInSoundMode availableModes[16];
};''')
BODY = r'''
// EMUCAP_AVCONF_BEGIN
#include "emucap_rpcs3_avconf.h"
#include "emucap_rpcs3.h"
#include <shared_mutex>
namespace emucap_rpcs3::avconf {
bool capture(const ::avconf_manager* source,const FrozenBoundary& boundary,State& output,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!detail::valid_boundary(boundary,pause,error)) return false;
  if(!source) return detail::project(false,0,{},boundary,pause,output,error);
  std::shared_lock lock(const_cast<::shared_mutex&>(source->mutex),std::try_to_lock);
  if(!lock.owns_lock()) { error="native avconf device mutex is busy";return false; }
  std::vector<detail::DeviceRef> devices;
  devices.reserve(source->devices.size());
  for(const auto& device:source->devices)
    devices.push_back({&device.info,std::string_view(device.full_device_name.data(),device.full_device_name.size())});
  return detail::project(true,static_cast<std::uint32_t>(source->inDeviceMode),devices,boundary,pause,output,error);
}
}
// EMUCAP_AVCONF_END
'''


def check_audio_types(text):
    newline = '\r\n' if '\r\n' in text else '\n'
    if any(text.count(definition.replace('\n', newline)) != 1 for definition in AUDIO_DEFINITIONS):
        raise SystemExit('unsupported/ambiguous actual AudioIn fields, reserved arrays or physical modes')


def patch(text):
    newline = '\r\n' if '\r\n' in text else '\n'
    body = BODY.replace('\n', newline)
    if text.count(NATIVE_DEFINITION.replace('\n', newline)) != 1:
        raise SystemExit('unsupported/missing/ambiguous avconf_manager definition or opaque native fields')
    if text.count(body) == 1 and text.count('EMUCAP_AVCONF_') == 2:
        return text
    if 'EMUCAP_AVCONF_' in text:
        raise SystemExit('conflicting avconf observer overlay')
    return text + body


def apply(source, destination):
    source, destination = source.resolve(), destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source == destination or source in destination.parents:
        raise SystemExit('avconf overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git', '--no-optional-locks', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip() != PIN:
        raise SystemExit('native pin mismatch')
    audio_relative = 'Emu/Cell/Modules/cellAudioIn.h'
    check_audio_types((source / 'rpcs3' / audio_relative).read_bytes().decode())
    if (destination / audio_relative).exists():
        check_audio_types((destination / audio_relative).read_bytes().decode())
    original, target = source / 'rpcs3' / RELATIVE, destination / RELATIVE
    manifest_path = destination / 'avconf-manifest.json'
    if not target.resolve().is_relative_to(destination) or not manifest_path.resolve().is_relative_to(destination):
        raise SystemExit('avconf overlay paths must remain inside their /tmp destination')
    before = (target if target.exists() else original).read_bytes()
    after = patch(before.decode()).encode()
    target.parent.mkdir(parents=True, exist_ok=True)
    if not target.exists() or before != after:
        target.write_bytes(after)
    manifest = json.dumps(dict(pin=PIN, original=str(original), overlay=str(target),
                               original_sha256=hashlib.sha256(original.read_bytes()).hexdigest(),
                               overlay_sha256=hashlib.sha256(after).hexdigest(), layout_change=False), indent=2) + '\n'
    if not manifest_path.exists() or manifest_path.read_text() != manifest:
        manifest_path.write_text(manifest)
    print('typed avconf configuration observer:', target)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    apply(args.source, args.destination)

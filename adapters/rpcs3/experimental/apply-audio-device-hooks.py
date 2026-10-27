#!/usr/bin/env python3
"""Private static-PPU NoAudio policy and const capture in a temporary overlay."""
from pathlib import Path
import argparse,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
def overlay(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if source==destination or source in destination.parents or not destination.is_relative_to(Path('/tmp')):
        raise SystemExit('audio overlay must be under /tmp outside native checkout')
    assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==PIN
    edits={
      'Emu/Cell/Modules/cellAudio.h':[
        ('#pragma once\n','#pragma once\n#include "emucap_rpcs3_audio.h"\n'),
        ('\tcell_audio_thread();','\tcell_audio_thread();\n\tbool emucap_capture_idle(const emucap_rpcs3::audio_device::FrozenBoundary&, emucap_rpcs3::audio_device::State&, std::string&) const;')],
      'Emu/Cell/Modules/cellAudio.cpp':[
        ('#include "stdafx.h"\n','#include "stdafx.h"\n#include "emucap_rpcs3_audio.h"\n'),
        ('void cell_audio_thread::operator()()\n{','void cell_audio_thread::operator()()\n{\n\tif (emucap_rpcs3::audio_device::run_no_audio_worker()) return;'),
        ('error_code cellAudioInit(ppu_thread& ppu)\n{','error_code cellAudioInit(ppu_thread& ppu)\n{\n\tif (emucap_rpcs3::audio_device::no_audio_profile()) return CELL_AUDIO_ERROR_AUDIOSYSTEM_NOT_FOUND;'),
        ('\tvoid configure_audio(bool force_reset)\n\t{','\tvoid configure_audio(bool force_reset)\n\t{\n\t\tif (emucap_rpcs3::audio_device::no_audio_profile()) return;')]
    }
    pending=[]
    for relative,pairs in edits.items():
        target=destination/relative;text=(target if target.exists() else source/'rpcs3'/relative).read_text()
        for old,new in pairs:
            if new in text:continue
            assert text.count(old)==1,(relative,old)
            text=text.replace(old,new)
        pending.append((target,text))
    for target,text in pending:
        target.parent.mkdir(parents=True,exist_ok=True);target.write_text(text)
    print('private NoAudio policy/const accessor overlay:',destination)
if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();overlay(args.source,args.destination)

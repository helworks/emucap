#!/usr/bin/env python3
"""Audited NoAudio RSX entries and const accessors in a /tmp overlay only."""
from pathlib import Path
import argparse,re,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('RSXaudio overlay must be under /tmp and outside native source/cache')
    pin=subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()
    if pin!=PIN:raise SystemExit('native RSXaudio pin mismatch: '+pin)
    def edit(relative,changes):
        target=destination/relative
        text=(target if target.exists() else source/relative).read_text()
        for old,new in changes:
            if new in text:continue
            if text.count(old)!=1:raise SystemExit('RSXaudio exact anchor missing/ambiguous: '+repr(old))
            text=text.replace(old,new)
        target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or target.read_text()!=text:target.write_text(text)
    edit('rpcs3/Emu/Cell/lv2/sys_rsxaudio.h',[
        ('#pragma once\n','#pragma once\n#include "emucap_rpcs3_rsxaudio.h"\n'),
        ('class rsxaudio_periodic_tmr\n{\npublic:\n','class rsxaudio_periodic_tmr\n{\npublic:\n\tvoid emucap_capture_rsxaudio_timer(emucap_rpcs3::rsxaudio::DataView&) const;\n'),
        ('class rsxaudio_backend_thread\n{\npublic:\n','class rsxaudio_backend_thread\n{\npublic:\n\tbool emucap_capture_rsxaudio_backend(emucap_rpcs3::rsxaudio::BackendView&, std::string&) const;\n'),
        ('class rsxaudio_data_thread\n{\npublic:\n','class rsxaudio_data_thread\n{\npublic:\n\tbool emucap_capture_rsxaudio_data(emucap_rpcs3::rsxaudio::DataView&, std::string&) const;\n')])
    edit('Utilities/transactional_storage.h',[
        ('\tstd::shared_ptr<const T> get_current()\n',
         '\t// Caller holds the complete frozen-writer exclusion; no lock/service here.\n'
         '\tstd::shared_ptr<const T> emucap_rsxaudio_current() const { return current; }\n\n'
         '\tstd::shared_ptr<const T> get_current()\n')])
    relative='rpcs3/Emu/Cell/lv2/sys_rsxaudio.cpp'
    target=destination/relative;text=(target if target.exists() else source/relative).read_text()
    signatures=re.findall(r'^error_code (sys_rsxaudio_\w+)\([^\n]*\)\n\{',text,re.M)
    if len(signatures)!=10:raise SystemExit('expected exactly ten native lv2 RSXaudio entries')
    changes=[('#include "sys_rsxaudio.h"','#include "sys_rsxaudio.h"\n#include "emucap_rpcs3_rsxaudio.h"\n#include "emucap_rpcs3_audio.h"')]
    for name in signatures:
        signature=re.search(r'^error_code '+name+r'\([^\n]*\)\n\{',text,re.M).group(0)
        changes.append((signature,signature+'\n\tif (emucap_rpcs3::audio_device::no_audio_profile()) return CELL_ENOSYS;'))
    for name in ['rsxaudio_data_thread','rsxaudio_backend_thread']:
        signature='void '+name+'::operator()()\n{'
        changes.append((signature,signature+'\n\tif (emucap_rpcs3::rsxaudio::run_no_audio_worker()) return;'))
    edit(relative,changes)
    print('RSXaudio const/accessor/NoAudio entry overlay',destination,'pin',pin)
if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)

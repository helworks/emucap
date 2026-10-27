#!/usr/bin/env python3
"""Post-resolved-config/pre-candidate-birth seal; whole-native temporary overlay.

Compose after existing System hooks. Never apply to the source cache itself.
The new private wrapper selects the policy before process entry; this hook
checks actual native configuration and never rewrites g_cfg values.
"""
from pathlib import Path
import argparse,subprocess
from overlay_files import TemporaryOverlay
PIN='2d103407f8715a4feff64012bd2d195878965822'
INCLUDE='#include "native_profile.h" // EMUCAP_STATIC_PROFILE_INCLUDE\n'
OLD='\t\t\t// Backup config\n\t\t\tg_backup_cfg.from_string(g_cfg.to_string());'
NEW=OLD+'''
            if (emucap_rpcs3::native_profile::requested()) {
                std::string error;
                if (!emucap_rpcs3::native_profile::seal_resolved_before_fxo(error))
                    fmt::throw_exception("Private static profile: %s", error);
            } // EMUCAP_STATIC_PROFILE_SEAL
'''
RESTORE='\t\t\tm_ar = make_savestate_reader(m_path);'
RESTORE_NEW=RESTORE+'''
            if (emucap_rpcs3::native_profile::requested() && m_ar) {
                sys_log.error("Private static profile rejects upstream restore before restore effects");
                return game_boot_result::currently_restricted;
            } // EMUCAP_STATIC_RESTORE_REJECT
'''
DIRECTORY='\t\tif (!launching_from_disc_archive && fs::is_dir(m_path))\n\t\t{'
DIRECTORY_NEW=DIRECTORY+'''
            if (emucap_rpcs3::native_profile::requested()) {
                sys_log.error("Private static profile rejects directory scan before compilation effects");
                return game_boot_result::currently_restricted;
            } // EMUCAP_STATIC_DIRECTORY_REJECT
'''
def apply(source,output):
    source=source.resolve();files=TemporaryOverlay(output,source)
    relative=Path('rpcs3/Emu/System.cpp');files.preflight([relative])
    if subprocess.check_output(['git','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
        raise SystemExit('unknown native pin')
    text=files.read_optional(relative)
    if text is None:text=subprocess.check_output(['git','-C',str(source),'show',PIN+':'+str(relative)],text=True)
    if INCLUDE not in text:
        if text.count('#include "stdafx.h"\n')!=1:raise SystemExit('missing native System include anchor')
        text=text.replace('#include "stdafx.h"\n','#include "stdafx.h"\n'+INCLUDE,1)
    for old,new in ((OLD,NEW),(RESTORE,RESTORE_NEW),(DIRECTORY,DIRECTORY_NEW)):
        if new not in text:
            if text.count(old)!=1:raise SystemExit('missing/ambiguous native profile seam: '+old[:60])
            text=text.replace(old,new,1)
    files.commit({relative:text})
    print('private native static birth seal/early mode guards overlay',files.root/relative)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('output',type=Path);a=p.parse_args();apply(a.source,a.output)

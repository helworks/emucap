#!/usr/bin/env python3
"""Typed defining-TU getters and pre-Guest resource registration; /tmp only."""
from pathlib import Path
import argparse
from overlay_files import TemporaryOverlay
def apply(root):
    files=TemporaryOverlay(root)
    units={Path('rpcs3/Emu/Cell/Modules/sys_io_.cpp'):('libio','libio_sys_config'),
           Path('rpcs3/Emu/Cell/Modules/cellAvconfExt.cpp'):('avconf','avconf_manager')}
    bridge=Path('rpcs3/Emu/emucap/emucap_rpcs3.cpp')
    files.preflight([*units,bridge]);prepared={}
    for relative,(kind,native) in units.items():
        text=files.read_optional(relative)
        if text is None:raise SystemExit('missing composed native defining TU: '+str(relative))
        marker='// EMUCAP_NATIVE_SERVICE_GETTER_'+kind
        if marker in text:continue
        text+='''
MARKER
#include "native_services.h"
namespace {
struct EmucapServiceGetter_KIND {
  EmucapServiceGetter_KIND() {
    emucap_rpcs3::native_services::register_KIND(+[](const ::TYPE*& output,std::string& error) {
      output=g_fxo->try_get<::TYPE>();error.clear();return true;
    });
  }
} emucap_service_getter_KIND;
}
'''.replace('MARKER',marker).replace('KIND',kind).replace('TYPE',native)
        prepared[relative]=text
    text=files.read_optional(bridge)
    if text is None:raise SystemExit('missing native producer bridge')
    marker='// EMUCAP_NATIVE_SERVICE_BACKINGS'
    if marker not in text:
        text=text.replace('#include "stdafx.h"\n','#include "stdafx.h"\n#include "native_services.h"\n',1)
        old='\t\tboot_ready_ = true;\n'
        if text.count(old)!=1:raise SystemExit('ambiguous native Ready seam')
        text=text.replace(old,'\t\tif (!emucap_rpcs3::native_services::prepare_backings(error)) return false; '+marker+'\n'+old,1)
        old='\t\t\ts.registers.emplace_back("observation.runtime_words_count", g_native_observation->runtime_words_count);\n'
        if text.count(old)!=1:raise SystemExit('missing native runtime counter anchor')
        text=text.replace(old,old+
          '\t\t\ts.registers.emplace_back("observation.own_fields_words_count", g_native_observation->own_fields_words_count);\n'
          '\t\t\ts.registers.emplace_back("observation.service_words_count", g_native_observation->service_words_count);\n'
          '\t\t\ts.registers.emplace_back("observation.own_fields_complete", g_native_observation->own_fields_complete);\n',1)
        prepared[bridge]=text
    files.commit(prepared)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('root',type=Path);apply(p.parse_args().root)

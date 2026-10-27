#!/usr/bin/env python3
"""Compose actual finished-worker readers and a private SPU execution refusal."""
from pathlib import Path
import argparse
from overlay_files import TemporaryOverlay
WORKERS=(('Emu/CPU/CPUThread.cpp','cpu_profiler',0),('Emu/GDB.cpp','gdb_server',1),('Emu/Cell/SPUCommonRecompiler.cpp','named_thread<spu_llvm>',2))
def apply(root):
    files=TemporaryOverlay(root);prepared={}
    bridge=Path('rpcs3/Emu/emucap/emucap_rpcs3.cpp')
    files.preflight([Path('rpcs3')/rel for rel,_,_ in WORKERS]+[bridge])
    for rel,kind,number in WORKERS:
        path=Path('rpcs3')/rel;text=files.read_optional(path);marker=f'// EMUCAP_STATIC_WORKER_{number}'
        if text is None:raise SystemExit('missing composed worker TU: '+str(path))
        if marker in text:continue
        text=text.replace('#include "stdafx.h"\n','#include "stdafx.h"\n#include "native_profile.h"\n',1)
        if number==0:
            old='\t\t\tcpu_task();\n'
            if text.count(old)!=1:raise SystemExit('ambiguous CPU task dispatch')
            text=text.replace(old,'\t\t\tif (emucap_rpcs3::native_profile::requested() && get_class() == thread_class::spu)\n'
                                  '\t\t\t\tfmt::throw_exception("Private static profile: SPU execution has no Native Core scheduler");\n'+old,1)
        text+='''
MARKER
namespace {
struct EmucapStaticWorkerNUMBER {
  EmucapStaticWorkerNUMBER() {
    emucap_rpcs3::native_profile::register_idle_worker(NUMBER,+[] {
      const auto* worker=g_fxo->try_get<KIND>();
      return !worker || static_cast<thread_state>(*worker)==thread_state::finished;
    });
  }
} emucap_static_worker_NUMBER;
}
'''.replace('MARKER',marker).replace('NUMBER',str(number)).replace('KIND',kind)
        prepared[path]=text
    text=files.read_optional(bridge)
    if text is None:raise SystemExit('missing composed native bridge')
    if '// EMUCAP_STATIC_WORKERS_READY' not in text:
        text=text.replace('#include "stdafx.h"\n','#include "stdafx.h"\n#include "native_profile.h"\n',1)
        old='\t\tboot_ready_ = true;\n'
        if text.count(old)!=1:raise SystemExit('ambiguous native producer readiness')
        text=text.replace(old,'\t\tif (!emucap_rpcs3::native_profile::wait_until_idle_workers([this] { return g_boot.cancelled(); }, error)) return false; // EMUCAP_STATIC_WORKERS_READY\n'+old,1)
        old='\t\t\ts.registers.emplace_back("observation.timer_worker_words_count", g_native_observation->timer_worker_words_count);\n'
        if text.count(old)!=1:raise SystemExit('missing native runtime observation counter anchor')
        text=text.replace(old,old+'\t\t\ts.registers.emplace_back("observation.runtime_words_count", g_native_observation->runtime_words_count);\n',1)
        prepared[bridge]=text
    files.commit(prepared)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('root',type=Path);apply(p.parse_args().root)

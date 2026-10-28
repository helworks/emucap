#!/usr/bin/env python3
"""Private whole-SDK cold creator/owner hooks; never apply to SDK/cache."""
from pathlib import Path
import hashlib,json,sys
ROOT=Path('/home/helena/dev/helworks-emu')
sys.path.insert(0,str(Path(__file__).resolve().parent))
from overlay_files import TemporaryOverlay
TARGETS=tuple(map(Path,('Utilities/Thread.h','rpcs3/Emu/System.cpp',
    'rpcs3/rpcs3qt/gui_application.cpp','rpcs3/headless_application.cpp','rpcs3/Emu/RSX/RSXThread.cpp')))
MARK='// EMUCAP_COLD_READY_V1'
def once(text,old,new):
    if text.count(old)!=1:raise ValueError('cold hook missing/ambiguous seam '+repr(old[:100]))
    return text.replace(old,new,1)
def transform(relative,text):
    if MARK in text:return text
    if relative.name=='Thread.h':
        return once(text,'\t// Access thread state\n\toperator thread_state() const noexcept',
            '\tthread_base* emucap_cold_native_handle_v1() noexcept { return static_cast<thread_base*>(this); } '+MARK+'\n\n\t// Access thread state\n\toperator thread_state() const noexcept')
    # GUI/headless do not share the stdafx include spelling of Native Emu TUs.
    text='#include "cold_controller.h" '+MARK+'\n'+text
    ns='emucap_rpcs3::cold_controller::'
    if relative.name=='System.cpp':
        start=text.index('void init_fxo_for_exec(utils::serial* ar, bool full = false)\n{')
        end=text.index('\n}\n\n// Some settings',start)+2
        span=text[start:end]
        span=once(span,'\n{\n','\n{\n\t'+ns+'ColdCreatorFrame emucap_cold_creator(ar);\n')
        span=once(span,'g_fxo->init(false, ar, [](){ Emu.ExecPostponedInitCode(); });',
            'g_fxo->init(false, ar, [&](){ Emu.ExecPostponedInitCode(); emucap_cold_creator.first_drain(); });')
        span=once(span,'\t// TODO: Remove second call when possible\n\tEmu.ExecPostponedInitCode();',
            '\t// TODO: Remove second call when possible\n\tEmu.ExecPostponedInitCode();\n\temucap_cold_creator.second_drain();')
        span=span[:-1]+'\temucap_cold_creator.complete();\n}'
        return text[:start]+span+text[end:]
    if relative.name in ('gui_application.cpp','headless_application.cpp'):
        kinds=('NullGSRender','GLGSRender','VKGSRender') if relative.name=='gui_application.cpp' else ('NullGSRender',)
        for kind in kinds:
            old='g_fxo->init<rsx::thread, named_thread<'+kind+'>>(ar);'
            text=once(text,old,ns+'create_renderer([&]{ return '+old[:-1]+'; }, ar);')
        return text
    return once(text,'\tvoid thread::cpu_task()\n\t{\n\t\twhile (Emu.IsReady())',
        '\tvoid thread::cpu_task()\n\t{\n\t\tif ('+ns+'enabled())\n\t\t{\n\t\t\tif (!'+ns+'owner_wait_ready(*this)) return;\n\t\t}\n\t\telse while (Emu.IsReady())')
def apply(sdk,tree):
    sdk=Path(sdk).resolve();tree=Path(tree).resolve()
    if not tree.is_relative_to('/tmp') or tree==sdk or tree.is_relative_to(sdk):raise ValueError('private /tmp whole tree required')
    fs=TemporaryOverlay(tree);fs.preflight(TARGETS);prepared={}
    for relative in TARGETS:
        prior=fs.read_optional(relative)
        if prior is None:prior=(sdk/relative).read_text()
        patched=transform(relative,prior)
        if transform(relative,patched)!=patched:raise ValueError('cold hook not idempotent')
        prepared[relative]=patched
    fs.commit(prepared)
    return {str(p):hashlib.sha256(t.encode()).hexdigest() for p,t in prepared.items()}
if __name__=='__main__':
    result=apply(sys.argv[1],sys.argv[2]);print(json.dumps(result,sort_keys=True))

#!/usr/bin/env python3
"""Expose the exact function-local SPU scalar type and append a pure EOF reader."""
from pathlib import Path
import argparse
import subprocess

PIN='2d103407f8715a4feff64012bd2d195878965822'
INCLUDE='\n#include "emucap_rpcs3_spu_group_state.h" // EMUCAP SPU scalar type exposure\n'
EXPOSE='\n\tstatic_assert(sizeof(emucap_rpcs3::spu_group_state::local_type::Expose<spu_group_log_state_t>) > 0); // EMUCAP SPU scalar type exposure\n'
ANCHOR='\tstruct spu_group_log_state_t\n\t{\n\t\tatomic_t<s32> state = SYS_SPU_THREAD_GROUP_LOG_ON;\n\t};'
MARKER='// EMUCAP SPU group state exact typed EOF reader'


def expose(text):
    if text.count(ANCHOR)!=1:
        raise SystemExit('exact pinned local SPU state definition missing/ambiguous')
    return text.replace(ANCHOR,ANCHOR+EXPOSE,1)


def registrar():
    return '''
// EMUCAP SPU group state exact typed EOF reader
namespace {
using emucap_spu_group_state_native = typename decltype(exposed(emucap_rpcs3::spu_group_state::local_type::Tag{}))::type;
[[maybe_unused]] const bool emucap_spu_group_state_registered = [] {
  emucap_rpcs3::spu_group_state::register_reader(+[]() -> emucap_rpcs3::spu_group_state::View {
    using namespace emucap_rpcs3::spu_group_state;
    if(!g_fxo->is_init()) return {Presence::fxo_uninitialized,0};
    const auto* native=g_fxo->try_get<emucap_spu_group_state_native>();
    if(!native) return {Presence::absent,0};
    return {Presence::present,native->state.load()};
  });
  return true;
}();
}
'''


def unpatch(text):
    if not text.endswith(registrar()):
        raise SystemExit('scalar EOF reader is not the final overlay addition')
    return text[:-len(registrar())].replace(INCLUDE,'',1).replace(EXPOSE,'',1)


def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('SPU scalar overlay must be /tmp and outside native cache')
    pin=subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()
    if pin!=PIN: raise SystemExit('native pin mismatch: '+pin)
    target=destination/'Emu/Cell/lv2/sys_spu.cpp'
    if not target.resolve().is_relative_to(destination): raise SystemExit('overlay symlink escapes destination')
    original=source/'rpcs3/Emu/Cell/lv2/sys_spu.cpp'
    before=target.read_text() if target.exists() else original.read_text()
    if MARKER in before:
        assert unpatch(before).count(ANCHOR)==1
        print('SPU scalar overlay idempotent',target);return
    text=expose(before)
    if text.count('#include "stdafx.h"')!=1: raise SystemExit('stdafx anchor missing')
    text=text.replace('#include "stdafx.h"','#include "stdafx.h"'+INCLUDE,1)+registrar()
    assert unpatch(text)==before
    target.parent.mkdir(parents=True,exist_ok=True);target.write_text(text)
    print('SPU scalar local-type exposure + EOF reader',target,'native layout/type/header unchanged; pin',pin)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)

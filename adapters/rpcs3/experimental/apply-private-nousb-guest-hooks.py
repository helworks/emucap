#!/usr/bin/env python3
"""Rejection-only Guest USB overlay. No Native execution/admission authority."""
from pathlib import Path
import argparse
import hashlib
import json
import re
import subprocess
import sys

# Standalone external copy; production integration may place this beside it.
try:
    from overlay_files import TemporaryOverlay
except ModuleNotFoundError:
    sys.path.insert(0, str(Path(__file__).resolve().parents[4]/'emucap/adapters/rpcs3/experimental'))
    from overlay_files import TemporaryOverlay

PIN = '2d103407f8715a4feff64012bd2d195878965822'
CELL = Path('rpcs3/Emu/Cell')
SOURCES = {
    CELL/'lv2/sys_usbd.cpp': '9663d9b3d5be80901bad9af1403f3f6bd7c7d618f52577b7b623909ab9536446',
    CELL/'lv2/lv2.cpp': 'aaf99d9972d84ba3c837c262fc28ed210617cb3095c36831cc387e658f523c82',
    CELL/'Modules/cellUsbd.cpp': 'f8ad2ac52384c1d2f1bcdb1d3eb419fc7bf46d2b596ee06cbdbdd0ab726f2f80',
    CELL/'Modules/cellUsbpspcm.cpp': 'bdbcf1dd710c4c5d7cbf2c07d16ec2cc78e329ae8736673a1c5e0dc7937b1e05',
}
TARGETS = tuple(SOURCES)
ERROR_HEADER = CELL/'ErrorCodes.h'
ERROR_SHA256 = '5a43e97e1fc3d43b885d026295e1ddea1b934576bd36c1ca205688b30e937b45'
MANIFEST = Path('private-nousb-guest-manifest.json')
QUERY = 'emucap_rpcs3::private_nousb::guest_unavailable_v1()'
GUARD = '\tif ('+QUERY+') return not_an_error(CELL_ENOTSUP);\n'
PREFIX = 'EMUCAP_PRIVATE_NOUSB_GUEST:'
INCLUDE = '#include "private_nousb.h" // '+PREFIX+'include\n'

LV2 = '''// EMUCAP_PRIVATE_NOUSB_GUEST:callables-begin
static bool private_nousb_reject_usb_(ppu_thread& ppu, be_t<u32>* this_op)
{
\tif (!emucap_rpcs3::private_nousb::guest_unavailable_v1()) return false;
\tppu.gpr[3] = static_cast<u64>(static_cast<s32>(CELL_ENOTSUP));
\tppu.cia = vm::get_addr(this_op) + 4;
\treturn true;
}

static void private_nousb_null_func_(ppu_thread& ppu, ppu_opcode_t op, be_t<u32>* this_op, ppu_intrp_func* next)
{
\tif (private_nousb_reject_usb_(ppu, this_op)) return;
\tnull_func_(ppu, op, this_op, next);
}

constexpr std::pair<ppu_intrp_func_t, std::string_view> private_nousb_null_func{private_nousb_null_func_, ""};
#define BIND_PRIVATE_NOUSB_SYSC(func) {+[](ppu_thread& ppu, ppu_opcode_t op, be_t<u32>* this_op, ppu_intrp_func* next) { \\
\tif (private_nousb_reject_usb_(ppu, this_op)) return; \\
\tBIND_FUNC(func)(ppu, op, this_op, next); \\
}, #func}
// EMUCAP_PRIVATE_NOUSB_GUEST:callables-end

'''
EXECUTE = '''\t// EMUCAP_PRIVATE_NOUSB_GUEST:execute
\tif (code >= 530 && code <= 559 && private_nousb_reject_usb_(ppu, vm::_ptr<u32>(ppu.cia))) return;
'''
HLE = '''// EMUCAP_PRIVATE_NOUSB_GUEST:exports-begin
#define REG_PRIVATE_NOUSB_FUNC(module, func) \\
\tppu_module_manager::register_static_function<&func>(#module, ppu_select_name(#func, #func), \\
\t+[](ppu_thread& ppu, ppu_opcode_t op, be_t<u32>* this_op, ppu_intrp_func* next) { \\
\t\tif (emucap_rpcs3::private_nousb::guest_unavailable_v1()) { \\
\t\t\tppu.gpr[3] = static_cast<u64>(static_cast<s32>(CELL_ENOTSUP)); \\
\t\t\tppu.cia = static_cast<u32>(ppu.lr) & ~3; \\
\t\t\treturn; \\
\t\t} \\
\t\tBIND_FUNC_WITH_BLR(func, #module)(ppu, op, this_op, next); \\
\t}, ppu_generate_id(#func))
// EMUCAP_PRIVATE_NOUSB_GUEST:exports-end

'''

def digest(data):
    return hashlib.sha256(data).hexdigest()

def entries(text):
    return list(re.finditer(r'^error_code ((?:sys_usbd_|cellUsbd|cellUsbPspcm)\w+)\([^\n]*\)\n\{\n', text, re.M))

def edits(relative, original):
    changes = []
    if relative.name != 'lv2.cpp':
        expected = {'sys_usbd.cpp':25, 'cellUsbd.cpp':29, 'cellUsbpspcm.cpp':27}[relative.name]
        functions = entries(original)
        if len(functions) != expected: raise SystemExit('unknown Guest ingress set '+str(relative))
        for match in functions:
            old = match[0]
            new = old+GUARD+'\t// '+PREFIX+match[1]+'\n'
            changes.append((old,new,match[1]))
        if relative.name != 'sys_usbd.cpp':
            changes.append(('DECLARE(ppu_module_manager::',HLE+'DECLARE(ppu_module_manager::','exports'))
            for match in functions:
                calls = re.findall(r'\tREG_FUNC\(\w+, '+match[1]+r'\);', original)
                if len(calls)!=1: raise SystemExit('unknown HLE export '+match[1])
                old=calls[0]
                changes.append((old,old.replace('REG_FUNC','REG_PRIVATE_NOUSB_FUNC'), 'export-'+match[1]))
    else:
        changes.append(('// Bind Syscall\n',LV2+'// Bind Syscall\n','callables'))
        names = re.findall(r'\tBIND_SYSC\((sys_usbd_\w+)\)',original)
        if len(names)!=25: raise SystemExit('unknown USB syscall table')
        for name in names:
            old='BIND_SYSC('+name+')'
            changes.append((old,old.replace('BIND_SYSC','BIND_PRIVATE_NOUSB_SYSC'),'slot-'+name))
        for slot in (552,553,554,555,557):
            lines=[line for line in original.splitlines(True) if re.search(r'//'+str(slot)+r'\b',line)]
            if len(lines)!=1 or not lines[0].startswith('\tnull_func,'): raise SystemExit('unknown USB null slot')
            old=lines[0]
            changes.append((old,old.replace('null_func,','private_nousb_null_func,',1),'null-'+str(slot)))
        old='\tif (code < g_ppu_syscall_table.size())\n\t{\n\t\tg_fxo->get<named_thread<ppu_syscall_usage>>().stat[code]++;'
        changes.append((old,EXECUTE+old,'execute'))
        changes.append(('#undef BIND_SYSC\n','#undef BIND_PRIVATE_NOUSB_SYSC // '+PREFIX+'undef\n#undef BIND_SYSC\n','undef'))
    return changes

def unpatch(relative, text, original=None):
    if original is None:
        # SDK source is read-only and hash checked by apply; convenience for tests.
        root=Path(__file__).resolve().parents[4]/'emucap/adapters/rpcs3/work/rpcs3'
        original=(root/relative).read_text()
    if INCLUDE in text:
        if text.count(INCLUDE)!=1:raise SystemExit('duplicate Guest include')
        text=text.replace(INCLUDE,'',1)
    for old,new,tag in reversed(edits(relative, original)):
        if new in text:
            if text.count(new)!=1: raise SystemExit('duplicate Guest overlay '+tag)
            text=text.replace(new,old,1)
    if PREFIX in text: raise SystemExit('partial/conflicting Guest overlay')
    return text

def transform(relative, text, original):
    base=unpatch(relative,text,original)
    # Canonical order commutes with birth's own insertion after stdafx. Removing
    # our standalone marked include always restores the owner's exact bytes.
    birth_include='#include "native_nousb_profile.h" // EMUCAP_PRIVATE_NOUSB:include\n'
    anchor=birth_include if birth_include in base else '#include "stdafx.h"\n'
    if base.count(anchor)!=1:raise SystemExit('unknown/nonunique Guest include seam')
    base=base.replace(anchor,anchor+INCLUDE,1)
    for old,new,tag in edits(relative,original):
        if base.count(old)!=1: raise SystemExit('unknown/nonunique Guest seam '+tag)
        base=base.replace(old,new,1)
    return base

def apply(source, destination):
    source=Path(source).resolve()
    destination=Path(destination).absolute()
    for cursor in (destination,*destination.parents):
        if cursor==Path('/tmp'):break
        if cursor.is_symlink():raise SystemExit('overlay root/ancestor symlink is forbidden')
    overlay=TemporaryOverlay(destination,source)
    overlay.preflight((*TARGETS,MANIFEST))
    pin=subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()
    if pin!=PIN: raise SystemExit('Guest NoUSB SDK pin mismatch')
    if digest((source/ERROR_HEADER).read_bytes())!=ERROR_SHA256:
        raise SystemExit('Guest NoUSB SDK ErrorCodes mismatch')
    prepared={}
    inputs={}
    overlays={}
    for relative, expected in SOURCES.items():
        raw=(source/relative).read_bytes()
        if digest(raw)!=expected: raise SystemExit('Guest NoUSB SDK source mismatch '+str(relative))
        original=raw.decode()
        current=overlay.read_optional(relative)
        if current is None:current=original
        overlays[str(relative)]=digest(unpatch(relative,current,original).encode())
        prepared[relative]=transform(relative,current,original)
        inputs[str(relative)]=expected
    prepared[MANIFEST]=json.dumps({'schema':1,'pin':PIN,'profile':'digital-nousb-v1',
        'source_sha256':inputs, 'sdk_error_header_sha256':ERROR_SHA256,
        'overlay_before_sha256':overlays,
        'overlay_after_sha256':{str(p):digest(t.encode()) for p,t in prepared.items()},
        'reject_only':True,'birth_authority':False,'capture_authority':False,
        'global':False,'public':False,'kernel':False,'devices':False,'fullcaps':False,
        'native_build_or_run':False},sort_keys=True,indent=2)+'\n'
    overlay.commit(prepared)
    print('Guest NoUSB rejection overlay prepared; capture/global/public/kernel/devices/fullcaps FALSE')

if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('source',type=Path)
    parser.add_argument('destination',type=Path)
    args=parser.parse_args()
    apply(args.source,args.destination)

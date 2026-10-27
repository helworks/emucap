#!/usr/bin/env python3
"""Expose three unchanged native local types via ADL; observe only in /tmp TUs."""
from pathlib import Path
import argparse
import subprocess

PIN='2d103407f8715a4feff64012bd2d195878965822'
UNITS={
    'Emu/Cell/PPUThread.cpp':(
        ('init','init_pushed','\tstruct init_pushed\n\t{\n\t\tbool pushed = false;\n\t\tatomic_t<u32> inited = false;\n\t};'),
        ('awake','awake_pushed','\t\t\tstruct awake_pushed\n\t\t\t{\n\t\t\t\tbool pushed = false;\n\t\t\t\tshared_mutex dummy;\n\t\t\t\tstd::map<u32, ppu_thread*> awake_ppus;\n\t\t\t};'),
    ),
    'Emu/System.cpp':(
        ('pause_message','thread_t','\t\tstruct thread_t\n\t\t{\n\t\t\tstd::unique_ptr<named_thread<decltype(refresh_l)>> m_thread;\n\t\t};'),
    ),
}
ANCHORS={
    'Emu/Cell/PPUThread.cpp':'struct save_lv2_tag\n',
    'Emu/System.cpp':'bool Emulator::Pause(bool freeze_emulation, bool show_resume_message)\n',
}
INCLUDE='#include "emucap_rpcs3_boot_tags.h"\n'
PPU_BODY='''
// EMUCAP_BOOT_TAGS_PPU_BEGIN
namespace emucap_rpcs3::boot_tags {
bool observe_ppu(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  using Init=typename decltype(expose_type(init::Tag{}))::type;
  using Awake=typename decltype(expose_type(awake::Tag{}))::type;
  const Init* init=g_fxo->is_init<Init>()?&g_fxo->get<Init>():nullptr;
  const Awake* awake=g_fxo->is_init<Awake>()?&g_fxo->get<Awake>():nullptr;
  View view=output;
  if(!detail::read_init(init,view,error)||!detail::read_awake(awake,view,error))return false;
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
}
// EMUCAP_BOOT_TAGS_PPU_END
'''
SYSTEM_BODY='''
// EMUCAP_BOOT_TAGS_SYSTEM_BEGIN
namespace emucap_rpcs3::boot_tags {
bool observe_system(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  using Native=typename decltype(expose_type(pause_message::Tag{}))::type;
  const Native* source=g_fxo->is_init<Native>()?&g_fxo->get<Native>():nullptr;
  View view=output;
  view.native_load=Emu.DeserialManager()?NativeLoad::deserializer_present:NativeLoad::no_deserializer;
  if(!detail::read_pause(source,view,error))return false;
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
}
// EMUCAP_BOOT_TAGS_SYSTEM_END
'''
BODIES={'Emu/Cell/PPUThread.cpp':PPU_BODY,'Emu/System.cpp':SYSTEM_BODY}


def insertions(text,relative):
    newline='\r\n' if '\r\n' in text else '\n'
    convert=lambda value:value.replace('\n',newline)
    exposures=[]
    for tag,native,definition in UNITS[relative]:
        indent=definition[:len(definition)-len(definition.lstrip('\t'))]
        exposure='\n'+indent+f'static_assert(sizeof(emucap_rpcs3::boot_tags::{tag}::ExposeLocalType<{native}>)>0);'
        exposures.append((convert(definition),convert(exposure)))
    return convert(INCLUDE),convert(ANCHORS[relative]),exposures,convert(BODIES[relative])


def unpatch(text,relative):
    include,anchor,exposures,suffix=insertions(text,relative)
    if text.count(suffix)!=1 or text.count(include)!=1:
        raise SystemExit('conflicting/missing boot-tag include/EOF reader')
    text=text.replace(suffix,'',1)
    for definition,exposure in exposures:
        if text.count(definition+exposure)!=1:
            raise SystemExit('conflicting/missing exact boot-tag local exposure')
        text=text.replace(definition+exposure,definition,1)
    if text.count(include+anchor)!=1:
        raise SystemExit('boot-tag global include anchor changed')
    return text.replace(include+anchor,anchor,1)


def patch(text,relative):
    include,anchor,exposures,suffix=insertions(text,relative)
    if suffix in text:
        unpatch(text,relative)
        return text
    if 'EMUCAP_BOOT_TAGS_' in text or include in text:
        raise SystemExit('conflicting boot-tag overlay')
    original=text
    if text.count(anchor)!=1:
        raise SystemExit('missing/ambiguous boot-tag global include anchor')
    text=text.replace(anchor,include+anchor,1)
    for definition,exposure in exposures:
        if text.count(definition)!=1:
            raise SystemExit('missing/ambiguous exact local native boot-tag definition')
        text=text.replace(definition,definition+exposure,1)
    text+=suffix
    if unpatch(text,relative)!=original:
        raise SystemExit('prior native/Cicero source bytes were not preserved')
    return text


def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if destination==Path('/tmp') or not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('boot-tag overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
        raise SystemExit('native pin mismatch')
    edits=[]
    for relative in UNITS:
        target=destination/relative
        if not target.resolve().is_relative_to(destination):
            raise SystemExit('boot-tag overlay escapes through symlink')
        before=(target if target.exists() else source/'rpcs3'/relative).read_bytes()
        edits.append((target,before,patch(before.decode(),relative).encode()))
    for target,before,after in edits:
        target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or before!=after:target.write_bytes(after)
    print('three exact local native boot-tag ADL exposures/readers; prior overlay bytes preserved; /tmp only')


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)

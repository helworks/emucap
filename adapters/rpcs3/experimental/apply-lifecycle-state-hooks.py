#!/usr/bin/env python3
"""Append exact typed observers for three lifecycle FXOs; /tmp EOF overlays only.

Requires the existing foreign-IDM method-only descriptor accessor first.
No native class layout, HLE body, constructor or destructor is modified.
"""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess
import importlib.util
import sys
sys.dont_write_bytecode=True

PIN = '2d103407f8715a4feff64012bd2d195878965822'
SAVE_DEFINITION = '''struct save_lv2_tag
{
\tatomic_t<bool> saved = false;
\tatomic_t<bool> loaded = false;
};'''
RAW_DEFINITION = '''struct raw_spu_cleanup
{
\traw_spu_cleanup() = default;

\traw_spu_cleanup(const raw_spu_cleanup&) = delete;

\traw_spu_cleanup& operator =(const raw_spu_cleanup&) = delete;

\t~raw_spu_cleanup()
\t{
\t\tstd::memset(spu_thread::g_raw_spu_id, 0, sizeof(spu_thread::g_raw_spu_id));
\t\tspu_thread::g_raw_spu_ctr = 0;
\t\tg_fxo->get<raw_spu_cleanup>(); // Register destructor
\t}
};'''
DEFAULT_DEFINITION = '''struct default_sys_fs_container
{
\tshared_mutex mutex;
\tu32 id   = 0;
\tu32 cap  = 0;
\tu32 used = 0;
};'''
SPECS = (
    ('Emu/Cell/PPUThread.cpp','save_lv2_tag',SAVE_DEFINITION),
    ('Emu/Cell/SPUThread.cpp','raw_spu_cleanup',RAW_DEFINITION),
    ('Emu/Cell/lv2/sys_fs.cpp','default_sys_fs_container',None),
)


def body(native):
    if native == 'save_lv2_tag':
        reader = '''bool read_save_lv2_tag(const void* object,std::span<const ContainerRef>,Words& output,std::string& error) {
  Words words;
  if(object) {
    const auto& tag=*static_cast<const ::save_lv2_tag*>(object);
    words={{"saved",tag.saved.load()},{"loaded",tag.loaded.load()}};
  }
  output=std::move(words);error.clear();return true;
}'''
        function = 'read_save_lv2_tag'
    elif native == 'raw_spu_cleanup':
        reader = '''bool read_raw_spu_cleanup(const void*,std::span<const ContainerRef>,Words& output,std::string& error) {
  static_assert(std::is_empty_v<::raw_spu_cleanup>);
  static_assert(std::size(spu_thread::g_raw_spu_id)==5);
  if(spu_thread::g_raw_spu_ctr.load()!=0) {
    error="unsupported live raw-SPU count dependency of raw_spu_cleanup";return false;
  }
  for(const auto& id:spu_thread::g_raw_spu_id) if(id.load()!=0) {
    error="unsupported nonempty raw-SPU ID dependency of raw_spu_cleanup";return false;
  }
  output.clear();error.clear();return true;
}'''
        function = 'read_raw_spu_cleanup'
    else:
        reader = ''
        function = 'emucap_rpcs3::lifecycle_state::detail::read_default_container'
    return f'''
// EMUCAP_LIFECYCLE_{native}_BEGIN
#include "Emu/IdManager.h"
#include "emucap_rpcs3_lifecycle_state.h"
{('#include "native_fxo_lifetime.h"' if native == 'save_lv2_tag' else '')}
{('namespace emucap_rpcs3::lifecycle_state { bool native_save_entry_gate_enabled_v1() { return native_fxo_lifetime::enabled(); } }' if native == 'save_lv2_tag' else '')}
namespace {{
using namespace emucap_rpcs3::lifecycle_state;
{reader}
[[maybe_unused]] const bool emucap_lifecycle_{native}_registered=[] {{
  register_provider(+[]()->std::array<Binding,2> {{
    using Native=::{native};
    const auto* normal=g_fxo->emucap_idm_descriptor<Native>(false);
    const auto* dynamic=g_fxo->emucap_idm_descriptor<Native>(true);
    const auto name=g_fxo->get_name<Native>();
    return {{Binding{{Family::{native},name,normal,normal->destroy,&{function}}},
             Binding{{Family::{native},name,dynamic,dynamic->destroy,&{function}}}}};
  }});
  return true;
}}();
}}
// EMUCAP_LIFECYCLE_{native}_END
'''


def serializer_frame(text,newline,already=False):
    spec=importlib.util.spec_from_file_location('lifecycle_fxo_outer',
        Path(__file__).with_name('apply-fxo-lifetime-hooks.py'))
    hooks=importlib.util.module_from_spec(spec);spec.loader.exec_module(hooks)
    marker='// EMUCAP_FXO_OUTER_ROOT_V1:ppu_thread::save.lifecycle_tag_v1'
    if already and text.count(marker)!=1:
        raise SystemExit('lifecycle serializer entry gate missing/drifted')
    result,_=hooks.wrap_outer_root(text,
        'void ppu_thread::save(utils::serial& ar)'+newline+'{'+newline,
        'ppu_thread::save.lifecycle_tag_v1')
    include='#include "native_fxo_lifetime.h"'+newline
    anchor='#include "stdafx.h"'+newline
    if result.count(anchor)!=1:raise SystemExit('missing PPU serializer include seam')
    if not already:result=result.replace(anchor,anchor+include,1)
    return result


def patch(text,native,definition):
    newline = '\r\n' if '\r\n' in text else '\n'
    suffix = body(native).replace('\n',newline)
    if definition is not None and text.count(definition.replace('\n',newline)) != 1:
        raise SystemExit('unsupported/missing/ambiguous exact lifecycle type: '+native)
    marker = 'EMUCAP_LIFECYCLE_'+native+'_'
    if text.count(suffix)==1 and text.count(marker)==2:
        return serializer_frame(text,newline,True) if native=='save_lv2_tag' else text
    if marker in text:
        raise SystemExit('conflicting lifecycle observer: '+native)
    result=text+suffix
    if native=='save_lv2_tag':
        result=serializer_frame(result,newline)
    return result


def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('lifecycle overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
        raise SystemExit('native pin mismatch')
    accessor=destination/'util/fixed_typemap.hpp'
    if not accessor.exists() or 'emucap_idm_descriptor' not in accessor.read_text():
        raise SystemExit('apply existing foreign-IDM descriptor-accessor overlay first')
    header_relative='Emu/Cell/lv2/sys_fs.h'
    for header in [source/'rpcs3'/header_relative,destination/header_relative]:
        if header.exists() and header.read_text().count(DEFAULT_DEFINITION)!=1:
            raise SystemExit('unsupported exact default_sys_fs_container fields')
    units=[]
    for relative,native,definition in SPECS:
        original,target=source/'rpcs3'/relative,destination/relative
        if not target.resolve().is_relative_to(destination):
            raise SystemExit('lifecycle TU must remain inside overlay root')
        before=(target if target.exists() else original).read_bytes()
        after=patch(before.decode(),native,definition).encode()
        target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or before!=after:target.write_bytes(after)
        units.append(dict(native=native,original=str(original),overlay=str(target),
                          original_sha256=hashlib.sha256(original.read_bytes()).hexdigest(),
                          overlay_sha256=hashlib.sha256(after).hexdigest()))
    manifest=destination/'lifecycle-state-manifest.json'
    if not manifest.resolve().is_relative_to(destination):raise SystemExit('manifest outside overlay root')
    data=json.dumps(dict(pin=PIN,units=units,layout_change=False),indent=2)+'\n'
    if not manifest.exists() or manifest.read_text()!=data:manifest.write_text(data)
    print('three exact lifecycle FXO observers:',destination)


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)

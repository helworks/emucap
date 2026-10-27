#!/usr/bin/env python3
"""Append two pure typed config FXO readers in /tmp; native headers unchanged."""
from pathlib import Path
import argparse
import subprocess

PIN='2d103407f8715a4feff64012bd2d195878965822'
UNITS={'Emu/RSX/Utils/rsx_utils.cpp':('avconf','rsx::avconf'),
       'Emu/Cell/Modules/cellResc.cpp':('resc','cell_resc_manager')}


def registrar(relative):
    family,native=UNITS[relative]
    return f'''
// EMUCAP video config {family} exact typed EOF reader
#include "Emu/IdManager.h"
#include "emucap_rpcs3_video_config.h"
namespace {{
[[maybe_unused]] const bool emucap_video_{family}_registered=[] {{
  emucap_rpcs3::video_config::register_reader(emucap_rpcs3::video_config::Family::{family},
    +[](emucap_rpcs3::video_config::Words& words,std::string& error) {{
      const bool initialized=g_fxo->is_init();
      const auto* native=initialized?g_fxo->try_get<{native}>():nullptr;
      return emucap_rpcs3::video_config::project_{family}(initialized,native,words,error);
    }});
  return true;
}}();
}}
'''.encode()


def unpatch(data,relative):
    suffix=registrar(relative)
    if not data.endswith(suffix):raise SystemExit('exact video reader EOF suffix missing')
    return data[:-len(suffix)]


def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('video overlay must be under /tmp outside native cache')
    actual=subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()
    if actual!=PIN:raise SystemExit('native pin mismatch: '+actual)
    edits=[]
    for relative in UNITS:
        target=destination/relative
        if not target.resolve().is_relative_to(destination):raise SystemExit('overlay symlink escape')
        before=target.read_bytes() if target.exists() else (source/'rpcs3'/relative).read_bytes()
        marker=('// EMUCAP video config '+UNITS[relative][0]+' exact typed EOF reader').encode()
        if marker in before:
            unpatch(before,relative);continue
        after=before+registrar(relative)
        assert unpatch(after,relative)==before
        edits.append((target,after))
    for target,data in edits:
        target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes(data)
    print('video config EOF readers: 2 native TUs; no header/layout/body changes; pin',actual)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)

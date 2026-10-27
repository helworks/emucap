#!/usr/bin/env python3
"""Whole-native /tmp overlay. All command bodies remain out of line."""
from pathlib import Path
import argparse
from overlay_files import TemporaryOverlay

def apply(root):
    files=TemporaryOverlay(root)
    paths={name:Path('rpcs3/Emu')/rel for name,rel in {
      'ppu':'Cell/PPUThread.cpp','gcm':'Cell/Modules/cellGcmSys.cpp',
      'bridge':'emucap/emucap_rpcs3.cpp'}.items()}
    files.preflight(paths.values());prepared={}
    def edit(text,old,new):
        if text.count(old)!=1:raise SystemExit('HLE command hook missing/ambiguous: '+repr(old[:100]))
        return text.replace(old,new,1)
    for kind,path in paths.items():
        text=files.read_optional(path)
        if text is None:raise SystemExit('missing composed HLE native TU '+str(path))
        marker='// EMUCAP_HLE_COMMAND_OWNERSHIP'
        if marker in text:continue
        text=edit(text,'#include "stdafx.h"\n','#include "stdafx.h"\n#include "native_hle_commands.h"\n'+marker+'\n')
        if kind=='ppu':
            for sig,body in [('void ppu_thread::cmd_push(cmd64 cmd)','\t emucap_commands.producer({cmd});\n'),
                             ('void ppu_thread::cmd_list(std::initializer_list<cmd64> list)','\t emucap_commands.producer(list);\n'),
                             ('void ppu_thread::cmd_pop(u32 count)','')]:
                text=edit(text,sig+'\n{\n',sig+'\n{\n\temucap_rpcs3::native_hle_commands::QueueGuard emucap_commands(*this);\n'+body)
            # Registration can occur while this native child is blocked in
            # admit(). Recheck AFTER every admission, not once at entry.
            text=edit(text,'\t\tif (!emucap_rpcs3::native_scheduler::admit(*this)) return {};\n',
                 '\t\tif (!emucap_rpcs3::native_scheduler::admit(*this)) return {};\n\t\tif (emucap_rpcs3::native_hle_commands::tracked(*this)) return emucap_rpcs3::native_hle_commands::wait(*this);\n')
            text=edit(text,'\t\t\tcmd_pop(), fast_call(opd[0], opd[1]);\n',
                 '\t\t\tcmd_pop(), fast_call(opd[0], opd[1]);\n\t\t\temucap_rpcs3::native_hle_commands::returned(*this);\n')
            text=edit(text,'\t\t\tcmd_pop(), lv2_obj::sleep(*this);\n',
                 '\t\t\tcmd_pop();\n\t\t\tif (emucap_rpcs3::native_hle_commands::tracked(*this)) { ensure(emucap_rpcs3::native_hle_commands::sleep(*this)); }\n\t\t\telse lv2_obj::sleep(*this);\n')
        elif kind=='gcm':
            text=edit(text,'#include "native_hle_commands.h"\n','#include "native_hle_commands.h"\n#include "Emu/Cell/lv2/sys_sync.h"\n')
            signature='error_code _cellGcmInitBody(ppu_thread& ppu, vm::pptr<CellGcmContextData> context, u32 cmdSize, u32 ioSize, u32 ioAddress)\n{\n'
            text=edit(text,signature,signature+'\t// Native VM writers require wait/passive-VM withdrawal; this is NOT an actor ACK.\n\tif (emucap_rpcs3::native_hle_commands::enabled()) lv2_obj::prepare_for_sleep(ppu);\n')
            text=edit(text,'\trender->intr_thread->state -= cpu_flag::stop;\n',
                 '\temucap_rpcs3::native_hle_commands::created(*render,*render->intr_thread);\n\trender->intr_thread->state -= cpu_flag::stop;\n')
        else:
            anchor='\t\tout.push_back(std::move(s));\n'
            text=edit(text,anchor,'''
        if (emucap_rpcs3::native_hle_commands::enabled() && pause_generation_) {
            std::vector<std::pair<std::string,uint64_t>> hle_words;
            std::string hle_error;
            reader_lock hle_lifetimes(id_manager::g_mutex);
            if (emucap_rpcs3::native_hle_commands::capture(pause_generation_,
                [&]{ return g_pause.is_quiescent(pause_generation_); },hle_words,hle_error))
                s.registers.insert(s.registers.end(),hle_words.begin(),hle_words.end());
            else std::fprintf(stderr,"[emucap-native-hle-observe] %s\\n",hle_error.c_str());
        }
'''+anchor)
        prepared[path]=text
    files.commit(prepared)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('root',type=Path);apply(p.parse_args().root)

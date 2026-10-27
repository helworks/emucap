#!/usr/bin/env python3
"""Whole-native private /tmp actor hooks; never apply to the cached SDK."""
from pathlib import Path
import argparse
from overlay_files import TemporaryOverlay

def apply(root):
    fs=TemporaryOverlay(root)
    paths=[Path('Utilities/Thread.h'),Path('rpcs3/Emu/RSX/RSXThread.h'),
           Path('rpcs3/Emu/RSX/RSXThread.cpp'),Path('rpcs3/Emu/RSX/RSXFIFO.cpp'),
           Path('rpcs3/Emu/RSX/NV47/HW/nv406e.cpp'),Path('rpcs3/Emu/emucap/emucap_rpcs3.cpp')]
    fs.preflight(paths);prepared={}
    def edit(text,old,new):
        if text.count(old)!=1:raise SystemExit('RSX turn missing/ambiguous seam: '+repr(old[:120]))
        return text.replace(old,new,1)
    for path in paths:
        text=fs.read_optional(path)
        if text is None:raise SystemExit('missing composed RSX actor input '+str(path))
        marker='// EMUCAP_RSX_LOGICAL_TURN'
        if marker in text:continue
        if path.name=='Thread.h':
            old='\t// Get thread id\n'
            text=edit(text,old,'''    // EMUCAP_RSX_LOGICAL_TURN
    // Pure peeks: unlike thread_ctrl::state(), NEVER execute queued tasks.
    thread_state emucap_peek_state() const noexcept {
        return static_cast<thread_state>(m_sync.load() & 3);
    }
    bool emucap_has_pending_tasks() const noexcept { return m_taskq.observe() != nullptr; }

'''+old)
        elif path.name=='RSXThread.h':
            old='\t\tvirtual void on_task();\n'
            text=edit(text,old,old+'\t\tvoid emucap_on_task_body(); '+marker+'\n')
        else:
            text=edit(text,'#include "stdafx.h"\n','#include "stdafx.h"\n#include "native_rsx_turn.h"\n'+marker+'\n')
            if path.name=='RSXThread.cpp':
                old='\tvoid thread::on_task()\n\t{\n'
                text=edit(text,old,'''    void thread::on_task()
    {
        if (emucap_rpcs3::native_rsx_turn::enabled()) {
            emucap_rpcs3::native_rsx_turn::owner_frame(*this,[this]{ emucap_on_task_body(); });
            return;
        }
        emucap_on_task_body();
    }

    void thread::emucap_on_task_body()
    {
''')
                # Native backend/constant initialization and the existing RunPPU
                # notification precede the park. PPUs are stopped until that
                # notification; no startup local task/FIFO permission leaks past it.
                anchor='\t\t// Wait for startup (TODO)\n'
                text=edit(text,anchor,'\t\tif (!emucap_rpcs3::native_rsx_turn::bootstrap_gate(*this)) return;\n\n'+anchor)
                start=text.index('\t\twhile (!test_stopped())\n\t\t{\n\t\t\t// Wait for external pause events\n')
                end=text.index('\n\t}\n\n\tvoid thread::on_exit()',start)
                old=text[start:end]
                body=old.split('{',1)[1].rsplit('}',1)[0]
                if body.count('return;')!=1:raise SystemExit('changed native RSX loop return shape')
                body=body.replace('return;','return false;')
                new='''        if (emucap_rpcs3::native_rsx_turn::run_owner(*this, [&]() -> bool {
            if (test_stopped()) return false;
'''+body+'''            return true;
        })) return;

'''+old
                text=text[:start]+new+text[end:]
            elif path.name=='RSXFIFO.cpp':
                # Begin BEFORE addr/size publication. Completion occurs only
                # after the actual fill loop has defined the entire retained
                # prefix (including the native bytes_read truncation branch).
                old='\t\t\t\tm_cache_addr = addr & -128;\n'
                text=edit(text,old,'\t\t\t\temucap_rpcs3::native_rsx_turn::cache_fill_begin(*this);\n'+old)
                old='\t\t\t\t}\n\t\t\t}\n\n\t\t\tconst auto ret = read_from_ptr_unsafe<be_t<u32>>(+m_cache[0], addr - m_cache_addr);\n'
                new='\t\t\t\t}\n\t\t\t\temucap_rpcs3::native_rsx_turn::cache_fill_complete(*this);\n\t\t\t}\n\n\t\t\tconst auto ret = read_from_ptr_unsafe<be_t<u32>>(+m_cache[0], addr - m_cache_addr);\n'
                text=edit(text,old,new)
                old='\t\tconst auto cmd = command.reg;\n'
                text=edit(text,old,old+'\t\temucap_rpcs3::native_rsx_turn::command(*this, cmd);\n')
            elif path.name=='nv406e.cpp':
                old='\t\t\tconst u32 addr = get_address(REGS(ctx)->semaphore_offset_406e(), REGS(ctx)->semaphore_context_dma_406e());\n'
                text=edit(text,old,old+'\t\t\temucap_rpcs3::native_rsx_turn::require_label(*RSX(ctx), addr, arg);\n')
            else:
                old='\t\tout.push_back(std::move(s));\n'
                text=edit(text,old,'''
        if (emucap_rpcs3::native_rsx_turn::enabled() && pause_generation_) {
            std::vector<std::pair<std::string,uint64_t>> rsx_words;
            std::string rsx_error;
            if (emucap_rpcs3::native_rsx_turn::capture(pause_generation_,
                [&]{ return g_pause.is_quiescent(pause_generation_); },rsx_words,rsx_error))
                s.registers.insert(s.registers.end(),rsx_words.begin(),rsx_words.end());
            else std::fprintf(stderr,"[emucap-rsx-turn-observe] %s\\n",rsx_error.c_str());
        }
'''+old)
        prepared[path]=text
    fs.commit(prepared)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('root',type=Path);apply(p.parse_args().root)

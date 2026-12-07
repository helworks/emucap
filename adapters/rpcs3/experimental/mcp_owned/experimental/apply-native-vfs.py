"""Exact post-Native/post-owned-replay VFS hooks. No default profile is enabled."""
from pathlib import Path
import argparse

def one(text,old,new):
    if text.count(old)!=1:
        raise ValueError('Native VFS seam differs: '+old[:100])
    return text.replace(old,new,1)

def include(text):
    if '#include "Emu/emucap/native_vfs.h"' in text:raise ValueError("Native VFS hook already applied")
    return one(text,'#include "stdafx.h"\n','#include "stdafx.h"\n#include "Emu/emucap/native_vfs.h"\n')

def ppu(text):
    text=include(text)
    anchor='\t\tfn->fn(*this, {*op}, op, (state || emucap_rpcs3::native_scheduler::enabled()) ? &ppu_ret : fn + 1);\n'
    text=one(text,anchor,
        '\t\tif(emucap_rpcs3::native_vfs::requested()) {\n'
        '\t\t\tconst ppu_opcode_t emucap_vfs_opcode{*op}; // Ordinary Native fetch: no new locks.\n'
        '\t\t\temucap_rpcs3::native_vfs::check_dispatch(*this,fn->fn,[&]() -> ppu_intrp_func_t {\n'
        '\t\t\t\tif(!g_fxo->is_init<ppu_interpreter_rt>())return nullptr;\n'
        '\t\t\t\treturn g_fxo->get<ppu_interpreter_rt>().decode(emucap_vfs_opcode.opcode);\n'
        '\t\t\t},&ppu_fallback);\n'
        '\t\t\tfn->fn(*this,emucap_vfs_opcode,op,(state || emucap_rpcs3::native_scheduler::enabled()) ? &ppu_ret : fn + 1);\n'
        '\t\t} else\n'+anchor)
    text=bootstrap_ppu(text)
    return text+'\nnamespace emucap_rpcs3::native_vfs {\nbool dispatch_guard_installed_v1(){return true;}\n}\n'

def syscalls(text):
    text=include(text)
    start=text.index('extern void ppu_execute_syscall(ppu_thread& ppu, u64 code)\n')
    stop=text.index('extern ppu_intrp_func_t ppu_get_syscall',start)
    segment=text[start:stop]
    anchor='\tif (code < g_ppu_syscall_table.size())\n'
    segment=one(segment,anchor,
       '\tif(!emucap_rpcs3::native_vfs::allowed_syscall(code))\n'
       '\t{\n\t\tuns_func_(ppu,{},vm::_ptr<u32>(ppu.cia),nullptr);return;\n\t}\n'+anchor)
    text=text[:start]+segment+text[stop:]
    text=one(text,'extern ppu_intrp_func_t ppu_get_syscall(u64 code)\n{\n',
       'extern ppu_intrp_func_t ppu_get_syscall(u64 code)\n{\n'
       '\tif(!emucap_rpcs3::native_vfs::allowed_syscall(code))return uns_func_;\n')
    return text+'\nnamespace emucap_rpcs3::native_vfs {\nbool syscall_guard_installed_v1(){return true;}\n}\n'

def bootstrap_loader(text):
    if 'EMUCAP_VFS_BOOTSTRAP_LOADER_V1' in text:raise SystemExit('duplicate Native VFS bootstrap loader hook')
    text=include(text)
    text=one(text,'\t// Module list to load at startup\n',
       '\tif(emucap_rpcs3::native_vfs::requested())emucap_rpcs3::native_vfs::bootstrap_loader_preflight_v1(elf_path,static_cast<u32>(elf.header.e_entry),ar!=nullptr,virtual_load);\n'+
       '\t// Module list to load at startup\n')
    original='\tppu->cmd_push({ppu_cmd::initialize, 0});\n\n\tif (entry == static_cast<u32>(elf.header.e_entry) && !Emu.IsVsh())\n\t{\n\t\t// Set TLS args, call sys_initialize_tls\n\t\tppu->cmd_list\n\t\t({\n\t\t\t{ ppu_cmd::set_args, 4 }, u64{ppu->id}, u64{tls_vaddr}, u64{tls_fsize}, u64{tls_vsize},\n\t\t\t{ ppu_cmd::hle_call, FIND_FUNC(sys_initialize_tls) },\n\t\t});\n\t}\n\n\t// Run start functions\n\tfor (const auto& prx : loaded_modules)\n\t{\n\t\tif (!prx->start)\n\t\t{\n\t\t\tcontinue;\n\t\t}\n\n\t\t// Reset arguments, run module entry point function\n\t\tppu->cmd_list\n\t\t({\n\t\t\t{ ppu_cmd::set_args, 2 }, u64{0}, u64{0},\n\t\t\t{ ppu_cmd::lle_call, prx->start.addr() },\n\t\t});\n\t}\n\n\t// Set command line arguments, run entry function\n\tppu->cmd_list\n\t({\n\t\t{ ppu_cmd::set_args, 8 }, u64{Emu.argv.size()}, u64{argv.addr()}, u64{envp.addr()}, u64{Emu.envp.size()}, u64{ppu->id}, u64{tls_vaddr}, u64{tls_fsize}, u64{tls_vsize},\n\t\t{ ppu_cmd::set_gpr, 11 }, u64{elf.header.e_entry},\n\t\t{ ppu_cmd::set_gpr, 12 }, u64{malloc_pagesize},\n\t\t{ ppu_cmd::entry_call, 0 },\n\t});\n'
    replacement='\t// EMUCAP_VFS_BOOTSTRAP_LOADER_V1\n\tif (emucap_rpcs3::native_vfs::requested())\n\t{\n\t\t// Actual Native loader/main, parser TLS/OPD and queue producer.\n\t\t// No permissive bootstrap phase and no generic HLE admission.\n\t\temucap_rpcs3::native_vfs::bootstrap_publish_v1(*ppu, elf_path,\n\t\t\tstatic_cast<u32>(elf.header.e_entry), entry, loaded_modules.size(),\n\t\t\ttls_vaddr, tls_fsize, tls_vsize, FIND_FUNC(sys_initialize_tls),\n\t\t\t{u64{Emu.argv.size()},u64{argv.addr()},u64{envp.addr()},u64{Emu.envp.size()},\n\t\t\t u64{ppu->id},u64{tls_vaddr},u64{tls_fsize},u64{tls_vsize}},\n\t\t\tmalloc_pagesize, [&]\n\t\t{\n\t\t\t// Exactly the original command stream, one real release publication.\n\t\t\tppu->cmd_list\n\t\t\t({\n\t\t\t\t{ ppu_cmd::initialize, 0 },\n\t\t\t\t{ ppu_cmd::set_args, 4 }, u64{ppu->id}, u64{tls_vaddr}, u64{tls_fsize}, u64{tls_vsize},\n\t\t\t\t{ ppu_cmd::hle_call, FIND_FUNC(sys_initialize_tls) },\n\t\t\t\t{ ppu_cmd::set_args, 8 }, u64{Emu.argv.size()}, u64{argv.addr()}, u64{envp.addr()}, u64{Emu.envp.size()}, u64{ppu->id}, u64{tls_vaddr}, u64{tls_fsize}, u64{tls_vsize},\n\t\t\t\t{ ppu_cmd::set_gpr, 11 }, u64{elf.header.e_entry},\n\t\t\t\t{ ppu_cmd::set_gpr, 12 }, u64{malloc_pagesize},\n\t\t\t\t{ ppu_cmd::entry_call, 0 },\n\t\t\t});\n\t\t});\n\t}\n\telse\n\t{\n\tppu->cmd_push({ppu_cmd::initialize, 0});\n\n\tif (entry == static_cast<u32>(elf.header.e_entry) && !Emu.IsVsh())\n\t{\n\t\t// Set TLS args, call sys_initialize_tls\n\t\tppu->cmd_list\n\t\t({\n\t\t\t{ ppu_cmd::set_args, 4 }, u64{ppu->id}, u64{tls_vaddr}, u64{tls_fsize}, u64{tls_vsize},\n\t\t\t{ ppu_cmd::hle_call, FIND_FUNC(sys_initialize_tls) },\n\t\t});\n\t}\n\n\t// Run start functions\n\tfor (const auto& prx : loaded_modules)\n\t{\n\t\tif (!prx->start)\n\t\t{\n\t\t\tcontinue;\n\t\t}\n\n\t\t// Reset arguments, run module entry point function\n\t\tppu->cmd_list\n\t\t({\n\t\t\t{ ppu_cmd::set_args, 2 }, u64{0}, u64{0},\n\t\t\t{ ppu_cmd::lle_call, prx->start.addr() },\n\t\t});\n\t}\n\n\t// Set command line arguments, run entry function\n\tppu->cmd_list\n\t({\n\t\t{ ppu_cmd::set_args, 8 }, u64{Emu.argv.size()}, u64{argv.addr()}, u64{envp.addr()}, u64{Emu.envp.size()}, u64{ppu->id}, u64{tls_vaddr}, u64{tls_fsize}, u64{tls_vsize},\n\t\t{ ppu_cmd::set_gpr, 11 }, u64{elf.header.e_entry},\n\t\t{ ppu_cmd::set_gpr, 12 }, u64{malloc_pagesize},\n\t\t{ ppu_cmd::entry_call, 0 },\n\t});\n\t}\n'
    return one(text,original,replacement)

def bootstrap_ppu(text):
    if 'EMUCAP_VFS_BOOTSTRAP_QUEUE_V1' in text:raise SystemExit('duplicate Native VFS bootstrap queue hook')
    if text.count('#include "Emu/emucap/native_vfs.h"')!=1:raise ValueError('bootstrap queue requires actual unique Native VFS facade')
    # Before the existing -fno-exceptions caller's GCM QueueGuard constructor.
    for signature,count,values in [
       ('void ppu_thread::cmd_push(cmd64 cmd)','1','&cmd'),
       ('void ppu_thread::cmd_list(std::initializer_list<cmd64> list)','list.size()','list.begin()')]:
        text=one(text,signature+'\n{\n',signature+'\n{\n'+
            '\tif(emucap_rpcs3::native_vfs::requested())emucap_rpcs3::native_vfs::bootstrap_producer_v1(*this,'+values+','+count+');\n')
    # Reservation checks cannot throw across the already-held Native GCM guard.
    text=one(text,'\tconst u32 pos = cmd_queue.push_begin();\n',
        '\tconst u32 pos = cmd_queue.push_begin();\n'+
        '\tif(emucap_rpcs3::native_vfs::requested()&&!emucap_rpcs3::native_vfs::bootstrap_reserved_v1(*this,pos,1))return;\n')
    text=one(text,'\tconst u32 pos = cmd_queue.push_begin(static_cast<u32>(list.size()));\n',
        '\tconst u32 pos = cmd_queue.push_begin(static_cast<u32>(list.size()));\n'+
        '\tif(emucap_rpcs3::native_vfs::requested()&&!emucap_rpcs3::native_vfs::bootstrap_reserved_v1(*this,pos,list.size()))return;\n')
    original='\t\tif (cmd64 result = cmd_queue[cmd_queue.peek()].exchange(cmd64{}))\n\t\t{\n\t\t\treturn result;\n\t\t}\n'
    replacement=(
        '\t\t// EMUCAP_VFS_BOOTSTRAP_QUEUE_V1\n'
        '\t\tif(emucap_rpcs3::native_vfs::requested())\n\t\t{\n'
        '\t\t\tconst u32 emucap_boot_slot=cmd_queue.peek();\n'
        '\t\t\tif(cmd64 result=cmd_queue[emucap_boot_slot].exchange(cmd64{}))\n\t\t\t{\n'
        '\t\t\t\temucap_rpcs3::native_vfs::bootstrap_consume_v1(*this,emucap_boot_slot,result);\n'
        '\t\t\t\treturn result;\n\t\t\t}\n\t\t}\n\t\telse\n'+original)
    text=one(text,original,replacement)
    original='\t\t\tcmd_pop(), ::at32(ppu_function_manager::get(), arg)(*this, {arg}, vm::_ptr<u32>(cia - 4), &ppu_ret);\n'
    replacement=(
       '\t\t\tif(emucap_rpcs3::native_vfs::requested()) {\n\t\t\t\tcmd_pop();\n'
       '\t\t\t\temucap_rpcs3::native_vfs::bootstrap_hle_v1(*this,arg,[&] {\n'
       '\t\t\t\t\t::at32(ppu_function_manager::get(),arg)(*this,{arg},vm::_ptr<u32>(cia-4),&ppu_ret);\n'
       '\t\t\t\t});\n\t\t\t} else\n'+original)
    text=one(text,original,replacement)
    original='\t\t\tcmd_pop(), fast_call(entry_func.addr, entry_func.rtoc, true);\n'
    replacement=(
       '\t\t\tif(emucap_rpcs3::native_vfs::requested()) {\n\t\t\t\tcmd_pop();\n'
       '\t\t\t\temucap_rpcs3::native_vfs::bootstrap_entry_v1(*this,[&] {\n'
       '\t\t\t\t\tfast_call(entry_func.addr,entry_func.rtoc,true);\n'
       '\t\t\t\t});\n\t\t\t} else\n'+original)
    return one(text,original,replacement)

def scoped(text,name,anchor,insertion):
    start=text.index('error_code '+name+'(')
    stop=text.find('\nerror_code ',start+1)
    if stop<0:stop=len(text)
    segment=one(text[start:stop],anchor,insertion+anchor)
    return text[:start]+segment+text[stop:]

def filesystem(text):
    text=include(text)
    text=scoped(text,'sys_fs_open',
       '\tauto [error, ppath, real, file, type] = lv2_file::open(vpath, flags, mode, arg.get_ptr(), size);\n',
       '\tif(emucap_rpcs3::native_vfs::requested()) {\n'
       '\t\tif(arg||size)return CELL_ENOTSUP;\n'
       '\t\treturn emucap_rpcs3::native_vfs::fs_open(ppu,vpath,flags,fd);\n\t}\n')
    anchor='\tconst auto file = idm::get_unlocked<lv2_fs_object, lv2_file>(fd);\n'
    text=scoped(text,'sys_fs_read',anchor,
       '\tif(emucap_rpcs3::native_vfs::requested())return emucap_rpcs3::native_vfs::fs_read(ppu,fd,buf,nbytes,nread);\n')
    text=scoped(text,'sys_fs_close',anchor,
       '\tif(emucap_rpcs3::native_vfs::requested())return emucap_rpcs3::native_vfs::fs_close(ppu,fd);\n')
    return text

def bridge(text):
    import importlib.util
    path=Path(__file__).with_name('apply-native-vfs-preflight.py')
    if not path.exists():path=Path(__file__).parents[2]/'apply-native-vfs-preflight.py'
    spec=importlib.util.spec_from_file_location('vfs_preflight',path)
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    text=include(module.transform(text))
    text=one(text,
       '        return emucap_rpcs3_replay::identity::capture_runtime(content_,out,error);\n',
       '        if(!emucap_rpcs3_replay::identity::capture_runtime(content_,out,error))return false;\n'
       '        return emucap_rpcs3::native_vfs::bind_identity(out,error);\n')
    # The independent SPU preflight may be present before this recipe.
    # Accept only that exact known check; preserve both checks before creation.
    start='void emucap_rpcs3_start(const std::string& content) {\n\temucap_rpcs3_check_vfs_build_v1();\n'
    spu_call='\temucap_rpcs3_check_spu_build_v1();\n'
    if start+spu_call in text:start+=spu_call
    start+='\tif (g_producer) return;\n'
    text=one(text,start,start+
       '\t{std::string error;if(!emucap_rpcs3::native_vfs::initialize(error))throw std::runtime_error(error);}\n')
    text=one(text,'\tg_backend->release_rsx();\n','\tg_backend->release_rsx();\n\temucap_rpcs3::native_vfs::shutdown();\n')
    text=one(text,
       '    bool save_state(std::vector<uint8_t>& bytes, std::string& error) override {\n',
       '    bool save_state(std::vector<uint8_t>& bytes, std::string& error) override {\n'
       '        if(emucap_rpcs3::native_vfs::requested()){error="Native VFS checkpoint journal integration pending";return false;}\n')
    text=one(text,
       '\tbool restart_for_load(const std::vector<uint8_t>& bytes, uint64_t frame, std::string& error) override { return emucap_rpcs3::native_replay::restart(bytes, frame, content_, error); }\n',
       '\tbool restart_for_load(const std::vector<uint8_t>& bytes, uint64_t frame, std::string& error) override { if(emucap_rpcs3::native_vfs::requested()){error="Native VFS checkpoint journal integration pending";return false;} return emucap_rpcs3::native_replay::restart(bytes, frame, content_, error); }\n')
    text=one(text,
       '\t\tif (replay_path && *replay_path) {\n',
       '\t\tif (replay_path && *replay_path) {\n'
       '\t\t\tif(emucap_rpcs3::native_vfs::requested()){error="Native VFS checkpoint journal integration pending";return false;}\n')
    return text

def apply(root):
    root=Path(root)
    jobs=[('rpcs3/Emu/Cell/PPUModule.cpp',bootstrap_loader),
          ('rpcs3/Emu/Cell/PPUThread.cpp',ppu),
          ('rpcs3/Emu/Cell/lv2/lv2.cpp',syscalls),
          ('rpcs3/Emu/Cell/lv2/sys_fs.cpp',filesystem),
          ('rpcs3/Emu/emucap/emucap_rpcs3.cpp',bridge)]
    # Validate ALL seams before publishing any transformed source.
    prepared=[(root/path,transform((root/path).read_text())) for path,transform in jobs]
    for path,text in prepared:path.write_text(text)

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('overlay',type=Path)
    apply(parser.parse_args().overlay)

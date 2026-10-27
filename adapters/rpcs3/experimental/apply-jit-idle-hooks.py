#!/usr/bin/env python3
"""Idle-only JIT provenance/consumers and 256-map observer; /tmp overlay only."""
from pathlib import Path
import argparse,hashlib,importlib.util,json,subprocess,sys
PIN='2d103407f8715a4feff64012bd2d195878965822'
NS='emucap_rpcs3::jit_idle::'

BODY=r'''
// EMUCAP_JIT_IDLE_BEGIN
#include <shared_mutex>
namespace emucap_rpcs3::jit_idle {
namespace {
template<class T> Identities native_identity() {
  const auto* normal=g_fxo->emucap_idm_descriptor<T>(false);
  const auto* dynamic=g_fxo->emucap_idm_descriptor<T>(true);
  static_assert(std::is_const_v<std::remove_pointer_t<decltype(normal)>>);
  return {{{g_fxo->get_name<T>(),normal,normal->destroy},
           {g_fxo->get_name<T>(),dynamic,dynamic->destroy}}};
}
}
bool capture(const FrozenBoundary& b,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view;view.current_static=g_cfg.core.ppu_decoder==ppu_decoder_type::_static;
  if(!view.current_static){error="idle JIT requires actual current static PPU decoder";return false;}
  view.allocator_present=g_fxo->is_init<jit_core_allocator>();
  if(view.allocator_present) {
    view.allocator=std::addressof(g_fxo->get<jit_core_allocator>());
    view.allocator_id=native_identity<jit_core_allocator>();
    if(!eligible(Family::allocator,view.allocator,view.allocator_id,error))return false;
    // No thread_count or semaphore value read: these are inaccessible to this
    // supported profile's guest execution, not guest numerical state.
  }
#ifdef LLVM_AVAILABLE
  std::array<std::shared_lock<shared_mutex>,256> locks;
  view.manager_present=g_fxo->is_init<jit_module_manager>();
  if(view.manager_present) {
    auto& manager=g_fxo->get<jit_module_manager>();
    static_assert(std::tuple_size_v<decltype(manager.buckets)> == 256);
    view.manager=std::addressof(manager);view.manager_id=native_identity<jit_module_manager>();
    if(!eligible(Family::manager,view.manager,view.manager_id,error))return false;
    for(std::size_t i=0;i<locks.size();++i) {
      locks[i]=std::shared_lock<shared_mutex>(manager.buckets[i].mutex,std::try_to_lock);
      if(!locks[i].owns_lock()){error="native JIT bucket writer remains held outside idle lifetime lease";return false;}
    }
    const auto& immutable=manager;
    for(const auto& bucket:immutable.buckets)view.bucket_sizes.push_back(bucket.map.size());
  }
#endif
  State state;if(!project(view,b,state,error))return false;
  if(g_cfg.core.ppu_decoder!=ppu_decoder_type::_static||!valid_boundary(b,error)) {
    error="JIT idle profile/lifetime generation changed during capture";return false;
  }
  output=std::move(state);error.clear();return true;
}
}
void emucap_jit_idle_allocator_birth(const jit_core_allocator* source) noexcept {
  std::string error;
  emucap_rpcs3::jit_idle::born(emucap_rpcs3::jit_idle::Family::allocator,source,
    g_cfg.core.ppu_decoder==ppu_decoder_type::_static,
    emucap_rpcs3::jit_idle::native_identity<jit_core_allocator>(),error);
}
#ifdef LLVM_AVAILABLE
namespace {
void emucap_jit_idle_manager_birth(const jit_module_manager* source) noexcept {
  std::string error;
  emucap_rpcs3::jit_idle::born(emucap_rpcs3::jit_idle::Family::manager,source,
    g_cfg.core.ppu_decoder==ppu_decoder_type::_static,
    emucap_rpcs3::jit_idle::native_identity<jit_module_manager>(),error);
}
}
#endif
// EMUCAP_JIT_IDLE_END
'''


def once(text,old,new):
    if new in text:return text
    if text.count(old)!=1:raise SystemExit('native JIT anchor missing/ambiguous: '+old[:100])
    return text.replace(old,new,1)


def patch(text):
    if '// EMUCAP_JIT_IDLE_BEGIN' in text:return text
    text=once(text,'#include "stdafx.h"\n','#include "stdafx.h"\n#include "emucap_rpcs3_jit_idle.h"\n')
    allocator='struct jit_core_allocator\n{'
    text=once(text,allocator,'struct jit_core_allocator;\nvoid emucap_jit_idle_allocator_birth(const jit_core_allocator*) noexcept;\n'+allocator)
    text=once(text,'\tstatic s16 limit()\n',f'\tjit_core_allocator() {{ emucap_jit_idle_allocator_birth(this); }}\n\t~jit_core_allocator() {{ {NS}ActivityScope activity({NS}Activity::teardown); {NS}retired({NS}Family::allocator,this); }}\n\n\tstatic s16 limit()\n')
    manager='\tstruct jit_module_manager\n\t{'
    text=once(text,manager,'\tstruct jit_module_manager;\n\tvoid emucap_jit_idle_manager_birth(const jit_module_manager*) noexcept;\n'+manager)
    anchor='\t\tstd::array<bucket_t, 256> buckets;'
    text=once(text,anchor,anchor+f'\n\n\t\tjit_module_manager() noexcept(std::is_nothrow_default_constructible_v<decltype(buckets)>) {{ emucap_jit_idle_manager_birth(this); }}\n\t\t~jit_module_manager() {{ {NS}ActivityScope activity({NS}Activity::teardown); {NS}retired({NS}Family::manager,this); }}')
    for anchor in ('\t\tbucket_t& get_bucket(std::string_view sv)\n\t\t{',
                   '\t\tjit_module& get(const std::string& name)\n\t\t{',
                   '\t\tvoid remove(const std::string& name) noexcept\n\t\t{'):
        text=once(text,anchor,anchor+f'\n\t\t\t{NS}used({NS}Family::manager,this);')
    anchor='\t\t\tif (s == thread_state::destroying_context)\n\t\t\t{'
    text=once(text,anchor,anchor+f'\n\t\t\t\t{NS}ActivityScope activity({NS}Activity::teardown);\n\t\t\t\t{NS}used({NS}Family::manager,this);')
    sem='g_fxo->get<jit_core_allocator>().sem'
    if text.count(sem)!=3:raise SystemExit('native JIT allocator direct-consumer inventory changed')
    text=text.replace(sem,f'{NS}compiler_access(g_fxo->get<jit_core_allocator>()).sem')
    # Entry after LLVM gates; no marking of ordinary static PPU initialization.
    anchor='extern void ppu_precompile(std::vector<std::string>& dir_queue, std::vector<ppu_module<lv2_obj>*>* loaded_modules, bool is_fast_compilation)\n{\n\tif (g_cfg.core.ppu_decoder != ppu_decoder_type::llvm)\n\t{\n\t\treturn;\n\t}'
    text=once(text,anchor,anchor+f'\n\t{NS}ActivityScope emucap_jit_scan({NS}Activity::scan);')
    anchor='\t// Link table\n\tstatic const std::unordered_map<std::string, u64> s_link_table'
    text=once(text,anchor,f'\t{NS}ActivityScope emucap_jit_compile({NS}Activity::compiler);\n\n'+anchor)
    # Finalize's LLVM-only path and every retained compiler worker body.
    start=text.index('void ppu_finalize(');end=text.index('extern void ppu_precompile',start)
    fragment=text[start:end];anchor='\t// Get cache path for this executable'
    fragment=once(fragment,anchor,f'\t{NS}ActivityScope emucap_jit_finalize({NS}Activity::teardown);\n'+anchor)
    text=text[:start]+fragment+text[end:]
    anchor='\t\t\tvoid operator()()\n\t\t\t{'
    text=once(text,anchor,anchor+f'\n\t\t\t\t{NS}ActivityScope emucap_jit_worker({NS}Activity::compiler);')
    return text+BODY


OUTPUTS=('rpcs3/util/fixed_typemap.hpp','rpcs3/stdafx.h',
         'rpcs3/Emu/IdManager.h','rpcs3/Emu/Cell/PPUThread.cpp',
         'jit-idle-manifest.json')


def output_paths(source,destination):
    # Preflight the complete write set before even creating an overlay directory.
    # Existing staged headers/CPPs may be SDK symlinks, including parent dirs.
    try:
        source,destination=source.resolve(),destination.resolve()
        temporary=Path('/tmp').resolve()
        if (destination==temporary or not destination.is_relative_to(temporary)
                or source.is_relative_to(destination) or destination.is_relative_to(source)):
            raise SystemExit('JIT idle overlay must be strictly under /tmp outside native checkout')
        if not destination.parent.is_dir():
            raise SystemExit('JIT idle overlay parent must already exist')
        targets={relative:destination/relative for relative in OUTPUTS}
        for target in targets.values():
            resolved=target.resolve()
            if resolved==destination or not resolved.is_relative_to(destination):
                raise SystemExit('JIT idle output escapes overlay: '+str(target))
            if target.exists() and not target.is_file():
                raise SystemExit('JIT idle output is not a file: '+str(target))
            for parent in target.parents:
                if not parent.resolve().is_relative_to(destination):
                    raise SystemExit('JIT idle output parent escapes overlay: '+str(parent))
                if parent.exists() and not parent.is_dir():
                    raise SystemExit('JIT idle output parent is not a directory: '+str(parent))
                if parent==destination:break
        return source,destination,targets
    except (OSError,RuntimeError) as error:
        raise SystemExit('JIT idle output path cannot be validated: '+str(error)) from error


def descriptor_overlay(source,targets):
    fixed=targets['rpcs3/util/fixed_typemap.hpp']
    before=(fixed if fixed.exists() else source/'rpcs3/util/fixed_typemap.hpp').read_text()
    if 'emucap_idm_descriptor' not in before:
        spec=importlib.util.spec_from_file_location('foreign_recipe',Path(__file__).with_name('apply-foreign-idm-hooks.py'))
        module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
        anchor='\t\t// Obtain object pointer (may be uninitialized memory)\n'
        after=once(before,anchor,module.ACCESSOR+'\n'+anchor)
        if after.replace(module.ACCESSOR+'\n','',1)!=before:raise SystemExit('descriptor accessor changed native fields')
        fixed.parent.mkdir(parents=True,exist_ok=True);fixed.write_text(after)
    for relative in ('rpcs3/stdafx.h','rpcs3/Emu/IdManager.h'):
        target=targets[relative]
        if not target.exists():target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes((source/relative).read_bytes())


def apply(source,destination):
    source,destination,targets=output_paths(source,destination)
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:raise SystemExit('native pin mismatch')
    descriptor_overlay(source,targets)
    relative='rpcs3/Emu/Cell/PPUThread.cpp';original=source/relative;target=targets[relative]
    before=(target if target.exists() else original).read_text();after=patch(before)
    target.parent.mkdir(parents=True,exist_ok=True)
    if not target.exists() or target.read_text()!=after:target.write_text(after)
    targets['jit-idle-manifest.json'].write_text(json.dumps(dict(pin=PIN,original_sha256=hashlib.sha256(original.read_bytes()).hexdigest(),overlay_sha256=hashlib.sha256(after.encode()).hexdigest(),layout_change=False,only_idle=True),indent=2)+'\n')
    print('JIT idle: exact ctor/descriptor provenance, all native consumers invalidated, 256 real bucket read locks; /tmp only')


if __name__=='__main__':
    sys.dont_write_bytecode=True
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)

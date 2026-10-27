#!/usr/bin/env python3
"""Append pure typed VM-global readers to defining TUs in a /tmp overlay.

Apply after foreign-IDM hooks. Existing overlay content, including EOF
registrars, is preserved. No native data, vtable or class layout changes.
"""
from pathlib import Path
import argparse,hashlib,json,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
MEMORY=r'''
// EMUCAP_VM_GLOBALS_MEMORY_BEGIN
#include "emucap_rpcs3_vm_globals.h"
namespace emucap_rpcs3::vm_globals {
bool capture_memory(const FrozenBoundary& b,const ResolveContainer& resolve,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  if(!g_fxo->is_init<sys_memory_address_table>())return project_memory(false,{}, {},b,output,error);
  const auto& table=g_fxo->get<sys_memory_address_table>();
  std::unique_lock lock(g_fxo->get<sys_memory_address_table>().mutex,std::try_to_lock);
  if(!lock.owns_lock()){error="memory allocation table mutex is held outside frozen lease";return false;}
  std::vector<AllocationRef> refs(std::size(table.addrs));
  for(std::size_t i=0;i<refs.size();++i) {
    if(const auto* container=table.addrs[i].load()) {
      if(!resolve){error="memory container resolver missing";return false;}
      const auto id=resolve(container);
      if(!id){error="memory allocation references an unknown container";return false;}
      refs[i]={true,*id};
    }
  }
  const std::array<std::uint32_t,2> secondary{
    atomic_storage<u32>::load(table.secondary_areas[0]),atomic_storage<u32>::load(table.secondary_areas[1])};
  return project_memory(true,refs,secondary,b,output,error);
}
}
// EMUCAP_VM_GLOBALS_MEMORY_END
'''
VM=r'''
// EMUCAP_VM_GLOBALS_VM_BEGIN
#include "emucap_rpcs3_vm_globals.h"
namespace emucap_rpcs3::vm_globals {
bool capture_vm(const FrozenBoundary& b,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  const bool present=g_fxo->is_init<sys_vm_global_t>();
  const std::uint32_t total=present?g_fxo->get<sys_vm_global_t>().total_vsize.load():0;
  static_assert(sys_vm_t::id_count==16);
  std::array<std::uint32_t,sys_vm_t::id_count> ids;
  for(std::size_t i=0;i<ids.size();++i)ids[i]=sys_vm_t::g_ids[i].load();
  return project_vm(present,total,ids,b,output,error);
}
}
// EMUCAP_VM_GLOBALS_VM_END
'''
def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('VM globals overlay must be under /tmp outside native checkout')
    assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==PIN
    units=[]
    for relative,body,marker in [('Emu/Cell/lv2/sys_memory.cpp',MEMORY,'MEMORY'),('Emu/Cell/lv2/sys_vm.cpp',VM,'VM')]:
        original=source/'rpcs3'/relative;target=destination/relative
        text=(target if target.exists() else original).read_text()
        if body not in text:
            assert 'EMUCAP_VM_GLOBALS_'+marker+'_BEGIN' not in text,'conflicting VM globals overlay'
            text+=body
        target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or target.read_text()!=text:target.write_text(text)
        units.append({'original':str(original),'overlay':str(target),'include_original_parent':str(original.parent),
                      'original_sha256':hashlib.sha256(original.read_bytes()).hexdigest()})
    (destination/'vm-globals-manifest.json').write_text(json.dumps({'pin':PIN,'units':units,'layout_change':False},indent=2)+'\n')
    print('typed VM allocation globals overlay:',destination)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('destination',type=Path)
    a=p.parse_args();apply(a.source,a.destination)

#!/usr/bin/env python3
"""Real static-worker -> SPU recipe composition, NoEH guard runtime; explicit CPU body fixture."""
from pathlib import Path
import argparse,ast,importlib.util,re,subprocess,sys,tempfile
parser=argparse.ArgumentParser();parser.add_argument('--adapter',type=Path,default=Path(__file__).resolve().parents[1]);parser.add_argument('--recipe',type=Path);parser.add_argument('--composed',type=Path);args=parser.parse_args()
A=args.adapter.resolve();recipe=args.recipe or A/'experimental/apply-native-spu-vertical-hooks.py'
sys.path.insert(0,str(A/'experimental'))
spec=importlib.util.spec_from_file_location('actual_static_workers',A/'experimental/apply-static-worker-hooks.py');workers=importlib.util.module_from_spec(spec);spec.loader.exec_module(workers)
tree=ast.parse(recipe.read_text());node=next(n for n in ast.walk(tree) if isinstance(n,ast.FunctionDef) and n.name=='cpu')
ns={};exec(compile(ast.Module(body=[node],type_ignores=[]),str(recipe),'exec'),ns)
actor='\n\temucap_rpcs3::ThreadActor emucap_actor(get_class() == thread_class::rsx ? nullptr : emucap_rpcs3_pause_coordinator());\n\tif (!emucap_actor) return;'
pattern=r'if \(emucap_rpcs3::native_profile::requested\(\)[^\n]+\n\s+fmt::throw_exception\("Private static profile: SPU execution has no Native Core scheduler"\);\n\s+cpu_task\(\);'
header=r"""
#pragma once
enum class thread_class {ppu,spu};
extern bool profile;extern const char* mode;
namespace emucap_rpcs3::native_profile {bool requested();}
namespace emucap_rpcs3::native_spu_vertical {bool enabled();}
namespace fmt {[[noreturn]]void throw_exception(const char*);}
struct Cpu {thread_class kind;unsigned calls=0;thread_class get_class(){return kind;}void cpu_task(){++calls;}void dispatch();};
"""
main=r"""
#include "fixture.h"
#include "emucap_rpcs3_spu_vertical_policy.h"
#include <stdexcept>
#include <cstdio>
bool profile=false;const char* mode=nullptr;
namespace emucap_rpcs3::native_profile {bool requested(){return profile;}}
namespace emucap_rpcs3::native_spu_vertical {bool enabled(){return emucap_rpcs3::spu_vertical_policy::resolve(mode,true)==1;}}
namespace fmt {[[noreturn]]void throw_exception(const char* message){throw std::runtime_error(message);}}
int main(){unsigned checks=0,failures=0;
for(bool selected:{false,true})for(auto kind:{thread_class::ppu,thread_class::spu})for(bool active:{false,true}){
 profile=selected;mode=active?"mailbox-dma-exit-v1":nullptr;Cpu cpu{kind};bool caught=false;
 try{cpu.dispatch();}catch(const std::runtime_error& error){caught=true;if(std::string(error.what())!="Private static profile: SPU execution has no Native Core scheduler")++failures;}
 const bool refused=selected&&kind==thread_class::spu&&!active;
 ++checks;if(caught!=refused)++failures;
 ++checks;if(cpu.calls!=(refused?0u:1u))++failures;
}
std::printf("composed SPU dispatch checks=%u failures=%u; NoEH caller, explicit cpu_task fixture\n",checks,failures);
return failures?1:0;}
"""
with tempfile.TemporaryDirectory(prefix='spu-static-compose-') as tmp:
 d=Path(tmp);cpu=d/'rpcs3/Emu/CPU/CPUThread.cpp';cpu.parent.mkdir(parents=True)
 cpu.write_text('#include "stdafx.h"\nvoid cpu_thread::operator()() {\n'+actor+'\n\t\t\tcpu_task();\n}\n')
 for relative in ('rpcs3/Emu/GDB.cpp','rpcs3/Emu/Cell/SPUCommonRecompiler.cpp'):
  p=d/relative;p.parent.mkdir(parents=True,exist_ok=True);p.write_text('#include "stdafx.h"\n')
 bridge=d/'rpcs3/Emu/emucap/emucap_rpcs3.cpp';bridge.parent.mkdir(parents=True)
 bridge.write_text('#include "stdafx.h"\n\t\tboot_ready_ = true;\n\t\t\ts.registers.emplace_back("observation.timer_worker_words_count", g_native_observation->timer_worker_words_count);\n')
 # Same production order as check-native.py: static worker recipe first;
 # final SPU CPU transform consumes that exact earlier refusal afterward.
 workers.apply(d);old=cpu.read_text();start=old.index('void cpu_thread::operator()() {\n')+len('void cpu_thread::operator()() {')
 end=old.index('\n}\n',start);new=ns['cpu'](old[start:end])
 before=re.findall(pattern,old);after=re.findall(pattern,new);assert len(before)==len(after)==1
 if args.composed:assert after==re.findall(pattern,args.composed.read_text()),'fixture recipe chain guard differs from final actual builder source'
 (d/'fixture.h').write_text(header);(d/'main.cpp').write_text(main)
 for label,guard,want in [('old-static-worker',before[0],1),('composed-spu-mode',after[0],0)]:
  source=d/(label+'.cpp');source.write_text('#include "fixture.h"\nvoid Cpu::dispatch(){\n'+guard+'\n}\n')
  subprocess.run(['c++','-std=c++20','-fno-exceptions','-c',str(source),'-o',str(d/(label+'.o'))],check=True)
  subprocess.run(['c++','-std=c++20','-fexceptions','-I'+str(A/'host'),str(d/'main.cpp'),str(d/(label+'.o')),'-o',str(d/label)],check=True)
  result=subprocess.run([str(d/label)]);assert result.returncode==want,(label,result.returncode)
print('PASS real static-profile/SPU composition RED/GREEN; no Native CPU admission or Guest proof')

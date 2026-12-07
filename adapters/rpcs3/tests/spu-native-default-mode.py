#!/usr/bin/env python3
"""Run the actual generated branch replacements in NoEH callers with explicit Native stubs."""
from pathlib import Path
import ast,json,subprocess,sys,tempfile
root=Path(__file__).resolve().parents[1]
recipe=Path(sys.argv[1]) if len(sys.argv)>1 else root/'experimental/apply-native-spu-vertical-hooks.py'
tree=ast.parse(recipe.read_text());replacements={}
for node in ast.walk(tree):
 if isinstance(node,ast.Call) and isinstance(node.func,ast.Attribute) and node.func.attr=='replace' and len(node.args)>=2:
  if all(isinstance(x,ast.Constant) and isinstance(x.value,str) for x in node.args[:2]):
   old,new=[x.value for x in node.args[:2]]
   if old in ('spu_runtime::g_escape(&spu);','spu_runtime::g_escape(this);','\t\t\tppu.state.wait(state);'):replacements[old]=new
assert len(replacements)==3
constructor=next(n.value.splitlines()[0] for n in ast.walk(tree) if isinstance(n,ast.Constant) and isinstance(n.value,str) and 'Causal SPU hooks require actual static decoder' in n.value)
escape=replacements['spu_runtime::g_escape(&spu);']
method=replacements['spu_runtime::g_escape(this);']
join=replacements['\t\t\tppu.state.wait(state);']
header=r"""
#pragma once
#include <cstdint>
enum class spu_decoder_type { _static, other };struct Config {struct Core {spu_decoder_type spu_decoder;} core;};extern Config g_cfg;
namespace fmt {[[noreturn]]void throw_exception(const char*);}
void constructor_guard();
struct Spu;struct Ppu;
extern unsigned escapes,joins,waits;extern const char* mode;
namespace emucap_rpcs3::native_scheduler {bool enabled();}
namespace emucap_rpcs3::native_spu_vertical {bool enabled();[[noreturn]]void reject_escape(Spu&);bool join_wait(Ppu&);}
namespace spu_runtime {void g_escape(Spu*);}
struct State {void wait(int);};struct Ppu {State state;};
struct Spu {void method();};
void common_escape(Spu&);int group_join(Ppu&);
"""
caller='#include "fixture.h"\nvoid common_escape(Spu& spu){'+escape+'}\nvoid Spu::method(){'+method+'}\nint group_join(Ppu& ppu){int state=0;'+join+'return 0;}\nvoid constructor_guard(){'+constructor+'}\n'
main=r"""
#include "fixture.h"
#include "emucap_rpcs3_spu_vertical_policy.h"
#include <iostream>
#include <stdexcept>
Config g_cfg{{spu_decoder_type::other}};namespace fmt {[[noreturn]]void throw_exception(const char* what){throw std::runtime_error(what);}}
unsigned escapes=0,joins=0,waits=0;const char* mode=nullptr;
namespace emucap_rpcs3::native_scheduler {bool enabled(){return true;}}
namespace emucap_rpcs3::native_spu_vertical {
bool enabled(){return spu_vertical_policy::resolve(mode,true)==1;}
[[noreturn]]void reject_escape(Spu&){throw std::runtime_error("active escape rejected");}
bool join_wait(Ppu&){++joins;return true;}
}
namespace spu_runtime {void g_escape(Spu*){++escapes;}}
void State::wait(int){++waits;}
int main(){try{
 unsigned checks=0;auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("default-mode Native fallback failed");};
 Spu spu;Ppu ppu;constructor_guard();check(true);
 common_escape(spu);check(escapes==1);spu.method();check(escapes==2);
 check(group_join(ppu)==0);check(waits==1&&joins==0);
 mode="mailbox-dma-exit-v1";bool baddecoder=false;try{constructor_guard();}catch(const std::runtime_error&){baddecoder=true;}check(baddecoder);g_cfg.core.spu_decoder=spu_decoder_type::_static;constructor_guard();check(true);
 for(unsigned which=0;which<2;++which){bool caught=false;try{if(which)spu.method();else common_escape(spu);}catch(const std::runtime_error&){caught=true;}check(caught&&escapes==2);}
 check(group_join(ppu)==0);check(waits==1&&joins==1);
 std::cout<<"PASS "<<checks<<" real generated escape/join NoEH branch checks; Native stubs explicit\n";
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}}
"""
with tempfile.TemporaryDirectory(prefix='spu-default-mode-') as tmp:
 tmp=Path(tmp);(tmp/'fixture.h').write_text(header);(tmp/'caller.cpp').write_text(caller);(tmp/'main.cpp').write_text(main)
 host=root/'host'
 if not (host/'emucap_rpcs3_spu_vertical_policy.h').exists():host=root/'profile/host'
 commands=[['c++','-std=c++20','-fno-exceptions','-c',str(tmp/'caller.cpp'),'-o',str(tmp/'caller.o')],
 ['c++','-std=c++20','-fexceptions','-I'+str(host),str(tmp/'main.cpp'),str(tmp/'caller.o'),'-o',str(tmp/'test')]]
 for command in commands:subprocess.run(command,check=True)
 result=subprocess.run([str(tmp/'test')]);raise SystemExit(result.returncode)

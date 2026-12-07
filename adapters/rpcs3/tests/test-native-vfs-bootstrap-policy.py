#!/usr/bin/env python3
"""Hermetic callback/ABI regression. No SDK, continuation harness or Guest required."""
from pathlib import Path
import ast,hashlib,json,shutil,subprocess,tempfile
ADAPTER=Path(__file__).resolve().parents[1]
OWNED=ADAPTER/'experimental/mcp_owned/experimental'
facade=OWNED/'native_vfs.h';impl=OWNED/'native_vfs_bootstrap_impl.h';builder=ADAPTER/'experimental/check-native.py'
def block(text,anchor):
 start=text.index(anchor);at=text.index('{',start);depth=1;end=at+1
 while depth:
  if text[end]=='{':depth+=1
  elif text[end]=='}':depth-=1
  end+=1
 if text[end:end+1]==';':end+=1
 return text[start:end]
callback=block(facade.read_text(),'struct NativeCallV1')
abi_definition=block(impl.read_text(),'extern "C" {')
node=next(x for x in ast.parse(builder.read_text()).body if isinstance(x,ast.FunctionDef) and x.name=='native_vfs_plan')
ns={};exec(compile(ast.Module(body=[node],type_ignores=[]),str(builder),'exec'),ns)
ABI='native-loader-main-hle-queue21-v1';LITERAL='EMUCAP_RPCS3_VFS_BOOTSTRAP_ABI:'+ABI
flags=['--native-vfs','--native-mcp','--static-profile','--fxo-lifetime','--private-input','--rsx-turns','--cold-controller','--private-nousb']
assert ns['native_vfs_plan']([])['bootstrap_abi'] is None
selected=ns['native_vfs_plan'](flags)
assert selected['bootstrap_abi']==ABI and selected['bootstrap_abi_literal']==LITERAL
compiler=shutil.which('g++');assert compiler,'Linux g++ required for real NoEH/EH regression'
with tempfile.TemporaryDirectory(prefix='native-vfs-bootstrap-policy-') as td:
 root=Path(td)
 (root/'callback.h').write_text('#include <functional>\n#include <memory>\n#include <type_traits>\n'+callback+'\nusing Callback=NativeCallV1;\n')
 (root/'noeh.cpp').write_text(r"""#include "callback.h"
extern bool conversion_noexcept,force_error;
extern int sink;
extern void invoke_eh(Callback);
extern void error_eh();
void call_noeh(){
 int a=1,b=2,c=3,d=4,e=5,f=6,g=7,h=8;
 auto large=[&a,&b,&c,&d,&e,&f,&g,&h]{sink=a+b+c+d+e+f+g+h;if(force_error)error_eh();};
 conversion_noexcept=noexcept(Callback(large));invoke_eh(large);
}
""")
 (root/'eh.cpp').write_text('#include "callback.h"\n'+abi_definition+r"""
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <new>
#include <stdexcept>
std::atomic<unsigned> allocs{0};
bool conversion_noexcept=false,force_error=false;
int sink=0;unsigned caught=0;
std::mutex cleanup_probe; // Fixture-only EH cleanup resource, no production metadata lease.
void* operator new(std::size_t n){++allocs;if(auto* p=std::malloc(n))return p;throw std::bad_alloc();}
void operator delete(void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}
void error_eh(){throw std::runtime_error("EH error");}
void invoke_eh(Callback body){std::unique_lock resource(cleanup_probe);try{body();}catch(...){++caught;throw;}}
void call_noeh();
int main(){
 allocs=0;call_noeh();const auto count=allocs.load();
 if(count||!conversion_noexcept||sink!=36)return 1;
 force_error=true;try{call_noeh();return 2;}catch(const std::runtime_error&){}
 if(caught!=1||!cleanup_probe.try_lock())return 3;
 cleanup_probe.unlock();
 std::printf("allocations=%u conversion_noexcept=%d eh_caught=%u\n",count,conversion_noexcept,caught);
}
""")
 common=['-std=c++23','-ffunction-sections','-fdata-sections','-I'+str(root)]
 commands=[[compiler,*common,'-fno-exceptions','-c',str(root/'noeh.cpp'),'-o',str(root/'noeh.o')],
 [compiler,*common,'-fexceptions','-pthread','-Wl,--gc-sections',str(root/'eh.cpp'),str(root/'noeh.o'),'-o',str(root/'test')]]
 for command in commands:subprocess.run(command,check=True)
 run=subprocess.run([str(root/'test')],text=True,capture_output=True,check=True)
 assert run.stdout.strip()=='allocations=0 conversion_noexcept=1 eh_caught=1',run.stdout
 assert (LITERAL.encode()+b'\0') in (root/'test').read_bytes(),'strong ABI data was discarded'
 print(run.stdout.strip())
 print(json.dumps({'passed':True,'scope':'actual maintained callback/ABI bodies; NoEH conversion and EH fixture cleanup only, no Native Guest/lifetime proof',
  'sources':{str(x):hashlib.sha256(x.read_bytes()).hexdigest() for x in (facade,impl,builder)}}))

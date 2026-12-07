from pathlib import Path
import importlib.util,json,os,subprocess,tempfile
root=Path(__file__).resolve().parents[1]
def load(path,name):
 spec=importlib.util.spec_from_file_location(name,path);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m
vfs=load(root/'experimental/apply-native-vfs-preflight.py','real_vfs_preflight')
spu=load(root/'experimental/apply-native-spu-preflight.py','spu_preflight')
builder=load(root/'experimental/spu_vertical_builder.py','spu_builder')
base='''#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <iostream>
int entered=0;
void emucap_rpcs3_start(const std::string& content) {
 (void)content;++entered;
}
int main(){try{emucap_rpcs3_start("test");std::cout<<"entered="<<entered;return 0;}
catch(const std::exception&e){std::cout<<"rejected:"<<e.what()<<";entered="<<entered;return 11;}}
'''
checks=0
def check(value,why):
 global checks
 checks+=1
 if not value:raise AssertionError(why)
first=spu.transform(vfs.transform(base));second=vfs.transform(spu.transform(base))
for source in (first,second):
 check(source.count(vfs.START+vfs.CALL+spu.CALL)==1,'VFS call adjacency/order')
 check(vfs.transform(source)==source,'VFS idempotency after SPU composition')
 check(spu.transform(source)==source,'SPU idempotency after VFS composition')
 check(vfs.transform(spu.transform(vfs.transform(source)))==source,'repeated builder composition')
flags=sorted(builder.REQUIRED|{'--native-spu-vertical'})
check(builder.validate_options([])==(False,False),'default disabled, no source access')
check(builder.validate_options(flags)==(True,False),'full source pipeline accepted')
for flag in builder.REQUIRED:
 try:builder.validate_options([x for x in flags if x!=flag]);raise AssertionError('missing required flag accepted')
 except ValueError:checks+=1
for invalid in [[],['--native-spu-vertical'],[*flags,'--native-spu-vertical-sdk','--link'],[*flags,'--native-spu-vertical-sdk','--native-vfs-sdk']]:
 if not invalid:continue
 try:builder.validate_options(invalid);raise AssertionError('invalid builder opt-in accepted')
 except ValueError:checks+=1
records=[]
with tempfile.TemporaryDirectory(prefix='spu-preflight-') as temporary:
 tmp=Path(temporary);src=tmp/'start.cpp';src.write_text(first)
 for abi in (False,True):
  binary=tmp/('with-abi' if abi else 'without-abi')
  subprocess.run(['c++','-std=c++20','-Wall','-Wextra','-Werror',*(['-DEMUCAP_RPCS3_NATIVE_SPU_VERTICAL_V1=1'] if abi else []),str(src),'-o',str(binary)],check=True)
  cases=[(None,False,0),('',True,11),('invalid',True,11),('mailbox-dma-exit-v1',False,11),('mailbox-dma-exit-v1',True,0 if abi else 11)]
  for mode,profile,wanted in cases:
   environment=dict(os.environ)
   for name in ['EMUCAP_RPCS3_NATIVE_SPU_VERTICAL','EMUCAP_RPCS3_NATIVE_PROFILE','EMUCAP_RPCS3_NATIVE_SCHEDULER',
    'EMUCAP_RPCS3_VFS_PROFILE','EMUCAP_RPCS3_VFS_BASE','EMUCAP_RPCS3_VFS_HANDOFF']:environment.pop(name,None)
   if mode is not None:environment['EMUCAP_RPCS3_NATIVE_SPU_VERTICAL']=mode
   if profile:
    environment['EMUCAP_RPCS3_NATIVE_PROFILE']='static-ppu-spu-v2'
    environment['EMUCAP_RPCS3_NATIVE_SCHEDULER']='development-static-ppu'
   result=subprocess.run([str(binary)],env=environment,capture_output=True,text=True)
   check(result.returncode==wanted,(abi,mode,profile,result.stdout))
   check(('entered=1' if wanted==0 else 'entered=0') in result.stdout,'preflight before entry')
   records.append({'compiled_abi':abi,'mode':mode,'static_profile':profile,'returncode':result.returncode,'output':result.stdout})
print(json.dumps({'checks':checks,'cases':records,'scope':'synthetic common entry + real source transforms/builder validation, no Native Guest'},indent=2))

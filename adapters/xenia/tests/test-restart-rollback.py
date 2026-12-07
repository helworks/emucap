"""Exercise the actual restart_for_load body with real POSIX environment/file/exec.
No emulator or guest is substituted for a Native proof. The concrete failure is
an unsuccessful exec leaking replay/generation environment into the live process.
"""
from pathlib import Path
import argparse,hashlib,json,os,subprocess,tempfile
HERE=Path(__file__).resolve().parent
parser=argparse.ArgumentParser();parser.add_argument('--evidence',type=Path,required=True);parser.add_argument('--source',type=Path);args=parser.parse_args()
out=args.evidence.resolve();out.mkdir(parents=True,exist_ok=False)
source=args.source if args.source else HERE.parent/'host/emucap_xenia.cpp';common=HERE.parent.parent/'_common/emucap_producer.cpp'
def body(text,signature):
 start=text.index(signature);at=text.index('{',start);depth=1;end=at+1
 while depth:
  if text[end]=='{':depth+=1
  elif text[end]=='}':depth-=1
  end+=1
 return text[start:end],start,end
native,start,end=body(source.read_text(),'bool restart_for_load(')
native=native.replace(' override {',' {',1)
writer,wstart,wend=body(common.read_text(),'bool write_file_atomic(')
before=r"""
#include "emucap_xenia_replay.h"
#include "emucap_xenia_digest.h"
#include <array>
#include <optional>
#include <fstream>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
// A linker fault seam fails one actual setenv call; all other calls and execs
// remain real POSIX operations. Production has no injection hook.
int fail_setenv_stage=0;
extern "C" int __real_setenv(const char*,const char*,int);
extern "C" int __wrap_setenv(const char* name,const char* value,int overwrite){
 if(fail_setenv_stage && (std::strcmp(name,"EMUCAP_XENIA_REPLAY")==0 ||
    std::strcmp(name,"EMUCAP_XENIA_RESTARTS")==0 || std::strcmp(name,"EMUCAP_GENERATION_HOME")==0)){
  if(--fail_setenv_stage==0){errno=ENOMEM;return -1;}
 }
 return __real_setenv(name,value,overwrite);
}
// Observe the actual mkdtemp result and seed an unrelated sibling. This is
// a linker-only test seam; directory creation and atomic writer remain real.
std::string last_profile;
extern "C" char* __real_mkdtemp(char*);
extern "C" char* __wrap_mkdtemp(char* pattern){
 char* result=__real_mkdtemp(pattern);
 if(result && std::string(result).find("/restart-")!=std::string::npos){
  last_profile=result;
  std::ofstream sibling(last_profile+".replay",std::ios::binary);
  sibling<<"unrelated-sibling-sentinel";
 }
 return result;
}
std::string contents(const std::string& path){
 std::ifstream file(path,std::ios::binary);
 return std::string((std::istreambuf_iterator<char>(file)),{});
}
using emucap_xenia_replay::ReplayEvent;
using emucap_xenia_replay::decode_log;
namespace emucap_producer {
inline unsigned current_pid(){return static_cast<unsigned>(getpid());}
"""
middle=r"""
}
class Backend {
public:
 std::string content_="/fixture/real content.xex";
"""
after=r"""
};
int checks=0,failures=0;
void check(bool value,const char* reason){++checks;if(!value){++failures;std::cerr<<"FAIL "<<reason<<"\n";}}
std::optional<std::string> env(const char* name){const char* value=getenv(name);return value?std::optional<std::string>(value):std::nullopt;}
int main(int argc,char** argv){
 const char* names[]={"EMUCAP_XENIA_REPLAY","EMUCAP_XENIA_RESTARTS","EMUCAP_GENERATION_HOME"};
 if(argc==3 && std::string(argv[1])=="--rom"){
  if(std::string(argv[2])!="/fixture/real content.xex")return 80;
  if(!env(names[0])||!env(names[1])||!env(names[2]))return 81;
  if(*env(names[1])!="42")return 82;
  if(*env(names[0])!=*env(names[2])+"/state.replay")return 83;
  if(contents(*env(names[2])+".replay")!="unrelated-sibling-sentinel")return 85;
  std::ifstream file(*env(names[0]),std::ios::binary);std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});
  uint64_t frame=0,digest=0;std::vector<ReplayEvent> log;std::string error;
  if(!decode_log(bytes,frame,digest,log,error)||frame!=9||digest!=0x123456789ull)return 84;
  return 0;
 }
 char tmp[]="/tmp/xenia-restart-rollback-XXXXXX";if(!mkdtemp(tmp))return 2;
 const std::string base=tmp,missing=base+"/missing-executable";
 setenv("EMUCAP_XENIA_BASE_HOME",base.c_str(),1);
 setenv("EMUCAP_XENIA_WRAPPER",missing.c_str(),1);
 const auto payload=emucap_xenia_replay::encode_log(9,0x123456789ull,{{2,0,0x1000,{}}});
 Backend backend;std::string error;
 for(int mode=0;mode<3;++mode){
  if(mode==0){setenv(names[0],"/prior/replay",1);setenv(names[1],"41",1);setenv(names[2],"/prior/generation",1);}
  if(mode==1)for(auto name:names)unsetenv(name);
  if(mode==2){setenv(names[0],"",1);setenv(names[1],"0",1);setenv(names[2],"",1);}
  std::array<std::optional<std::string>,3> before={env(names[0]),env(names[1]),env(names[2])};
  check(!backend.restart_for_load(payload,9,error),"missing executable rejects restore");
  check(!error.empty(),"exec failure reports error");
  for(size_t i=0;i<3;++i)check(env(names[i])==before[i],"exec failure preserves exact prior environment");
  check(backend.content_=="/fixture/real content.xex","exec failure preserves backend content");
  check(contents(last_profile+".replay")=="unrelated-sibling-sentinel","restart journal never replaces unrelated sibling");
 }
 const auto prior=std::array<std::optional<std::string>,3>{env(names[0]),env(names[1]),env(names[2])};
 check(!backend.restart_for_load(payload,8,error),"outer frame mismatch rejected");
 for(size_t i=0;i<3;++i)check(env(names[i])==prior[i],"parse/frame rejection has no environment effects");
 setenv(names[1],"41",1);setenv("EMUCAP_XENIA_WRAPPER",argv[0],1);
 pid_t child=fork();if(child==0){std::string why;backend.restart_for_load(payload,9,why);_exit(90);}
 int status=0;check(child>0&&waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0,"real exec receives exact argv and new replay/profile environment");
 for(int stage=1;stage<=3;++stage){
  pid_t fault=fork();
  if(fault==0){
   setenv(names[0],"/prior/replay",1);setenv(names[1],"41",1);setenv(names[2],"/prior/generation",1);
   setenv("EMUCAP_XENIA_WRAPPER",argv[0],1);
   std::array<std::optional<std::string>,3> before={env(names[0]),env(names[1]),env(names[2])};
   fail_setenv_stage=stage;
   std::string why;
   if(backend.restart_for_load(payload,9,why)||why.empty())_exit(91);
   for(size_t i=0;i<3;++i)if(env(names[i])!=before[i])_exit(92);
   _exit(0); // Returning proves no exec reached the success witness branch.
  }
  int fault_status=0;
  check(fault>0&&waitpid(fault,&fault_status,0)==fault&&WIFEXITED(fault_status)&&WEXITSTATUS(fault_status)==0,
        "each failed environment update rejects before exec and restores all prior values");
 }
 std::cout<<"restart_checks="<<checks<<" failures="<<failures<<"\n";
 return failures?1:0;
}
"""
cpp=out/'actual-restart.cpp';cpp.write_text(before+writer+middle+native+after)
command=[os.environ.get('CXX','c++'),'-std=c++17','-Wall','-Wextra','-Werror','-g0','-Wl,--wrap=setenv','-Wl,--wrap=mkdtemp','-I'+str(HERE.parent/'host'),str(cpp),'-o',str(out/'test')]
subprocess.run(command,check=True)
run=subprocess.run([str(out/'test')],text=True,capture_output=True)
(out/'stdout.log').write_text(run.stdout);(out/'stderr.log').write_text(run.stderr)
receipt={'passed':run.returncode==0,'exit_code':run.returncode,'scope':'actual maintained restart body with real POSIX exec/env/profile/file operations; no Native Guest proof',
 'sources':{str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in [source,common,HERE.parent/'host/emucap_xenia_replay.h',HERE.parent/'host/emucap_xenia_digest.h']},
 'extraction':{'restart':[start,end],'atomic_write':[wstart,wend]},'command':command,'stdout':run.stdout,'stderr':run.stderr}
(out/'receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print(run.stdout,end='');print(run.stderr,end='');raise SystemExit(run.returncode)

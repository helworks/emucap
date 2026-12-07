"""Compile the actual Vita restart method and Common atomic writer with POSIX failure probes.

The Native EmuEnv/Backend shell is a fixture. The restart body, replay codec,
scheduler owner and file writer are real source; exec targets a guaranteed
missing file. Only environment-call failures/errno are injected.
"""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess
import tempfile

root=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser()
parser.add_argument('--source',type=Path,default=root/'host/emucap_vita3k.cpp')
parser.add_argument('--report',type=Path)
args=parser.parse_args()
source=args.source.read_text()
start=source.index('    bool restart_for_load(')
end=source.index('\n\tbool capture(',start)
method=source[start:end]
common=(root.parent/'_common/emucap_producer.cpp').read_text()
start=common.index('bool write_file_atomic(')
end=common.index('\n}\n',start)+3
writer=common[start:end]
preamble=r'''
#include "emucap_vita_replay.h"
#include "emucap_vita_scheduler.h"
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <csignal>
using emucap_vita_replay::Event;
static unsigned set_calls=0,unset_calls=0,exec_calls=0,checks=0,failures=0;
static std::set<unsigned> fail_set,fail_unset;
static bool dirty_errno=false;
static std::string exec_path,exec_replay,exec_count,exec_home,exec_option,exec_content;
static void require(bool ok,const char* why) {
    ++checks;if(!ok){++failures;std::fprintf(stderr,"FAIL %s\n",why);}
}
static int observed_setenv(const char* name,const char* value,int overwrite) {
    ++set_calls;
    if(fail_set.contains(set_calls)){errno=set_calls==2?ENOMEM:EACCES;return -1;}
    int result=::setenv(name,value,overwrite);
    if(dirty_errno)errno=EAGAIN;
    return result;
}
static int observed_unsetenv(const char* name) {
    ++unset_calls;
    if(fail_unset.contains(unset_calls)){errno=EACCES;return -1;}
    int result=::unsetenv(name);
    if(dirty_errno)errno=EAGAIN;
    return result;
}
static std::string env_value(const char* name) {
    const char* value=std::getenv(name);return value?value:"<absent>";
}
static int observed_execl(const char* file,const char* arg0,...) {
    ++exec_calls;exec_path=file;exec_replay=env_value("EMUCAP_VITA3K_REPLAY");
    exec_count=env_value("EMUCAP_VITA3K_RESTARTS");exec_home=env_value("EMUCAP_GENERATION_HOME");
    va_list ap;va_start(ap,arg0);
    const char* option=va_arg(ap,const char*);const char* content=va_arg(ap,const char*);
    const char* sentinel=va_arg(ap,const char*);va_end(ap);
    exec_option=option;exec_content=content;
    // The path lives in this test's private directory and is never created.
    return ::execl(file,arg0,option,content,sentinel);
}
namespace emucap_producer {
static int current_pid(){return ::getpid();}
'''
shell=r'''
}
struct BackendShell {
    virtual bool restart_for_load(const std::vector<uint8_t>&,uint64_t,std::string&)=0;
    virtual ~BackendShell()=default;
};
#define setenv observed_setenv
#define unsetenv observed_unsetenv
#define execl observed_execl
class VitaBackend final:public BackendShell {
    std::string content_="fixture.vpk";
public:
'''
tail=r'''
};
#undef setenv
#undef unsetenv
#undef execl
static void sentinel_write(const std::string& path) {
    std::ofstream file(path,std::ios::binary);file<<"operator-checkpoint";file.close();
}
static std::string sentinel_read(const std::string& path) {
    std::ifstream file(path,std::ios::binary);return std::string((std::istreambuf_iterator<char>(file)),{});
}
int main(int argc,char** argv) {
    if(argc!=3)return 2;
    const std::string mode=argv[1],temp=argv[2],base=temp+"/base",wrapper=temp+"/missing-wrapper";
    const char* keys[]={"EMUCAP_VITA3K_REPLAY","EMUCAP_VITA3K_RESTARTS","EMUCAP_GENERATION_HOME"};
    bool absent=mode=="exec-absent"||mode=="rollback-unset";
    bool empty=mode=="exec-empty";
    for(const char* key:keys) {
        if(absent)::unsetenv(key);else ::setenv(key,empty?"":"previous-value",1);
    }
    if(!absent&&!empty)::setenv(keys[1],"7",1);
    ::setenv("EMUCAP_VITA3K_WRAPPER",wrapper.c_str(),1);
    ::setenv("EMUCAP_VITA3K_BASE_HOME",base.c_str(),1);
    if(mode=="missing-wrapper")::unsetenv("EMUCAP_VITA3K_WRAPPER");
    if(mode=="empty-wrapper")::setenv("EMUCAP_VITA3K_WRAPPER","",1);
    if(mode=="missing-base")::unsetenv("EMUCAP_VITA3K_BASE_HOME");
    std::filesystem::create_directories(base);
    if(mode=="create-error") {
        std::ofstream file(temp+"/base-file");file<<"occupied";file.close();
        ::setenv("EMUCAP_VITA3K_BASE_HOME",(temp+"/base-file").c_str(),1);
    }
    const std::string home=base+"/restart-8",sibling=home+".replay",target=temp+"/target";
    std::string sentinel,link_path,link_target;
    if(mode=="collision-dir") {
        std::filesystem::create_directory(home);sentinel=home+"/operator.checkpoint";sentinel_write(sentinel);
    } else if(mode=="collision-file") {
        sentinel=home;sentinel_write(sentinel);
    } else if(mode=="collision-dir-link") {
        std::filesystem::create_directory(target);sentinel=target+"/operator.checkpoint";sentinel_write(sentinel);
        std::filesystem::create_directory_symlink(target,home);link_path=home;link_target=target;
    } else if(mode=="collision-file-link") {
        sentinel=target;sentinel_write(sentinel);
        std::filesystem::create_symlink(target,home);link_path=home;link_target=target;
    } else if(mode=="collision-dangling-link") {
        std::filesystem::create_symlink(target,home);link_path=home;link_target=target;
    } else if(mode=="sibling-file") {
        sentinel=sibling;sentinel_write(sentinel);
    } else if(mode=="sibling-link") {
        sentinel=target;sentinel_write(sentinel);
        std::filesystem::create_symlink(target,sibling);link_path=sibling;link_target=target;
    }
    if(mode=="write-error") {
        // Real stdio write/flush failure inside the newly exclusive profile.
        if(std::signal(SIGXFSZ,SIG_IGN)==SIG_ERR)return 3;
        const rlimit limit{0,0};if(setrlimit(RLIMIT_FSIZE,&limit)!=0)return 3;
    }
    if(mode=="install-1")fail_set={1};
    if(mode=="install-2")fail_set={2};
    if(mode=="install-3")fail_set={3};
    if(mode=="rollback-set")fail_set={4};
    if(mode=="rollback-unset")fail_unset={1};
    if(mode=="install-and-rollback")fail_set={2,3};
    if(mode=="errno-exec"||mode=="errno-install")dirty_errno=true;
    if(mode=="errno-install")fail_set={2};
    const std::set<std::string> modes={"exec-existing","exec-absent","exec-empty","errno-exec",
        "install-1","install-2","install-3","errno-install","rollback-set","rollback-unset",
        "install-and-rollback","bad-payload","frame-mismatch","missing-wrapper","empty-wrapper",
        "missing-base","create-error","write-error","collision-dir","collision-file","collision-dir-link",
        "collision-file-link","collision-dangling-link","sibling-file","sibling-link"};
    if(!modes.contains(mode))return 2;
    std::vector<std::optional<std::string>> before;
    for(const char* key:keys) {
        const char* value=std::getenv(key);before.push_back(value?std::optional<std::string>(value):std::nullopt);
    }
    std::vector<uint8_t> payload=emucap_vita_replay::encode(5,77,{{0,0,0x4000,{}}});
    if(mode=="bad-payload")payload={1,2,3};
    std::string error;
    emucap_vita::Scheduler owner(true);owner.ready(41,100);owner.enter(41);owner.enter(41);
    VitaBackend backend;
    bool ok=backend.restart_for_load(payload,mode=="frame-mismatch"?6:5,error);
    require(!ok,"failed restart must return false");
    require(owner.current()==41,"failed restart retained physical scheduler owner");
    owner.leave(41);require(owner.current()==41,"failed restart retained recursive owner depth");owner.leave(41);
    bool failed_rollback=mode=="rollback-set"||mode=="rollback-unset"||mode=="install-and-rollback";
    if(!failed_rollback) {
        for(size_t i=0;i<before.size();++i) {
            const char* current=std::getenv(keys[i]);
            require((current!=nullptr)==before[i].has_value(),"environment presence restored");
            if(current&&before[i])require(*before[i]==current,"environment value restored exactly");
        }
    } else {
        require(error.find("environment rollback failed")!=std::string::npos,"rollback failure is explicit");
        if(mode=="rollback-set")require(set_calls==6,"all three rollback variables attempted after set failure");
        if(mode=="rollback-unset")require(unset_calls==3,"all three rollback variables attempted after unset failure");
        if(mode=="install-and-rollback")require(set_calls==5,"all rollback variables attempted after partial install");
    }
    bool install_failure=mode.starts_with("install-")||mode=="errno-install";
    bool exec_failure=mode.starts_with("exec-")||mode=="errno-exec"||mode.starts_with("rollback-")||mode.starts_with("sibling-");
    if(install_failure) {
        require(exec_calls==0,"no exec after partial environment install");
        require(error.find("restart environment")!=std::string::npos,"environment install error identified");
        const char* reason=mode=="install-1"||mode=="install-3"?std::strerror(EACCES):std::strerror(ENOMEM);
        require(error.find(reason)!=std::string::npos,"original setenv errno retained across rollback");
    } else if(exec_failure) {
        require(exec_calls==1,"one real exec attempt");
        require(error.find(std::strerror(ENOENT))!=std::string::npos,"original exec errno retained across rollback");
        require(exec_path==wrapper&&exec_option=="--rom"&&exec_content=="fixture.vpk","original exec arguments preserved");
        const std::string next=absent||empty?"1":"8";
        require(exec_count==next&&exec_home==base+"/restart-"+next,"prepared profile and count at exec");
        require(exec_replay==exec_home+"/restart.replay","prepared replay path inside exclusive profile at exec");
        std::ifstream file(exec_replay,std::ios::binary);
        std::vector<uint8_t> actual((std::istreambuf_iterator<char>(file)),{});
        require(actual==payload,"actual Common atomic writer published exact replay bytes");
    } else {
        require(exec_calls==0,"rejected input/preparation never reaches exec");
        require(set_calls==0&&unset_calls==0,"rejected input/preparation never mutates environment");
        require(!error.empty(),"rejected input/preparation reports a cause");
    }
    if(!sentinel.empty())require(sentinel_read(sentinel)=="operator-checkpoint","preexisting checkpoint bytes preserved");
    if(!link_path.empty()) {
        require(std::filesystem::is_symlink(link_path),"preexisting symlink preserved");
        if(std::filesystem::is_symlink(link_path))require(std::filesystem::read_symlink(link_path).string()==link_target,"preexisting symlink target preserved");
    }
    if(mode.starts_with("collision-"))require(!std::filesystem::exists(sibling),"rejected profile publishes no sibling journal");
    if(mode=="collision-dangling-link")require(!std::filesystem::exists(target),"dangling link target not created");
    std::printf("%s mode=%s checks=%u failures=%u exec=%u set=%u unset=%u\n",
        failures?"RED":"PASS",mode.c_str(),checks,failures,exec_calls,set_calls,unset_calls);
    return failures?1:0;
}
'''
modes=['exec-existing','exec-absent','exec-empty','errno-exec','install-1','install-2','install-3',
       'errno-install','rollback-set','rollback-unset','install-and-rollback','bad-payload',
       'frame-mismatch','missing-wrapper','empty-wrapper','missing-base','create-error','write-error','collision-dir','collision-file','collision-dir-link',
       'collision-file-link','collision-dangling-link','sibling-file','sibling-link']
results=[]
with tempfile.TemporaryDirectory(prefix='vita-restart-test-') as temporary:
    directory=Path(temporary)
    cpp=directory/'probe.cpp'
    cpp.write_text(preamble+writer+shell+method+tail)
    binary=directory/'probe'
    subprocess.run(['c++','-std=c++23','-pthread','-Wall','-Wextra','-Werror',
                    '-I',str(root/'host'),str(cpp),'-o',str(binary)],check=True)
    for mode in modes:
        work=directory/mode;work.mkdir()
        result=subprocess.run([str(binary),mode,str(work)],capture_output=True,text=True)
        print(result.stdout.strip(),flush=True)
        if result.stderr:print(result.stderr.strip(),flush=True)
        results.append({'mode':mode,'exit_code':result.returncode,'stdout':result.stdout,'stderr':result.stderr})
report={'passed':all(x['exit_code']==0 for x in results),'modes':len(results),'results':results,
        'source':str(args.source),'source_sha256':hashlib.sha256(args.source.read_bytes()).hexdigest(),
        'common_writer_sha256':hashlib.sha256(writer.encode()).hexdigest(),
        'method_sha256':hashlib.sha256(method.encode()).hexdigest(),
        'scope':'Real restart body/Common writer/replay codec/scheduler; Native shell fixture; actual ENOENT exec and injected env failures. No Guest or full-SDK claim.'}
if args.report:args.report.write_text(json.dumps(report,indent=2))
if not report['passed']:raise SystemExit(1)
print('PASS Vita restart transaction',len(results),'modes')

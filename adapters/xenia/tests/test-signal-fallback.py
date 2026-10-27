"""The actual unhandled synchronous fault fallback must terminate by signal."""
import os
from pathlib import Path
import subprocess,tempfile
here=Path(__file__).resolve().parent
source=(here.parent/'work/xenia-canary/src/xenia/base/exception_handler_posix.cc').read_text()
sig='static void EmucapUnhandledNativeSignal(int signal_number) {'
assert sig in source,'missing unhandled-native-signal fail-closed fallback'
begin=source.index(sig);start=begin+len(sig);i=start;depth=1
while depth:
 if source[i]=='{':depth+=1
 elif source[i]=='}':depth-=1
 i+=1
function=source[begin:i]
callback=source[source.index('static void ExceptionHandlerCallback('):source.index('void ExceptionHandler::Install(')]
assert 'EmucapUnhandledNativeSignal(signal_number);' in callback,'fallback is not wired to rejected exceptions'
text='''#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <cassert>
#include <cstdio>
'''+function+'''
static void unhandled(int sig,siginfo_t*,void*){EmucapUnhandledNativeSignal(sig);}
int main(){
 pid_t child=fork();assert(child>=0);
 if(!child){
  rlimit core{0,0};setrlimit(RLIMIT_CORE,&core);
  struct sigaction action{};action.sa_sigaction=unhandled;action.sa_flags=SA_SIGINFO;sigemptyset(&action.sa_mask);
  assert(sigaction(SIGSEGV,&action,nullptr)==0);
  *static_cast<volatile int*>(nullptr)=1;
  _exit(0);
 }
 int status=0;assert(waitpid(child,&status,0)==child);
 assert(WIFSIGNALED(status) && WTERMSIG(status)==SIGSEGV);
 std::puts("emucap_xenia_signal_fallback_test: ok");
}
'''
with tempfile.TemporaryDirectory(prefix='xenia-signal-test-') as d:
 cpp=Path(d)/'test.cpp';out=Path(d)/'test';cpp.write_text(text)
 subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-O0','-Wall','-Wextra','-Werror',str(cpp),'-o',str(out)],check=True)
 subprocess.run([str(out)],check=True)

"""Exercise the real patched Linux recursive mutex with the production scheduler."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
here=Path(__file__).resolve().parent
root=Path(sys.argv[1]) if len(sys.argv)>1 else here.parent/'work/xenia-canary'
header=(root/'src/xenia/base/mutex.h').read_text()
source=(root/'src/xenia/base/mutex.cc').read_text()
start=header.index('class alignas(4096) xe_global_mutex',header.index('#elif XE_PLATFORM_LINUX'))
klass=header[start:header.index('\n};',start)+3]
start=source.index('namespace xe {')
guards=source[start:source.index('#if XE_PLATFORM_WIN32 == 1 &&',start)]
start=source.index('#elif XE_PLATFORM_LINUX == 1 && XE_ENABLE_FAST_LINUX_MUTEX == 1')
start=source.index('namespace {',start)
functions=source[start:source.index('// xe_fast_mutex implementation (non-recursive)',start)]
before='''#include "emucap_xenia_scheduler.h"
#include <atomic>
#include <cassert>
#include <thread>
#include <mutex>
#include <vector>
#include <pthread.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <immintrin.h>
#define XE_LIKELY(v) (v)
#define XE_ARCH_AMD64 1
#define XE_LINUX_MUTEX_SPINCOUNT 128
'''
after='''
} // namespace xe
int main(){
  setenv("EMUCAP_XENIA_DETERMINISTIC","1",1);
  auto& s=emucap_xenia::Scheduler::Global();
  s.Register(1,0,8,true);s.Register(2,0,8,true);
  xe::xe_global_mutex native;
  std::vector<int> order;
  std::thread a([&]{s.Enter(1);
    {
      std::unique_lock<xe::xe_global_mutex> outer(native);
      std::unique_lock<xe::xe_global_mutex> inner(native);
      assert(native.try_lock());s.Poll(256);order.push_back(1);
      native.unlock();inner.unlock();assert(s.Owns());order.push_back(2);
    }
    order.push_back(4);s.Exit(1);
  });
  std::thread b([&]{s.Enter(2);assert(native.try_lock());order.push_back(3);native.unlock();s.Exit(2);});
  a.join();b.join();assert((order==std::vector<int>{1,2,3,4}));
  std::puts("emucap_xenia_native_mutex_test: ok");
}
'''
with tempfile.TemporaryDirectory(prefix='xenia-native-mutex-') as temp:
    cpp=Path(temp)/'test.cpp';binary=Path(temp)/'test'
    cpp.write_text(before+guards+klass+'\n'+functions+after)
    subprocess.run([os.environ.get('CXX','c++'),'-std=c++17','-Wall','-Wextra','-Werror','-pthread',
                    '-I'+str(here.parent/'host'),str(cpp),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)

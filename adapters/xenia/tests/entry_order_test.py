"""Exercise the actual patched XThread::Execute prefix against guest callback side effects.

The remaining guest interpreter/JIT invocation is outside this boundary test. The hook blocks
on an explicit resume, so neither elapsed host time nor thread arrival order decides the result.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / 'src/xenia/kernel/xthread.cc').read_text()
begin = source.index('void XThread::Execute() {')
end = source.index('  uint32_t address;', begin)
prefix = source[begin:end] + '}\n'
assert prefix.count('g_emucap_thread_entry_hook();') == 1, 'controlled-start hook is missing'

before = r'''
#include "emucap_xenia_scheduler.h"
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>
#define XELOGKERNEL(...)
std::atomic<int> guest_memory{0};
std::vector<int> callbacks;
class XThread;
struct Kernel {
  void OnThreadExecute(XThread*) { guest_memory = 1; callbacks.push_back(1); }
} kernel;
void (*g_emucap_thread_entry_hook)() = nullptr;
class XThread {
 public:
  bool main_thread_ = true;
  uint32_t thread_id_ = 1;
  Kernel* kernel_state() { return &kernel; }
  void DeliverAPCs() { guest_memory = 2; callbacks.push_back(2); }
  void Execute();
};
std::mutex mutex;
std::condition_variable cv;
bool entered = false, resume = false;
void freeze() {
  std::unique_lock<std::mutex> lock(mutex);
  entered = true;
  cv.notify_all();
  cv.wait(lock, [] { return resume; });
}
'''
after = r'''
int main() {
  XThread thread;
  g_emucap_thread_entry_hook = freeze;
  std::thread worker([&] { thread.Execute(); });
  int frozen_memory;
  {
    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [] { return entered; });
    frozen_memory = guest_memory.load();
    resume = true;
    cv.notify_all();
  }
  worker.join();
  if (frozen_memory != 0) {
    std::fprintf(stderr, "guest callbacks wrote memory before the controlled start: %d\n",
                 frozen_memory);
    return 1;
  }
  if (guest_memory != 2 || callbacks != std::vector<int>{1, 2}) return 2;

  // Neither an unmanaged launch nor a secondary thread should enter the main-thread gate.
  callbacks.clear(); guest_memory = 0;
  g_emucap_thread_entry_hook = nullptr;
  thread.Execute();
  if (guest_memory != 2 || callbacks != std::vector<int>{1, 2}) return 3;
  int unexpected = 0;
  static int* unexpected_ptr;
  unexpected_ptr = &unexpected;
  callbacks.clear(); guest_memory = 0;
  g_emucap_thread_entry_hook = [] { ++*unexpected_ptr; };
  thread.main_thread_ = false;
  thread.Execute();
  if (unexpected || guest_memory != 2 || callbacks != std::vector<int>{1, 2}) return 4;
  std::puts("emucap_xenia_entry_test: ok");
}
'''
with tempfile.TemporaryDirectory(prefix='emucap-xenia-entry-') as tmp:
    cpp = Path(tmp) / 'entry.cpp'
    exe = Path(tmp) / 'entry'
    cpp.write_text(before + prefix + after)
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-pthread', '-I'+str(Path(__file__).resolve().parent.parent/'host'), str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

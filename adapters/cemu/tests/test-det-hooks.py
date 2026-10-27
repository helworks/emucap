"""Compile exact hook function bodies; demonstrate baseline failures and patched passes."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

ADAPTER = Path(__file__).resolve().parents[1]
SOURCE = ADAPTER / 'work/Cemu'
PIN = 'a6fb0a48eb437a8a41c13b782ac8ae0433bf8f98'
HOOKS = [ADAPTER / 'host/apply-hooks.py', ADAPTER / 'host/apply-det-hooks.py']


def function(source, name):
    match = re.search(r'(?:void|IOS_ERROR) ' + name + r'\([^;]*?\)\s*\{', source)
    assert match, name
    start = match.end() - 1
    level = 1
    end = start + 1
    while level:
        level += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[match.start():end]


VSYNC = r'''
#include <cstdint>
using HRTick = uint64_t;
using uint64 = uint64_t;
bool deterministic = true, s_usingHostDrivenVSync = false;
int starts = 0, events = 0;
HRTick s_lastHostVsync = 0;
bool emucap_det_enabled() { return deterministic; }
bool LatteTiming_IsUsingHostDrivenVSync() { return s_usingHostDrivenVSync; }
HRTick LatteTime_CalculateTimeBetweenVSync() { return 100; }
struct HighResolutionTimer {
  static HighResolutionTimer now() { return {}; }
  HRTick getTick() { return 1000; }
};
void LatteTiming_NotifyHostVSync();
void VsyncDriver_startThread(void(*)()) { starts++; }
void LatteTiming_signalVsync() { events++; }
'''
VSYNC_MAIN = r'''
int main() {
  LatteTiming_EnableHostDrivenVSync();
  if (starts || s_usingHostDrivenVSync) return 1;
  s_usingHostDrivenVSync = true; // even an already-enabled callback cannot publish
  LatteTiming_NotifyHostVSync();
  if (events) return 2;
  deterministic = false;
  s_usingHostDrivenVSync = false;
  LatteTiming_EnableHostDrivenVSync();
  LatteTiming_NotifyHostVSync();
  return starts == 1 && events == 1 ? 0 : 3;
}
'''
RECEIVE = r'''
#include <mutex>
#include <cstdint>
#include <deque>
#include <thread>
#include <stdexcept>
using uint32 = uint32_t;
using uint64 = uint64_t;
using IOSMsgQueueId = int;
using IOSMessage = uint32_t;
using IOS_ERROR = int;
constexpr int IOS_ERROR_OK = 0, IOS_ERROR_NONE_AVAILABLE = -1, IOS_ERROR_INVALID = -2;
#define cemu_assert_debug(x) ((void)0)
std::mutex sInternalMutex;
int enters = 0, gets = 0;
bool emucap_det_enabled() { return true; }
void emucap_det_ios_receive_enter() { enters++; }
void emucap_det_ios_receive_got(uint64) {
  if (!sInternalMutex.try_lock()) throw std::logic_error("dispatch waited with IOS mutex held");
  sInternalMutex.unlock(); gets++;
}
[[noreturn]] void emucap_det_unsupported(const char* message) { throw std::logic_error(message); }
struct IOSMessageQueue;
struct CV {
  IOSMessageQueue* queue = nullptr;
  void wait(std::unique_lock<std::mutex>&);
  void notify_one() {}
};
struct IOSMessageQueue {
  uint32 numQueuedMessages = 0, msgArraySize = 2, readIndex = 0;
  int queueHandle = 1;
  IOSMessage msgArray[2]{7, 8};
  CV cv_recv{this}, cv_send{this};
  std::deque<uint64> emucapTickets{1};
  std::thread::id emucapReceiver;
} queue;
void CV::wait(std::unique_lock<std::mutex>&) { queue->numQueuedMessages = 1; queue->emucapTickets.push_back(2); }
IOS_ERROR _IOS_GetMessageQueue(int id, IOSMessageQueue*& out) {
  out = &queue; return id == 1 ? IOS_ERROR_OK : IOS_ERROR_INVALID;
}
'''
RECEIVE_MAIN = r'''
int main() {
  IOSMessage msg = 0;
  if (IOS_ReceiveMessage(1, &msg, 1) != IOS_ERROR_NONE_AVAILABLE || enters) return 1;
  if (IOS_ReceiveMessage(2, &msg, 0) != IOS_ERROR_INVALID || enters) return 2;
  queue.numQueuedMessages = 1;
  if (IOS_ReceiveMessage(1, &msg, 0) != IOS_ERROR_OK || enters != 1 || gets != 1) return 3;
  if (IOS_ReceiveMessage(1, &msg, 0) != IOS_ERROR_OK || enters != 3 || gets != 2) return 4;
  return 0;
}
'''
ACCOUNT = r'''
#include <mutex>
#include <condition_variable>
#include <cstdint>
std::mutex s_ios_mutex;
std::condition_variable s_ios_cv;
int64_t s_ios_queued = 2, s_ios_active = 0;
thread_local bool t_ios_active = false;
'''
ACCOUNT_MAIN = r'''
int main() {
  emucap_det_ios_receive_got();
  emucap_det_ios_receive_got(); // same service consumes two ready messages without sleeping
  if (s_ios_queued || s_ios_active != 1) return 1;
  emucap_det_ios_receive_enter();
  return s_ios_active == 0 && !t_ios_active ? 0 : 2;
}
'''
NFC = r'''
#include <cstdint>
using uint32 = uint32_t;
bool deterministic = true;
uint64_t guest_us = 1000000;
uint32 host_ms = 100000;
int removals = 0, events = 0;
bool emucap_det_enabled() { return deterministic; }
uint64_t emucap_det_micros() { return guest_us; }
uint32 GetTickCount() { return host_ms; }
void nnNfpLock() {}
bool nnNfpTryLock() { return true; }
void nnNfpUnlock() {}
namespace coreinit { struct OSEvent {}; void OSSignalEvent(OSEvent*) { events++; } }
void* memory_getPointerFromVirtualOffset(uint32) { return nullptr; }
struct { bool hasActiveAmiibo = true; uint32 amiiboTouchTime = 1000, deactivateEvent = 1; } nfp_data;
void nnNfp_unloadAmiibo() { removals++; nfp_data.hasActiveAmiibo = false; }
'''
NFC_MAIN = r'''
int main() {
  nnNfp_update(); // host advanced 99s while guest stood still
  if (removals || events) return 1;
  guest_us = 2499000;
  nnNfp_update();
  if (removals || events) return 2;
  guest_us = 2500000;
  nnNfp_update();
  if (removals != 1 || events != 1) return 3;
  deterministic = false;
  nfp_data.hasActiveAmiibo = true;
  nfp_data.amiiboTouchTime = host_ms - 1500;
  nnNfp_update();
  return removals == 2 && events == 2 ? 0 : 4;
}
'''

with tempfile.TemporaryDirectory(prefix='cemu-det-test-') as tmp:
    stage = Path(tmp)
    originals = {}
    paths = set()
    for hook in HOOKS:
        paths.update(re.findall(r'["\'](src/[^"\'\n]+)["\']', hook.read_text()))
    for rel in paths:
        path = stage / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        originals[rel] = subprocess.check_output(['git', '-C', str(SOURCE), 'show', f'{PIN}:{rel}'], text=True)
        path.write_text(originals[rel])
    for hook in HOOKS:
        subprocess.run(['python3', str(hook)], cwd=stage, check=True, stdout=subprocess.DEVNULL)
    timing = 'src/Cafe/HW/Latte/Core/LatteTiming.cpp'
    kernel = 'src/Cafe/IOSU/kernel/iosu_kernel.cpp'
    nfc = 'src/Cafe/OS/libs/nn_nfp/nn_nfp.cpp'
    cases = [
        ('host-vsync', VSYNC, VSYNC_MAIN,
         '\n'.join(function(originals[timing], n) for n in ('LatteTiming_EnableHostDrivenVSync', 'LatteTiming_NotifyHostVSync')),
         '\n'.join(function((stage / timing).read_text(), n) for n in ('LatteTiming_EnableHostDrivenVSync', 'LatteTiming_NotifyHostVSync'))),
        ('receive-idle', RECEIVE, RECEIVE_MAIN,
         function(originals[kernel], 'IOS_ReceiveMessage').replace('{', '{\n emucap_det_ios_receive_enter();', 1),
         function((stage / kernel).read_text(), 'IOS_ReceiveMessage')),
        ('nfc-lifetime', NFC, NFC_MAIN, function(originals[nfc], 'nnNfp_update'),
         function((stage / nfc).read_text(), 'nnNfp_update')),
    ]
    for name, prefix, main, old, new in cases:
        for label, body in [('RED', old), ('GREEN', new)]:
            cpp = stage / f'{name}-{label}.cpp'
            binary = cpp.with_suffix('')
            cpp.write_text(prefix + '\n' + body + '\n' + main)
            subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-pthread', str(cpp), '-o', str(binary)], check=True)
            result = subprocess.run([str(binary)])
            assert (result.returncode == 0) == (label == 'GREEN'), (name, label, result.returncode)
            print(f'{name}: {label} exit={result.returncode}', flush=True)

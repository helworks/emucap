"""Verify the built source's offline/event guards and execute its simple policy boundaries."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

ADAPTER = Path(__file__).resolve().parents[1]
SOURCE = ADAPTER / 'work/Cemu'


def body(path, signature):
    source = (SOURCE / path).read_text()
    start = source.index(signature)
    brace = source.index('{', start)
    level, end = 1, brace + 1
    while level:
        level += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


online = body('src/config/ActiveSettings.cpp', 'bool ActiveSettings::IsOnlineEnabled()')
notification = body('src/Cafe/IOSU/legacy/iosu_fpd.cpp',
                    'void NotificationHandler(NexFriends::NOTIFICATION_TYPE type, uint32 pid)')
prefix = r'''
#include <cstdint>
using uint32 = uint32_t;
bool deterministic = true;
bool emucap_det_enabled() { return deterministic; }
struct AccountObject { bool IsValidOnlineAccount() { return true; } };
namespace Account { AccountObject GetAccount(int) { return {}; } }
enum class NetworkService { Nintendo, Pretendo, Custom };
struct Config { int GetAccountNetworkService(int) { return int(NetworkService::Nintendo); } };
Config config;
Config& GetConfig() { return config; }
struct ActiveSettings {
  static int GetPersistentId() { return 1; }
  static bool HasRequiredOnlineFiles() { return true; }
  static bool IsOnlineEnabled();
};
struct NexFriends { enum class NOTIFICATION_TYPE { Example }; };
int overlays = 0, events = 0;
void OverlayNotificationHandler(NexFriends::NOTIFICATION_TYPE, uint32) { overlays++; }
struct Queue { void TrackNotification(NexFriends::NOTIFICATION_TYPE, uint32) { events++; } } g_NotificationQueue;
'''
main = r'''
int main() {
  if (ActiveSettings::IsOnlineEnabled()) return 1;
  NotificationHandler(NexFriends::NOTIFICATION_TYPE::Example, 42);
  if (overlays || events) return 2;
  deterministic = false;
  if (!ActiveSettings::IsOnlineEnabled()) return 3;
  NotificationHandler(NexFriends::NOTIFICATION_TYPE::Example, 42);
  return overlays == 1 && events == 1 ? 0 : 4;
}
'''
with tempfile.TemporaryDirectory(prefix='cemu-policy-') as tmp:
    path = Path(tmp) / 'policy.cpp'
    path.write_text(prefix + '\n' + online + '\n' + notification + '\n' + main)
    binary = path.with_suffix('')
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', str(path), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print('offline availability and dropped host notifications: ok')

# Verify rejection precedes every real effect; the full emulator build type-checks
# these bodies. These source checks complement the executed native policy test.
network = SOURCE / 'src/Cafe/OS/libs/nsysnet/nsysnet.cpp'
for name in ('socket', 'accept', 'connect', 'select', 'gethostbyname', 'gethostbyaddr', 'getaddrinfo',
             'send', 'recv', 'recvfrom', 'recvfrom_ex', 'sendto', 'sendto_multi', 'sendto_multi_ex'):
    function = body(str(network.relative_to(SOURCE)), f'void nsysnetExport_{name}(PPCInterpreter_t* hCPU)')
    assert re.search(r'\{\s*if \(emucap_det_enabled\(\)\)\s*emucap_det_unsupported\(', function), name
for path, signature in (
    ('src/Cafe/OS/libs/nlibcurl/nlibcurl.cpp', 'CURL_t* curl_easy_init()'),
    ('src/Cafe/OS/libs/nn_nfp/nn_nfp.cpp', 'bool nnNfp_touchNfcTagFromFile('),
    ('src/Cafe/IOSU/legacy/iosu_ioctl.cpp', 'ioQueueEntry_t* iosuIoctl_getNextWithTimeout('),
    ('src/Cafe/IOSU/legacy/iosu_boss.cpp', 'uint32 task_run('),
    ('src/Cafe/IOSU/legacy/iosu_boss.cpp', 'bool task_wait('),
    ('src/Cafe/IOSU/legacy/iosu_nim.cpp', 'sint32 nim_getIconDatabaseEntry('),
    ('src/Cafe/IOSU/legacy/iosu_act.cpp', 'uint32 iosuAct_acquirePrincipalIdByAccountId('),
    ('src/Cafe/IOSU/nn/iosu_nn_service.cpp', 'IPCCommandBody* IPCSimpleService::ServiceCallDelayCurrentResponse('),
):
    function = body(path, signature)
    assert re.search(r'\{\s*if \(emucap_det_enabled\(\)\)\s*emucap_det_unsupported\(', function), signature
vpad = body('src/Cafe/OS/libs/vpad/vpad.cpp', 'sint32 VPADRead(')
guard = vpad.index('if (emucap_det_enabled() && g_emucap_vpad_active.load())')
assert guard < vpad.index('InputManager::instance()')
assert vpad.index('return 1;', guard) < vpad.index('InputManager::instance()')
wpad = body('src/input/InputManager.cpp', 'std::shared_ptr<WPADController> InputManager::get_wpad_controller(')
assert re.search(r'\{\s*if \(emucap_det_enabled\(\)\)\s*return \{\};', wpad)
print('socket/DNS/HTTP/NFC/timed-receive guards and neutral VPAD/no WPAD: ok')
for path, signature in (
    ('src/Cafe/IOSU/kernel/iosu_kernel.cpp', 'IOS_ERROR IOS_ResourceReply('),
    ('src/Cafe/IOSU/kernel/iosu_kernel.cpp', 'void _IPCReplyAndRelease('),
    ('src/Cafe/IOSU/legacy/iosu_ioctl.cpp', 'void iosuIoctl_completeRequest('),
):
    function = body(path, signature)
    assert re.search(r'\{\s*if \(emucap_det_enabled\(\)\)\s*emucap_det_ios_require_owner\(', function), signature
print('kernel/legacy reply ownership guards: ok')

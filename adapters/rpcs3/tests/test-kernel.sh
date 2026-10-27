#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/emucap-rpcs3-kernel.XXXXXX")
trap 'rm -rf "$OUT"' EXIT
"${CXX:-c++}" --version | head -1
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I"$HERE/../host" \
  "$HERE/kernel_test.cpp" -o "$OUT/kernel-test"
"$OUT/kernel-test"
case "${1:-}" in
  '') exit 0 ;;
  --native) ;;
  *) echo 'usage: test-kernel.sh [--native]' >&2; exit 2 ;;
esac
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib
import re
import shlex
import subprocess
import sys

here, out = map(Path, sys.argv[1:])
source = here.parent / 'work/rpcs3'
build = source / 'build-emucap'
pin = '2d103407f8715a4feff64012bd2d195878965822'
assert subprocess.check_output(['git', '--no-optional-locks', '-C', str(source),
                                'rev-parse', 'HEAD'], text=True).strip() == pin
ninja = (build / 'build.ninja').read_text()
target = 'build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_ppu_thread.cpp.o: '
assert ninja.count(target) == 1
block = ninja.split(target, 1)[1].split('\n\n', 1)[0]
settings = dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$', block, re.M))
assert len(settings) == 3
cache = (build / 'CMakeCache.txt').read_text()
compiler = re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$', cache, re.M).group(1)
subprocess.run([compiler, '--version'], check=True)
# The queue constructor is out-of-line. Compile its exact pinned body (not a
# replacement object layout/constructor) without linking Emu or starting services.
# Minimal test environment: IDM last_id TLS, no-op log channel registration, and
# fatal range diagnostics that abort if reached. No LV2 operation is replaced.
event_cpp = (source / 'rpcs3/Emu/Cell/lv2/sys_event.cpp').read_text()
start = event_cpp.index('lv2_event_queue::lv2_event_queue(u32 protocol,')
end = event_cpp.index('\nlv2_event_queue::lv2_event_queue(utils::serial&', start)
constructor = event_cpp[start:end]
cond_cpp = (source / 'rpcs3/Emu/Cell/lv2/sys_cond.cpp').read_text()
start = cond_cpp.index('lv2_cond::lv2_cond(u64 key, u64 name, u32 mtx_id, shared_ptr<lv2_obj> mutex0) noexcept')
end = cond_cpp.index('\nCellError lv2_cond::on_id_create()', start)
cond_constructor = cond_cpp[start:end]
unit = out / 'native-kernel.cpp'
unit.write_text('#define EMUCAP_KERNEL_NATIVE_TEST 1\n'
                '#include "stdafx.h"\n#include "Emu/Cell/lv2/sys_event.h"\n'
                '#include "Emu/Cell/lv2/sys_cond.h"\n'
                '#include "Emu/IdManager.h"\n#include <cstdlib>\n'
                'namespace id_manager { thread_local u32 g_id = 0; }\n'
                'namespace logs { registerer::registerer(channel&) {} }\n'
                'namespace fmt { [[noreturn]] void raw_range_error('
                'std::source_location, usz, usz) { std::abort(); } }\n' +
                constructor + '\n' + cond_constructor + '\n#include "' + str(here / 'kernel_test.cpp') + '"\n')
args = [compiler]
for name in ('DEFINES', 'FLAGS', 'INCLUDES'):
    args += shlex.split(settings[name])
args += ['-O1', '-fno-lto', '-ffunction-sections', '-fdata-sections',
         '-I' + str(here.parent / 'host'), str(unit), '-Wl,--gc-sections',
         '-latomic', '-o', str(out / 'native-kernel')]
result = subprocess.run(args, cwd=build)
if result.returncode:
    raise SystemExit(result.returncode)
subprocess.run([str(out / 'native-kernel')], check=True)
print('rpcs3_kernel_native: actual headers/constructor/ABI flags at pin', pin)
print('native event constructor SHA256', hashlib.sha256(constructor.encode()).hexdigest())
print('native condition constructor SHA256', hashlib.sha256(cond_constructor.encode()).hexdigest())
for path in ['sys_sync.h', 'sys_mutex.h', 'sys_semaphore.h', 'sys_event.h', 'sys_timer.h',
             'sys_lwmutex.h', 'sys_lwcond.h', 'sys_event_flag.h', 'sys_rwlock.h', 'sys_cond.h']:
    native = source / 'rpcs3/Emu/Cell/lv2' / path
    print('native header SHA256', path, hashlib.sha256(native.read_bytes()).hexdigest())
PY

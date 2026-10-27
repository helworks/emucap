#!/bin/bash
set -euo pipefail
# All execution belongs in the authorized Docker runner, never host compilation.
test -f /.dockerenv || { echo 'run through harness/continuation/linux-run.sh rpcs3-device' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-device-test.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib
import re
import shlex
import subprocess
import sys

here, out = map(Path, sys.argv[1:])
adapter = here.parent
source = adapter / 'work/rpcs3'
build = source / 'build-emucap'
overlay = out / 'overlay'
baseline_paths = [source / 'rpcs3' / p for p in (
    'Emu/RSX/RSXThread.h', 'Emu/RSX/RSXFIFO.h',
    'Emu/RSX/NV47/FW/draw_call.hpp', 'Emu/RSX/rsx_methods.h', 'Emu/RSX/RSXThread.cpp',
    'Emu/RSX/RSXZCULL.h', 'Emu/RSX/RSXZCULL.cpp', 'Emu/RSX/Utils/rsx_utils.h', 'Emu/RSX/GSRender.h')]
baseline_hashes = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in baseline_paths}
# Verify layering preserves another owner's changes in an existing TEMP tree.
layered_header = overlay / 'Emu/RSX/RSXThread.h'
layered_header.parent.mkdir(parents=True)
layered_header.write_text((source / 'rpcs3/Emu/RSX/RSXThread.h').read_text() +
                          '\n// device-test existing owner overlay sentinel\n')
subprocess.run(['python3', str(adapter / 'experimental/apply-device-hooks.py'),
                str(source), str(overlay)], check=True)
assert 'device-test existing owner overlay sentinel' in layered_header.read_text()
ninja_path = build / 'build.ninja'
digest_before = hashlib.sha256(ninja_path.read_bytes()).hexdigest()
ninja = ninja_path.read_text()
target = 'build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/RSX/RSXThread.cpp.o: '
assert ninja.count(target) == 1
block = ninja.split(target, 1)[1].split('\n\n', 1)[0]
settings = dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$', block, re.M))
assert len(settings) == 3
cache = (build / 'CMakeCache.txt').read_text()
compiler = re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$', cache, re.M).group(1)
subprocess.run([compiler, '--version'], check=True)
flags = ['-I' + str(overlay), '-I' + str(adapter / 'host'),
         '-I' + str(source / 'rpcs3/Emu/RSX'),
         '-I' + str(source / 'rpcs3/Emu/RSX/NV47/FW')]
for name in ('DEFINES', 'FLAGS', 'INCLUDES'):
    flags += shlex.split(settings[name])
flags += ['-O1', '-UNDEBUG', '-fno-lto', '-ffunction-sections', '-fdata-sections']

# Only the exact native mapping constructor, which initializes ea/io to unmapped.
# Never construct a thread, run Emu, or link a native save implementation.
native = (source / 'rpcs3/Emu/RSX/RSXThread.cpp').read_text()
start = native.index('\trsx_iomap_table::rsx_iomap_table() noexcept')
end = native.index('\n\tu32 get_address(', start)
constructor = native[start:end]
zcull_native = (source / 'rpcs3/Emu/RSX/RSXZCULL.cpp').read_text()
start = zcull_native.index('\t\tZCULL_control::ZCULL_control()')
end = zcull_native.index('\n\t\tvoid ZCULL_control::set_active', start)
zcull_lifecycle = zcull_native[start:end]
unit = out / 'device-test.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/RSX/Core/RSXContext.h"\n'
                '#include "Emu/RSX/RSXZCULL.h"\n'
                'namespace rsx {\n' + constructor + '\n}\n'
                'namespace rsx::reports {\n' + zcull_lifecycle + '\n}\n'
                '#include "' + str(here / 'device_test.cpp') + '"\n')
obj = out / 'device-native.o'
subprocess.run([compiler, *flags, '-c', str(adapter / 'host/emucap_rpcs3_device.cpp'),
                '-o', str(obj)], cwd=build, check=True)
obj = out / 'device-project.o'
subprocess.run([compiler, *flags, '-DEMUCAP_DEVICE_COMPONENT_TEST=1', '-c',
                str(adapter / 'host/emucap_rpcs3_device.cpp'), '-o', str(obj)], cwd=build, check=True)
subprocess.run([compiler, *flags, str(unit), str(obj), '-Wl,--gc-sections', '-latomic',
                '-o', str(out / 'device-test')], cwd=build, check=True)
subprocess.run([str(out / 'device-test')], check=True)
assert hashlib.sha256(ninja_path.read_bytes()).hexdigest() == digest_before
assert all(hashlib.sha256(p.read_bytes()).hexdigest() == h for p, h in baseline_hashes.items())
print('native cached build.ninja read-only SHA256', digest_before)
print('native mapping constructor SHA256', hashlib.sha256(constructor.encode()).hexdigest())
print('native ZCULL constructor/destructor SHA256', hashlib.sha256(zcull_lifecycle.encode()).hexdigest())
print('device overlay existing-owner layering preserved; native baseline hashes unchanged')
print('device native object compile + local link + tests PASS; no native Ninja')
PY

#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/emucap-rpcs3-cpu.XXXXXX")
trap 'rm -rf "$OUT"' EXIT
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pthread -I"$HERE/../host" \
  "$HERE/cpu_test.cpp" -o "$OUT/cpu-test"
"$OUT/cpu-test"
case "${1:-}" in
  '') exit 0 ;;
  --native) ;;
  *) echo 'usage: test-cpu.sh [--native]' >&2; exit 2 ;;
esac
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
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
unit = out / 'native-cpu.cpp'
unit.write_text('''#include "stdafx.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
#include "emucap_rpcs3_cpu.h"
emucap_rpcs3::cpu::State native_ppu_capture(const ppu_thread& ppu) {
  return emucap_rpcs3::cpu::capture_ppu(0x01000000u, ppu);
}
emucap_rpcs3::cpu::State native_spu_capture(const spu_thread& spu) {
  return emucap_rpcs3::cpu::capture_spu(0x02000000u, spu);
}
''')
args = [compiler]
for name in ('DEFINES', 'FLAGS', 'INCLUDES'):
    args += shlex.split(settings[name])
# Keep cached native definitions/includes/ABI flags; a temporary smoke object needs no LTO/optimization.
args += ['-O0', '-fno-lto', '-I' + str(here.parent / 'host'), '-c', str(unit),
         '-o', str(out / 'native-cpu.o')]
subprocess.run(args, cwd=build, check=True)
print('rpcs3_cpu_native_headers: actual const ppu_thread/spu_thread templates compiled at pin', pin)
PY

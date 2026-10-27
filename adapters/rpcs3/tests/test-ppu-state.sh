#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run inside project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-ppu-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I"$HERE/../host" "$HERE/ppu_state_test.cpp" -o "$OUT/portable"
"$OUT/portable"
python3 - "$HERE" "$OUT" "${1:-}" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:3]);source=here.parent/'work/rpcs3';build=source/'build-emucap';overlay=out/'overlay'
baseline=source/'Utilities/lockless.h';before=hashlib.sha256(baseline.read_bytes()).hexdigest()
if sys.argv[3]!='--no-overlay':
    subprocess.run(['python3',str(here.parent/'experimental/apply-ppu-state-hooks.py'),str(source),str(overlay)],check=True)
ninja=(build/'build.ninja').read_text();block=ninja.split('build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_ppu_thread.cpp.o: ',1)[1].split('\n\n',1)[0]
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',block,re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
unit=out/'native.cpp'
unit.write_text('#define EMUCAP_PPU_NATIVE_TEST 1\n#include "stdafx.h"\n#include <cstdlib>\nnamespace logs { registerer::registerer(channel&) {} }\nnamespace fmt { [[noreturn]] void raw_verify_error(std::source_location, const char8_t*, usz) { std::abort(); } }\n#include "'+str(here/'ppu_state_test.cpp')+'"\n')
args=[compiler,'-I'+str(overlay)]
for key in ('DEFINES','FLAGS','INCLUDES'):args+=shlex.split(settings[key])
args+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections','-I'+str(here.parent/'host'),str(unit),'-Wl,--gc-sections','-latomic','-o',str(out/'native')]
subprocess.run(args,cwd=build,check=True);subprocess.run([str(out/'native')],check=True)
assert hashlib.sha256(baseline.read_bytes()).hexdigest()==before
print('native PPU field/flag instantiation and existing FIFO read PASS; baseline SHA256',before)
PY

#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'Docker required' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-observation-guard.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
mkdir "$OUT/old-pattern"
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import sys
here,out=map(Path,sys.argv[1:])
text=(here.parent/'host/emucap_rpcs3_observation_guard.h').read_text()
marker='    // EMUCAP_OBSERVATION_POST_CALLBACK_CHECK\n    if (!actual(error)) return false;'
assert text.count(marker)==1
(out/'old-pattern/emucap_rpcs3_observation_guard.h').write_text(text.replace(marker,'    // Regression: trust callback without checking actual endpoints afterwards.'))
PY
"${CXX:-clang++}" -std=c++20 -Wall -Wextra -Werror -pthread \
  -I"$OUT/old-pattern" -I"$HERE/../host" "$HERE/observation_guard_test.cpp" -o "$OUT/red"
if "$OUT/red" > "$OUT/red.log" 2>&1; then
  echo 'RED did not reject the old missing-post-check pattern' >&2
  exit 1
fi
python3 - "$OUT/red.log" <<'PY'
from pathlib import Path
import sys
text=Path(sys.argv[1]).read_text()
assert 'FAIL: FINAL true callback cannot bless resumed actual pause' in text,text
print('RED behavioral regression:',text.strip(),flush=True)
PY
for exceptions in -fexceptions -fno-exceptions; do
  "${CXX:-clang++}" -std=c++20 -Wall -Wextra -Werror -pthread "$exceptions" \
    -I"$HERE/../host" "$HERE/observation_guard_test.cpp" -o "$OUT/test"
  "$OUT/test"
done
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,json,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
pin=subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()
assert pin=='2d103407f8715a4feff64012bd2d195878965822'
paths=[build/'compile_commands.json',source/'rpcs3/Emu/RSX/RSXThread.h',source/'rpcs3/util/atomic.hpp',adapter/'host/emucap_rpcs3_pause.h']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
entry=next(e for e in json.loads(paths[0].read_text()) if e['file'].endswith('/Cell/PPUThread.cpp'))
args=shlex.split(entry['command']);compiler=args.pop(0);flags=[];i=0
while i<len(args):
    value=args[i]
    if value in ('-o','-c'):i+=2;continue
    if value.startswith('@'):i+=1;continue
    flags.append(value);i+=1
assert next(v for v in reversed(flags) if v in ('-fexceptions','-fno-exceptions'))=='-fno-exceptions'
unit=out/'native-guard.cpp'
unit.write_text('''#include "stdafx.h"
#include "Emu/RSX/RSXThread.h"
#include "emucap_rpcs3_observation_guard.h"
bool emucap_guard_sdk_check(std::uint64_t generation,const std::function<bool()>& callback,std::string& error) {
  emucap_rpcs3::observation_guard::Guard<&rsx::get_current_renderer> guard(generation,callback);
  return guard.check(error);
}
''')
subprocess.run([compiler,'-I'+str(adapter/'host'),*flags,'-O1','-fno-lto','-fsyntax-only',str(unit)],cwd=entry['directory'],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==value for p,value in before.items())
print('actual Native RSX type/getter SDK syntax -fno-exceptions PASS;',len(paths),'SDK/pause inputs unchanged; no Native runtime lease claim',flush=True)
PY

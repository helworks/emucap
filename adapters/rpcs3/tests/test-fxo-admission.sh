#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'Docker required' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-fxo-admission.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
test -f "$HERE/../host/emucap_rpcs3_fxo_admission.h" || { echo 'RED: FXO admission helper missing'; exit 1; }
"${CXX:-clang++}" --version
"${CXX:-clang++}" -std=c++20 -Wall -Wextra -Werror -I"$HERE/../host" "$HERE/fxo_admission_test.cpp" -o "$OUT/test"
"$OUT/test"
"$OUT/test" --raw-policy
python3 - "$HERE" "$OUT/test" <<'PY'
from pathlib import Path
import collections,json,subprocess,sys
here=Path(sys.argv[1]);root=here.parents[3]
sets=[];counts=[]
for n in (1,2,4):
 d=json.loads((root/'evidence/continuation-linux/rpcs3-native-fxo-coverage-1/kernel-words'/f'{n}.json').read_text())
 sets.append(set(d['fxo_types']))
 counts.append(len(d['fxo_types']))
 assert {k:v for k,v in collections.Counter(d['fxo_types']).items() if v>1}=={'logged_t':2}
compiled=subprocess.check_output([sys.argv[2],'--catalog'],text=True).splitlines()
expected=set.union(*sets)
expected.remove('logged_t')
expected.update(['cellNetCtl.logged_t','nv4097.logged_t'])
assert set(compiled)==expected and len(compiled)==len(set(compiled))==197
assert counts==[196,197,197]
print('actual native census equality PASS: objects',counts,'raw unique names',[len(s) for s in sets],'canonical catalog',len(compiled),'raw logged_t rejected; distinct local types require typed receipts')
PY

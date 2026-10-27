#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-lifecycle-individual.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
ulimit -c 0
mkdir "$OUT/red-headers"
cp "$HERE/../experimental/native_lifecycle.h" "$OUT/red-headers/native_lifecycle.h"
python3 -B - "$OUT/red-headers/native_lifecycle.h" "$HERE/../experimental/native_root.cpp" "$OUT" <<'PY'
from pathlib import Path
import sys
p=Path(sys.argv[1]);s=p.read_text();needle='const bool still_retained=same();'
assert s.count(needle)==1
p.write_text(s.replace(needle,'const bool still_retained=true; // RED missing actual post-check',1))
root=Path(sys.argv[2]).read_text()
begin=root.index('// EMUCAP_ROOT_RETAINED_BEGIN')+len('// EMUCAP_ROOT_RETAINED_BEGIN')
end=root.index('// EMUCAP_ROOT_RETAINED_END',begin)
(Path(sys.argv[3])/'actual-root-retained.inc').write_text(root[begin:end])
PY
compile() {
  c++ -std=c++20 -Wall -Wextra -Werror -pthread "$@" \
    -iquote "$OUT" \
    -I"$HERE/../experimental" -I"$HERE/../host" "$HERE/lifecycle_individual_test.cpp" \
    "$HERE/../experimental/fxo_lifecycle_gate.cpp"
}
compile -I"$OUT/red-headers" -o "$OUT/red"
if "$OUT/red" > "$OUT/red.log" 2>&1; then
  cat "$OUT/red.log";echo 'missing-postcheck mutant wrongly accepted' >&2;exit 1
fi
cat "$OUT/red.log";echo 'RED: actual producer post-check required'
compile -o "$OUT/green"
"$OUT/green"

#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-root-identity.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
ulimit -c 0
cp "$HERE/../experimental/native_root.h" "$OUT/native_root.h"
python3 -B - "$OUT/native_root.h" <<'PY'
from pathlib import Path
import sys
p=Path(sys.argv[1]);t=p.read_text();old='const bool retained=actual(origin,error);'
assert t.count(old)==1
p.write_text(t.replace(old,'const bool retained=true; // RED: missing direct post-check',1))
PY
compile() {
  c++ -std=c++20 -Wall -Wextra -Werror -pthread "$@" \
    -I"$HERE/../experimental" -I"$HERE/../host" "$HERE/root_identity_test.cpp" \
    "$HERE/../experimental/fxo_lifecycle_gate.cpp" \
    "$HERE/../host/emucap_rpcs3_diagnostic_identity.cpp"
}
compile -I"$OUT" -o "$OUT/red"
if "$OUT/red" > "$OUT/red.log" 2>&1; then
  cat "$OUT/red.log"; echo "ERROR: missing-postcheck mutant accepted" >&2; exit 1
fi
cat "$OUT/red.log"
echo "RED: missing direct post-check rejects FINAL publication"
compile -o "$OUT/green"
"$OUT/green"

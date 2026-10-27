#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-lifecycle-retained.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
ulimit -c 0
cp "$HERE/../experimental/native_lifecycle.h" "$OUT/native_lifecycle.h"
python3 -B - "$OUT/native_lifecycle.h" <<'PY'
from pathlib import Path
import sys
p=Path(sys.argv[1]);text=p.read_text();old='const bool still_retained=same();'
assert text.count(old)==1
p.write_text(text.replace(old,'const bool still_retained=true; // mutant missing direct post-check',1))
PY
compile() {
  c++ -std=c++20 -Wall -Wextra -Werror -pthread "$@" \
    -I"$HERE/../experimental" -I"$HERE/../host" \
    "$HERE/lifecycle_retained_capture_test.cpp" "$HERE/../experimental/fxo_lifecycle_gate.cpp"
}
compile -I"$OUT" -o "$OUT/red"
if "$OUT/red" > "$OUT/red.log" 2>&1; then
  cat "$OUT/red.log";echo 'ERROR: missing producer post-check accepted' >&2;exit 1
fi
cat "$OUT/red.log"
compile -o "$OUT/green"
"$OUT/green"

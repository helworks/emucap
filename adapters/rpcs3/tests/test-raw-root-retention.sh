#!/bin/bash
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-raw-root-retention.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
ulimit -c 0
mkdir "$OUT/red-headers"
cp "$HERE/../experimental/native_lifecycle.h" "$OUT/red-headers/native_lifecycle.h"
python3 -B - "$HERE/../experimental/native_root.h" "$OUT/red-headers/native_root.h" <<'PY'
from pathlib import Path
import sys
text=Path(sys.argv[1]).read_text()
seam='    if(!held(error))return false; // FINAL, POSTserialize and BEFORE publication'
assert text.count(seam)==1
Path(sys.argv[2]).write_text(text.replace(seam,'    // RED: missing post-serialization/final guard',1))
PY
c++ -std=c++20 -Wall -Wextra -Werror -pthread -I"$OUT/red-headers" -I"$HERE/../experimental" -I"$HERE/../host" \
  "$HERE/raw_root_retention_test.cpp" "$HERE/../experimental/fxo_lifecycle_gate.cpp" -o "$OUT/red"
if "$OUT/red" > "$OUT/red.log" 2>&1; then
  cat "$OUT/red.log";echo 'missing POSTserialize guard wrongly accepted' >&2;exit 1
fi
cat "$OUT/red.log"
echo 'RED: missing POSTserialize/FINAL guard rejected before publisher'
for mode in exceptions no-exceptions; do
  flags=();if [ "$mode" = no-exceptions ]; then flags=(-fno-exceptions); fi
  c++ -std=c++20 -Wall -Wextra -Werror -pthread "${flags[@]}" -I"$HERE/../experimental" -I"$HERE/../host" \
    "$HERE/raw_root_retention_test.cpp" "$HERE/../experimental/fxo_lifecycle_gate.cpp" -o "$OUT/$mode"
  "$OUT/$mode"
done

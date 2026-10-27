#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-sysio-continuation.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
ulimit -c 0
python3 -B - "$HERE/../host/emucap_rpcs3_sysio_continuation.cpp" "$OUT/mutant.cpp" <<'PY'
from pathlib import Path
import sys
text=Path(sys.argv[1]).read_text()
old='valid=actual();} // SYSIO_RETAINED_POSTCHECK'
assert text.count(old)==1
Path(sys.argv[2]).write_text(text.replace(old,'valid=true;} // RED missing actual postcheck',1))
PY
c++ -std=c++20 -Wall -Wextra -Werror -pthread -I"$HERE/../host" -I"$HERE/../experimental" \
  "$HERE/sysio_continuation_test.cpp" "$OUT/mutant.cpp" "$HERE/../experimental/fxo_lifecycle_gate.cpp" -o "$OUT/red"
if "$OUT/red" > "$OUT/red.log" 2>&1;then
  cat "$OUT/red.log";echo 'missing-postcheck mutant wrongly accepted' >&2;exit 1
fi
cat "$OUT/red.log";echo 'RED: actual post-verifier cut required'
for mode in exceptions no-exceptions; do
  flags=();if [ "$mode" = no-exceptions ];then flags=(-fno-exceptions);fi
  c++ -std=c++20 -Wall -Wextra -Werror -pthread "${flags[@]}" \
    -I"$HERE/../host" -I"$HERE/../experimental" \
    "$HERE/sysio_continuation_test.cpp" "$HERE/../host/emucap_rpcs3_sysio_continuation.cpp" \
    "$HERE/../experimental/fxo_lifecycle_gate.cpp" -o "$OUT/$mode"
  "$OUT/$mode"
done

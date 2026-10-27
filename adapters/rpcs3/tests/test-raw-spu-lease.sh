#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-raw-spu-lease.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
ulimit -c 0
mkdir "$OUT/red-headers"
python3 -B - "$HERE/../experimental/raw_spu_lease.h" "$OUT/red-headers/raw_spu_lease.h" <<'PY'
from pathlib import Path
import sys
text=Path(sys.argv[1]).read_text()
seam='''      // Mandatory direct cut/Reader check AFTER every caller callback, including
      // FINAL. A callback returning true cannot conceal its own revocation.
      if(!actual(requested,error))return false;'''
assert text.count(seam)==1
Path(sys.argv[2]).write_text(text.replace(seam,'      // RED: missing immediate post-verifier actual check',1))
PY
c++ -std=c++20 -Wall -Wextra -Werror -pthread -I"$OUT/red-headers" \
  -I"$HERE/../experimental" -I"$HERE/../host" \
  "$HERE/raw_spu_lease_test.cpp" "$HERE/../experimental/fxo_lifecycle_gate.cpp" -o "$OUT/red"
if "$OUT/red" > "$OUT/red.log" 2>&1; then
  cat "$OUT/red.log";echo 'missing-postcheck mutant wrongly accepted' >&2;exit 1
fi
cat "$OUT/red.log"
echo 'RED: missing immediate actual post-verifier guard rejected'
for mode in exceptions no-exceptions; do
  flags=()
  if [ "$mode" = no-exceptions ]; then flags=(-fno-exceptions); fi
  c++ -std=c++20 -Wall -Wextra -Werror -pthread "${flags[@]}" \
    -I"$HERE/../experimental" -I"$HERE/../host" \
    "$HERE/raw_spu_lease_test.cpp" "$HERE/../experimental/fxo_lifecycle_gate.cpp" -o "$OUT/$mode"
  "$OUT/$mode"
done

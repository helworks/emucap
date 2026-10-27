#!/bin/bash
set -euo pipefail
ulimit -c 0
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-facade-expression.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
cp "$HERE/../experimental/native_fxo_lifetime.h" "$OUT/native_fxo_lifetime.h"
cp "$HERE/../experimental/native_observe.cpp" "$OUT/native_observe.cpp"
python3 -B - "$OUT" "${1:-}" <<'PY'
from pathlib import Path
import hashlib
import json
import shutil
import sys
root=Path(sys.argv[1]);source=(root/'native_observe.cpp').read_text()
start=source.index('  const auto retained=')
end=source.index('  observation_guard::Guard<',start)
text=source[start:end]
if len(text)>4096 or 'fxo_reader' not in text or 'original_frozen' not in text:
    raise RuntimeError('actual retained verifier seam drifted')
(root/'actual-retained.inc').write_text(text)
if sys.argv[2]:
    evidence=Path(sys.argv[2]);evidence.mkdir(parents=True,exist_ok=False)
    for name in ('native_fxo_lifetime.h','native_observe.cpp','actual-retained.inc'):
        shutil.copy2(root/name,evidence/name)
    (evidence/'inputs.json').write_text(json.dumps({name:hashlib.sha256((root/name).read_bytes()).hexdigest()
        for name in ('native_fxo_lifetime.h','native_observe.cpp','actual-retained.inc')},indent=2)+'\n')
PY
c++ -std=c++17 -Wall -Wextra -Werror -pthread -I"$OUT" -I"$HERE/../experimental" \
  "$HERE/fxo_facade_expression_test.cpp" "$HERE/../experimental/fxo_lifecycle_gate.cpp" -o "$OUT/check"
FAILED=0
for CASE in expression retained; do
  if "$OUT/check" "$CASE"; then :; else FAILED=$((FAILED+1)); fi
done
exit "$FAILED"

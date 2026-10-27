#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-root-retained.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
ulimit -c 0
python3 -B - "$HERE/../experimental/native_root.cpp" "$OUT/actual-root-retained.inc" <<'PY'
from pathlib import Path
import sys
source=Path(sys.argv[1]).read_text()
begin='  // EMUCAP_ROOT_RETAINED_BEGIN\n'
end='  // EMUCAP_ROOT_RETAINED_END\n'
if begin in source:
    assert source.count(begin)==source.count(end)==1
    callback=source.split(begin,1)[1].split(end,1)[0]
else:
    begin='  const auto retained=[&] {'
    end='  observation_guard::Guard<&::rsx::get_current_renderer>'
    assert source.count(begin)==source.count(end)==1
    callback=begin+source.split(begin,1)[1].split(end,1)[0]
Path(sys.argv[2]).write_text(callback)
PY
c++ -std=c++20 -Wall -Wextra -Werror -pthread \
  -I"$OUT" -I"$HERE/../experimental" -I"$HERE/../host" \
  "$HERE/root_retained_capture_test.cpp" "$HERE/../experimental/fxo_lifecycle_gate.cpp" \
  -o "$OUT/check"
"$OUT/check"

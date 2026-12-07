#!/bin/bash
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$(mktemp -d /tmp/vita-tests.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
for test in scheduler replay memory opaque; do
  c++ -std=c++20 -pthread -Wall -Wextra -Werror -I "$HERE/../host" "$HERE/$test.cpp" -o "$OUT/$test"
  "$OUT/$test"
  echo "PASS: $test"
done
python3 "$HERE/test-scheduler-owner.py"
python3 "$HERE/test-restart-transaction.py"
python3 "$HERE/test-hooks.py"
python3 "$HERE/test-vulkan-capture.py"
python3 "$HERE/test-vulkan-no-surface.py"
if [ -d "$HERE/../work/Vita3K/vita3k" ]; then
  python3 "$HERE/test-mutation-preparation.py"
  python3 "$HERE/test-vtst-writeback.py"
  python3 "$HERE/test-shader-cache-version.py"
else
  echo "SKIP: mutation/JIT, VTST and shader-cache source tests require the prepared pinned Vita3K checkout"
fi
python3 -m py_compile "$HERE/../host/apply-hooks.py" "$HERE/../host/apply-det-hooks.py" \
  "$HERE/../host/apply-capture-hooks.py" "$HERE/../host/apply-usse-hooks.py"
bash -n "$HERE/../build.sh" "$HERE/../host/emucap-vita3k-host"

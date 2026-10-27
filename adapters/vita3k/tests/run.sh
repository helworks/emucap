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
python3 "$HERE/test-hooks.py"
python3 -m py_compile "$HERE/../host/apply-hooks.py" "$HERE/../host/apply-det-hooks.py"
bash -n "$HERE/../build.sh" "$HERE/../host/emucap-vita3k-host"

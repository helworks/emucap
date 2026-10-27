#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="${TMPDIR:-/tmp}/emucap-rpcs3-pause-hooks-test-$$"
trap 'rm -f "$OUT"' EXIT INT TERM
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pthread -I"$HERE/../host" "$HERE/pause_hooks_test.cpp" -o "$OUT"
"$OUT"

#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="${TMPDIR:-/tmp}/emucap-cemu-cpu-test-$$"
trap 'rm -f "$OUT"' EXIT INT TERM
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I"$HERE/../host" \
  "$HERE/emucap_cemu_cpu_test.cpp" -o "$OUT"
"$OUT"

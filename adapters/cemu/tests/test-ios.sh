#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="${TMPDIR:-/tmp}/emucap-cemu-ios-test-$$"
trap 'rm -f "$OUT"' EXIT INT TERM
"${CXX:-c++}" -std=c++17 -pthread -Wall -Wextra -Werror -I"$HERE/../host" \
  "$HERE/emucap_cemu_ios_test.cpp" -o "$OUT"
"$OUT"

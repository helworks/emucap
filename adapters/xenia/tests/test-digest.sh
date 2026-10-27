#!/bin/sh
set -eu
ulimit -c 0
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="${TMPDIR:-/tmp}/emucap-xenia-digest-test-$$"
trap 'rm -f "$OUT"' EXIT INT TERM
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I"$HERE/../host" \
  "$HERE/emucap_xenia_digest_test.cpp" -o "$OUT"
"$OUT"

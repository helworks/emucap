#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="${TMPDIR:-/tmp}/emucap-xenia-replay-test-$$"
trap 'rm -f "$OUT"' EXIT INT TERM
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I"$HERE/../host" \
  "$HERE/emucap_xenia_replay_test.cpp" -o "$OUT"
"$OUT"

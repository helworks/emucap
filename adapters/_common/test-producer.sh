#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="${TMPDIR:-/tmp}/emucap-producer-test-$$"
trap 'rm -f "$OUT"' EXIT INT TERM
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pthread \
  "$HERE/emucap_producer.cpp" "$HERE/emucap_producer_test.cpp" -lz -o "$OUT"
"$OUT"

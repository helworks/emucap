#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="${TMPDIR:-/tmp}/emucap-frame-stream-test-$$"
trap 'rm -f "$OUT" "$OUT-san"' EXIT INT TERM
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pthread \
  "$HERE/emucap_frame_stream_test.cpp" -o "$OUT"
"$OUT"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
  -fno-sanitize-recover=all "$HERE/emucap_frame_stream_test.cpp" -o "$OUT-san"
"$OUT-san"

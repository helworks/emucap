#!/bin/bash
# Portable pure projection; no Native state or writer lease is fabricated.
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-private-pad.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
SOURCE="$HERE/../host/emucap_rpcs3_pad_state.cpp"
if [ ! -f "$SOURCE" ]; then SOURCE="$OUT/missing.cpp"; : > "$SOURCE"; fi
"${CXX:-c++}" -std=c++20 -O1 -Wall -Wextra -Werror -I"$HERE/../host" \
  "$HERE/private_pad_state_test.cpp" "$SOURCE" -o "$OUT/check"
"$OUT/check"

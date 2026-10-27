#!/bin/bash
set -euo pipefail
ulimit -c 0
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-private-input.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
"${CXX:-c++}" -std=c++20 -O1 -Wall -Wextra -Werror -pthread \
  -I"$HERE/../host" -I"$HERE/../experimental" "$HERE/private_input_profile_test.cpp" \
  "$HERE/../experimental/native_input_profile.cpp" -o "$OUT/check"
"$OUT/check"

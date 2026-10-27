#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp /tmp/emucap-rpcs3-memory.XXXXXX)
trap 'rm -f "$OUT"' EXIT INT TERM
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I"$HERE/../host" "$HERE/memory_test.cpp" -o "$OUT"
"$OUT"
echo 'RPC allocated RAM: protected-page mirror and failure checks passed'

#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp /tmp/emucap-rpcs3-rsx.XXXXXX)
trap 'rm -f "$OUT"' EXIT INT TERM
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I"$HERE/../host" "$HERE/rsx_test.cpp" -o "$OUT"
"$OUT"
echo 'RSX method bank: complete register/program/constant bits and const checks passed'

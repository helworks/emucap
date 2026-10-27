#!/bin/bash
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp /tmp/rpcs3-dispatch.XXXXXX)
trap 'rm -f "$OUT"' EXIT
c++ -std=c++17 -Wall -Wextra -Werror -I"$HERE/../experimental" "$HERE/dispatch_test.cpp" -o "$OUT"
"$OUT"

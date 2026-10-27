#!/bin/bash
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp /tmp/rpcs3-hle-ledger.XXXXXX)
trap 'rm -f "$OUT"' EXIT
c++ -std=c++20 -Wall -Wextra -Werror -I"$HERE/../experimental" "$HERE/hle_command_ledger_test.cpp" -o "$OUT"
"$OUT"

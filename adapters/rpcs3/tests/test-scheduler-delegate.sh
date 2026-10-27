#!/bin/bash
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp /tmp/rpcs3-scheduler-delegate.XXXXXX)
trap 'rm -f "$OUT"' EXIT
c++ -std=c++17 -Wall -Wextra -Werror -pthread -I"$HERE/../experimental" "$HERE/scheduler_delegate_test.cpp" -o "$OUT"
"$OUT"

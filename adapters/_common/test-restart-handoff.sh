#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/emucap-restart-handoff.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++17 -Wall -Wextra -Werror -pthread -I"$HERE" \
 "$HERE/emucap_producer.cpp" "$HERE/tests/restart_handoff_test.cpp" -lz \
 -Wl,--wrap=setenv -Wl,--wrap=unsetenv -Wl,--wrap=fcntl -o "$OUT/test"
"$OUT/test"

#!/bin/bash
set -euo pipefail
test -f /.dockerenv || exit 2
NOUSB_HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
NOUSB_OUT=$(mktemp -d /tmp/private-nousb-state.XXXXXX)
trap 'rm -rf "$NOUSB_OUT"' EXIT
clang++ -std=c++20 -Wall -Wextra -Werror -I"$NOUSB_HERE/../experimental" \
  "$NOUSB_HERE/private_nousb_state_test.cpp" -pthread -o "$NOUSB_OUT/state"
"$NOUSB_OUT/state"

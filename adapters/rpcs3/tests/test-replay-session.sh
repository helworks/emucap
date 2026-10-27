#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp /tmp/emucap-rpcs3-replay-session.XXXXXX)
trap 'rm -f "$OUT"' EXIT INT TERM
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I"$HERE/../host" "$HERE/replay_session_test.cpp" -o "$OUT"
"$OUT"
echo 'RPC instruction replay: event order, complete witnesses and rejection checks passed'

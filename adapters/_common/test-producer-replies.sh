#!/bin/sh
# Common producer reply contracts: reset frame-counter declaration and explicit restart-handoff failure.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/emucap-producer-replies.XXXXXX")
trap 'rm -rf "$OUT"' EXIT INT TERM
for name in reset_reply_test handoff_failure_test; do
  "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pthread -I"$HERE" \
    "$HERE/emucap_producer.cpp" "$HERE/tests/$name.cpp" -lz -o "$OUT/$name"
  "$OUT/$name"
done

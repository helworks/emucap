#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="${TMPDIR:-/tmp}/emucap-xenia-scheduler-test-$$"
trap 'rm -f "$OUT"' EXIT INT TERM
for TEST in emucap_xenia_scheduler_test emucap_xenia_scheduler_state_test emucap_xenia_rng_test emucap_xenia_bootstrap_test emucap_xenia_callback_state_test; do
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pthread -I"$HERE/../host" "$HERE/$TEST.cpp" -o "$OUT"
"$OUT"
done

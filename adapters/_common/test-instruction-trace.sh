#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
TASK_TRACE_DIR="$(mktemp -d)"
trap 'rm -rf -- "$TASK_TRACE_DIR"' EXIT
for mode in normal ubsan; do
  extra=()
  if [ "$mode" = ubsan ]; then extra=(-fsanitize=undefined -fno-omit-frame-pointer); fi
  "${CXX:-c++}" -std=c++17 -pthread -Wall -Wextra -Werror "${extra[@]}" \
    "$HERE/emucap_instruction_trace_test.cpp" -o "$TASK_TRACE_DIR/test-$mode"
  "$TASK_TRACE_DIR/test-$mode"
  printf 'instruction trace storage: %s PASS\n' "$mode"
done

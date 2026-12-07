#!/bin/bash
# Exercise the actual Common implementation; Native backend admission is separate.
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/emucap-input-transaction.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
for name in reject_regression input_transaction_test blocking_legacy_test entry_restore_test restore_readiness_test; do
  c++ -std=c++17 -Wall -Wextra -Werror -pthread -I"$HERE" \
    "$HERE/emucap_producer.cpp" "$HERE/tests/$name.cpp" -lz -o "$OUT/$name"
  "$OUT/$name"
done
bash "$HERE/test-producer.sh"
bash "$HERE/test-restart-handoff.sh"

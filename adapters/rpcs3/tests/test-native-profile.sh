#!/bin/bash
# Portable immutable-profile contract checks; no SDK/build/guest dependency.
set -euo pipefail
TESTS=$(cd -- "$(dirname -- "$0")" && pwd)
ADAPTER=$(cd -- "$TESTS/.." && pwd)
TEMP=$(mktemp -d /tmp/emucap-native-profile.XXXXXX)
trap 'rm -rf -- "$TEMP"' EXIT
for MODE in maintained active-watchdog; do
 INCLUDE="$ADAPTER/experimental"
 if [ "$MODE" = active-watchdog ]; then INCLUDE="$ADAPTER/experimental/private_watchdog_input"; fi
 c++ -std=c++20 -pthread -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$INCLUDE" -I"$ADAPTER/experimental" -I"$ADAPTER/host" "$TESTS/native_profile_test.cpp" -o "$TEMP/$MODE"
 "$TEMP/$MODE"
done
c++ -std=c++20 -pthread -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$ADAPTER/experimental/private_watchdog_input" -I"$ADAPTER/host" "$TESTS/native_profile_watchdog_test.cpp" -o "$TEMP/watchdog-range"
"$TEMP/watchdog-range"

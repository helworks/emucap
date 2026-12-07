#!/bin/bash
# Portable preparation tests only; no linked Native or Guest admission claim.
set -euo pipefail
A=$(cd -- "$(dirname -- "$0")/.." && pwd)
T=$(mktemp -d /tmp/spu-native-preparation.XXXXXX)
trap 'rm -rf -- "$T"' EXIT
FLAGS=(-std=c++20 -pthread -Wall -Wextra -Werror -Wno-misleading-indentation -fsanitize=address,undefined -fno-sanitize-recover=all -O1 -g0)
for name in dma-core opcode-frame; do
 c++ "${FLAGS[@]}" -I"$A/experimental" "$A/tests/spu-native-$name.cpp" -o "$T/$name"
 "$T/$name"
done
for mode in maintained active-watchdog; do
 H="$A/experimental"
 if [ "$mode" = active-watchdog ]; then H="$H/private_watchdog_input"; fi
 c++ "${FLAGS[@]}" -I"$H" -I"$A/host" -I"$A/experimental/private_watchdog_input" "$A/tests/spu-native-mode-policy.cpp" -o "$T/$mode"
 "$T/$mode"
done
printf '#include "native_spu_vertical.h"\n#include "native_spu_opcode.h"\n#include "native_spu_execution.h"\n' > "$T/facade.cpp"
c++ -std=c++20 -fno-exceptions -Wall -Wextra -Werror -I"$A/experimental" -fsyntax-only "$T/facade.cpp"
python3 -B "$A/tests/spu-native-preflight.py"
python3 -B "$A/tests/spu-native-host-recipes.py"
python3 -B "$A/tests/spu-native-cache-effective.py"
python3 -B "$A/tests/spu-native-default-mode.py"
python3 -B "$A/tests/spu-native-admission.py"
echo 'PASS SPU Native preparation tests; no Native link/Guest proof'

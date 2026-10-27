#!/bin/bash
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp /tmp/rpcs3-native-profile.XXXXXX)
trap 'rm -f "$OUT"' EXIT
c++ -std=c++23 -Wall -Wextra -Werror -pthread -I"$HERE/../experimental" -I"$HERE/../host" "$HERE/native_profile_test.cpp" -o "$OUT"
"$OUT"
python3 "$HERE/static_profile_test.py" "$@"

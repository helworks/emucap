#!/bin/bash
# Portable pure fixture: compiles the ACTUAL facade CPP and Gate, never Native.
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-fxo-outer-pure.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 -B - "$HERE" "$OUT" "${1:-}" <<'PY'
from pathlib import Path
import hashlib,json,shutil,sys
here,out=map(Path,sys.argv[1:3]);adapter=here.parent
for name in ('native_fxo_lifetime.h','native_fxo_lifetime.cpp','fxo_lifecycle_gate.h','fxo_lifecycle_gate.cpp'):
    shutil.copyfile(adapter/'experimental'/name,out/name)
(out/'Emu').mkdir()
(out/'stdafx.h').write_text('// Fixture has no Native precompiled header.\n')
(out/'native_scheduler.h').write_text('''#pragma once
namespace emucap_rpcs3::native_scheduler { inline bool enabled(){return true;} }
''')
(out/'native_profile.h').write_text('''#pragma once
#include <string>
namespace emucap_rpcs3::native_profile {
struct Receipt {};
inline bool read(Receipt&,std::string& error){error.clear();return true;}
}
''')
(out/'Emu/IdManager.h').write_text('''#pragma once
struct OuterRootFixtureMap { bool emucap_created_nonempty() const {return true;} };
inline OuterRootFixtureMap fixture_map;
inline constexpr auto* g_fxo=&fixture_map;
''')
if sys.argv[3]:
    evidence=Path(sys.argv[3]);evidence.mkdir(parents=True,exist_ok=False)
    for name in ('native_fxo_lifetime.h','native_fxo_lifetime.cpp','fxo_lifecycle_gate.h','fxo_lifecycle_gate.cpp'):
        shutil.copyfile(out/name,evidence/name)
    shutil.copyfile(here/'fxo_outer_roots_test.cpp',evidence/'fxo_outer_roots_test.cpp')
    (evidence/'inputs.json').write_text(json.dumps({str(p.relative_to(out)):hashlib.sha256(p.read_bytes()).hexdigest()
        for p in out.rglob('*') if p.is_file()},indent=2)+'\n')
PY
CXX=${CXX:-c++}
"$CXX" -std=c++17 -Wall -Wextra -Werror -pthread -fexceptions -O0 \
  -DEMUCAP_RPCS3_FXO_LIFETIME_HOOKS=1 -I"$OUT" \
  -c "$OUT/native_fxo_lifetime.cpp" -o "$OUT/facade.o"
"$CXX" -std=c++17 -Wall -Wextra -Werror -pthread -fexceptions -O0 -I"$OUT" \
  "$HERE/fxo_outer_roots_test.cpp" "$OUT/facade.o" "$OUT/fxo_lifecycle_gate.cpp" -o "$OUT/check"
EMUCAP_RPCS3_FXO_LIFETIME=development-root-v1 "$OUT/check"
nm -C "$OUT/facade.o" > "$OUT/symbols.txt"
python3 -B - "$OUT" "${1:-}" <<'PY'
from pathlib import Path
import shutil,sys
out=Path(sys.argv[1]);text=(out/'symbols.txt').read_text()
actual=[line for line in text.splitlines() if 'outer_root_v1(' in line and ' T ' in line]
assert len(actual)==1,('new helper must have exactly one strong out-of-line definition',actual)
print(actual[0]);print('fixture object binds actual strong versioned helper; no Native/LTO claim')
if sys.argv[2]: shutil.copyfile(out/'symbols.txt',Path(sys.argv[2])/'symbols.txt')
PY

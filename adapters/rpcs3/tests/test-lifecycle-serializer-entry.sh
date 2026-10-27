#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-serializer-entry.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 -B - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import importlib.util,sys
here,out=map(Path,sys.argv[1:]);exp=here.parent/'experimental';sys.path.insert(0,str(exp))
spec=importlib.util.spec_from_file_location('lifecycle_recipe',exp/'apply-lifecycle-state-hooks.py')
recipe=importlib.util.module_from_spec(spec);spec.loader.exec_module(recipe)
(out/'stdafx.h').write_text('#pragma once\n')
(out/'fixture.h').write_text('''#pragma once
#include <atomic>
namespace utils {struct serial {unsigned writes=0;};}
struct ppu_thread {void save(utils::serial&);};
extern std::atomic<bool> fixture_saved;
extern void* const g_fxo;
''')
body='''#include "stdafx.h"
#include "fixture.h"
void ppu_thread::save(utils::serial& ar)
{
  ++ar.writes;
  fixture_saved.exchange(true);
}
'''
patched=recipe.serializer_frame(body,'\n')
assert recipe.serializer_frame(patched,'\n',True)==patched
(out/'serializer.cpp').write_text(patched)
t=(exp/'native_fxo_lifetime.cpp').read_text();start=t.index('void outer_root_v1(');end=t.index('\n}',start)+2
(out/'actual-outer-frame.inc').write_text(t[start:end]+'\n')
PY
c++ -std=c++20 -Wall -Wextra -Werror -fno-exceptions -I"$OUT" -I"$HERE/../experimental" \
  -c "$OUT/serializer.cpp" -o "$OUT/serializer.o"
c++ -std=c++20 -Wall -Wextra -Werror -pthread -I"$OUT" -I"$HERE/../experimental" \
  "$HERE/lifecycle_serializer_entry_test.cpp" "$HERE/../experimental/fxo_lifecycle_gate.cpp" \
  "$OUT/serializer.o" -o "$OUT/check"
"$OUT/check"

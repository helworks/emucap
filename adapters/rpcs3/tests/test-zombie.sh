#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/emucap-rpcs3-zombie.XXXXXX")
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
import ast
from pathlib import Path
import subprocess
import sys

here, out = map(Path, sys.argv[1:])
checkout = here.parent / 'work/rpcs3'
pin = '2d103407f8715a4feff64012bd2d195878965822'
assert subprocess.check_output(['git', '--no-optional-locks', '-C', str(checkout),
                                'rev-parse', 'HEAD'], text=True).strip() == pin
tree = ast.parse((here.parent / 'host/apply-hooks.py').read_text())
files = {}

class MemoryPath:
    def __init__(self, rel):
        self.rel = rel
    def read_text(self):
        if self.rel not in files:
            files[self.rel] = subprocess.check_output([
                'git', '--no-optional-locks', '-C', str(checkout),
                'show', f'{pin}:{self.rel}'], text=True)
        return files[self.rel]
    def write_text(self, value):
        files[self.rel] = value

tree.body = [n for n in tree.body if not isinstance(n, (ast.Import, ast.ImportFrom))]
exec(compile(tree, 'apply-hooks.py', 'exec'), {'Path': MemoryPath, 'print': lambda *a: None})
text = files['rpcs3/Emu/Cell/lv2/sys_ppu_thread.cpp']
start = text.index('void _sys_ppu_thread_exit(')
start = text.index('\n\t}\n\n\twhile (', start) + len('\n\t}\n\n')
end = text.index('\n\tif (old_ppu)', start)
out.joinpath('zombie_hook.inc').write_text(
    'static void actual_zombie_exit(Ppu& ppu) {\n' + text[start:end] + '\n}\n')
print('Compiling actual hook-applied zombie loop from pin', pin)
PY
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -pthread \
  -I"$HERE/../host" -I"$OUT" "$HERE/zombie_test.cpp" -o "$OUT/zombie-test"
"$OUT/zombie-test"

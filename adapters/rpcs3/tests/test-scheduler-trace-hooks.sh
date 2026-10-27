#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker via harness/continuation/linux-run.sh' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-scheduler-trace.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib
import subprocess
import sys
import tempfile

here, out = map(Path, sys.argv[1:])
recipe = here.parent / 'experimental/apply-scheduler-trace-hooks.py'
header = here.parent / 'host/emucap_rpcs3_pause.h'
base = header.read_bytes()
assert hashlib.sha256(base).hexdigest() == 'f908d0887174b7108b27aa0f51fbf8b271c42469352fb3aaa7f84f92436f2afe'
original_stat = header.stat()
relative = Path('rpcs3/Emu/emucap/emucap_rpcs3_pause.h')
failures, checks = [], 0

def check(condition, message):
    global checks
    checks += 1
    if not condition:
        failures.append(message)
        print('FAIL:', message, flush=True)

def run(root, optimized=False):
    return subprocess.run([sys.executable, *(['-O'] if optimized else []), str(recipe), str(root)],
                          capture_output=True, text=True)

def create(name, contents=base):
    root = out / name
    target = root / relative
    target.parent.mkdir(parents=True)
    target.write_bytes(contents)
    return root, target

def identity(path):
    value = path.stat()
    return path.read_bytes(), value.st_mtime_ns, value.st_ino, value.st_mode, value.st_nlink

def reject(root, targets, message, optimized=False):
    before = [identity(target) for target in targets]
    result = run(root, optimized)
    check(result.returncode != 0, message + ': rejected')
    check([identity(target) for target in targets] == before, message + ': no target write')

root, target = create('normal')
check(run(root).returncode == 0, 'normal application')
patched = target.read_bytes()
check(hashlib.sha256(patched).hexdigest() == '9c9ad512456f02eae829b364bad8b6e2cbef2afa24259fcf109ff413c1654ca2',
      'normal bytes match original legacy transformation')
saved = identity(target)
check(run(root).returncode == 0 and identity(target) == saved, 'second application preserves bytes/mtime/inode')
check(run(root, True).returncode == 0 and identity(target) == saved, 'optimized application is idempotent')
for name, content in [('original', base), ('patched', patched)]:
    directory = out / name
    directory.mkdir()
    (directory / header.name).write_bytes(content)

suffix = b'\n// Existing foreign EOF helper\nnamespace foreign_helper { inline int status() { return 17; } }\n'
eof_root, eof_target = create('eof', base + suffix)
check(run(eof_root).returncode == 0 and eof_target.read_bytes() == patched + suffix, 'preexisting EOF bytes preserved')
later = b'\n// Subsequent owner EOF helper\n'
eof_target.write_bytes(eof_target.read_bytes() + later)
saved = identity(eof_target)
check(run(eof_root).returncode == 0 and identity(eof_target) == saved, 'subsequent EOF bytes preserved on repeat')

mutants = {
    'unknown-field': base.replace(b'  mutable std::mutex mutex_;', b'  uint64_t unknown_field = 0;\n  mutable std::mutex mutex_;'),
    'changed-native-body': base.replace(b'    return actors_.size();', b'    return 0;'),
    'changed-include': base.replace(b'#include <map>', b'#include <set>'),
    'changed-footer': base.replace(b'} // namespace emucap_rpcs3', b'} // unknown namespace'),
    'changed-method': patched.replace(b'++running;', b'++parked;'),
    'duplicate-method': target.read_bytes(),  # replaced below with an actual duplicate
    'truncated': base[:-20],
}
method_start = patched.index(b'  std::vector<std::pair<std::string, uint64_t>> diagnostic_words()')
method_end = patched.index(b'  size_t actor_count()', method_start)
mutants['duplicate-method'] = patched[:method_start] + patched[method_start:method_end] + patched[method_start:]
for name, content in mutants.items():
    mutant_root, mutant = create(name, content)
    reject(mutant_root, [mutant], name)
    reject(mutant_root, [mutant], name + ' python -O', True)

with tempfile.TemporaryDirectory(prefix='rpcs3-trace-outside-', dir='/var/tmp') as outside:
    outside = Path(outside)
    external = outside / 'header.h'
    external.write_bytes(base)
    internal = out / 'inside.h'
    internal.write_bytes(base)
    for label, destination in [('inside', internal), ('outside', external)]:
        link_root, link = create('leaf-' + label)
        link.unlink()
        link.symlink_to(destination)
        reject(link_root, [destination], 'leaf symlink ' + label)
        check(link.is_symlink(), 'leaf symlink retained ' + label)
    for index, component in enumerate(('rpcs3', 'Emu', 'emucap')):
        link_root = out / ('parent-' + component)
        parent = link_root.joinpath(*relative.parts[:index])
        parent.mkdir(parents=True)
        foreign = outside / component
        destination = foreign.joinpath(*relative.parts[index + 1:])
        destination.parent.mkdir(parents=True)
        destination.write_bytes(base)
        (parent / component).symlink_to(foreign, target_is_directory=True)
        reject(link_root, [destination], 'parent symlink ' + component)
    alias = out / 'root-alias'
    alias.symlink_to(root, target_is_directory=True)
    reject(alias, [target], 'root symlink')
    ancestor = out / 'ancestor-alias'
    ancestor.symlink_to(out, target_is_directory=True)
    reject(ancestor / 'normal', [target], 'root ancestor symlink')
    escape = out / 'escape'
    escape.symlink_to(outside, target_is_directory=True)
    foreign_target = outside / relative
    foreign_target.parent.mkdir(parents=True, exist_ok=True)
    foreign_target.write_bytes(base)
    reject(escape, [foreign_target], 'root escapes tmp')
    reject(outside, [foreign_target], 'outside tmp root')
    hard_root, hard = create('hardlink')
    hard.unlink()
    hard.hardlink_to(external)
    reject(hard_root, [external], 'hardlink alias')

check(run(Path('/tmp')).returncode != 0, 'tmp itself rejected')
reject(root / '..' / 'normal', [target], 'parent traversal rejected')
missing = out / 'missing'
check(run(missing).returncode != 0 and not missing.exists(), 'missing root not created')
check(header.read_bytes() == base and header.stat().st_mtime_ns == original_stat.st_mtime_ns, 'real root header unchanged')
print(f'scheduler trace recipe: {checks - len(failures)}/{checks} checks PASS', flush=True)
if failures:
    raise SystemExit(1)
PY
c++ -std=c++17 -Wall -Wextra -Werror -pthread -DEMUCAP_SCHEDULER_TRACE_ORIGINAL \
  -I"$OUT/original" "$HERE/scheduler_trace_test.cpp" -o "$OUT/original-test"
c++ -std=c++17 -Wall -Wextra -Werror -pthread \
  -I"$OUT/patched" "$HERE/scheduler_trace_test.cpp" -o "$OUT/patched-test"
"$OUT/original-test" --layout > "$OUT/original-layout"
"$OUT/patched-test" --layout > "$OUT/patched-layout"
cmp "$OUT/original-layout" "$OUT/patched-layout"
echo "original/patched sizeof+alignof: $(cat "$OUT/patched-layout") PASS"
"$OUT/patched-test"

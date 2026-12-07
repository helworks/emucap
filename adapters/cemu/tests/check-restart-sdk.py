"""Read the existing Cemu compile record; syntax-check the maintained adapter only."""
from pathlib import Path
import hashlib
import json
import shlex
import subprocess
import tempfile

A = Path(__file__).resolve().parents[1]
record_path = A / 'work/Cemu/build-emucap/compile_commands.json'
records = json.loads(record_path.read_text())
rows = [row for row in records if Path(row['file']).name == 'emucap_cemu.cpp']
assert len(rows) == 1
row = rows[0]
original = Path(row['file'])
source = A / 'host/emucap_cemu.cpp'
headers = {}
for name in ['emucap_cemu.h', 'emucap_cemu_det.h', 'emucap_cemu_replay.h', 'emucap_cemu_cpu.h']:
    old, current = original.parent / name, A / 'host' / name
    assert old.read_bytes() == current.read_bytes(), 'SDK header drift: ' + name
    headers[str(current)] = hashlib.sha256(current.read_bytes()).hexdigest()
args = shlex.split(row['command'])
clean = []
skip = False
for value in args:
    if skip:
        skip = False
        continue
    if value in ['-o', '-MF', '-MT', '-MQ']:
        skip = True
    elif value not in ['-c', '-MD', '-MMD', '-MP', str(original)]:
        clean.append(value)
clean += ['-I' + str(original.parent), '-fsyntax-only', str(source)]
before = hashlib.sha256(source.read_bytes()).hexdigest()
run = subprocess.run(clean, cwd=row['directory'], text=True, capture_output=True)
print(json.dumps({'source': str(source), 'source_sha256': before,
                  'source_unchanged': hashlib.sha256(source.read_bytes()).hexdigest() == before,
                  'headers': headers, 'compile_record_sha256': hashlib.sha256(record_path.read_bytes()).hexdigest(),
                  'command': clean, 'exit_code': run.returncode, 'syntax_only': True,
                  'stderr': run.stderr[-6000:]}, indent=2))
raise SystemExit(run.returncode)

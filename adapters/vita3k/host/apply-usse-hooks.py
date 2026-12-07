"""Apply the bounded USSE arithmetic writeback fix to the pinned prepared checkout."""
from pathlib import Path
import subprocess

patch = Path(__file__).resolve().parents[1] / 'patches/0001-vtst-writeback.patch'
reverse = subprocess.run(['git', 'apply', '--reverse', '--check', str(patch)], capture_output=True, text=True)
if reverse.returncode == 0:
    print('usse writeback patch already applied')
else:
    forward = subprocess.run(['git', 'apply', '--check', str(patch)], capture_output=True, text=True)
    if forward.returncode:
        raise RuntimeError('Pinned USSE source does not match the complete forward or reverse patch: ' + forward.stderr)
    subprocess.run(['git', 'apply', str(patch)], check=True)
    print('usse writeback patch applied')

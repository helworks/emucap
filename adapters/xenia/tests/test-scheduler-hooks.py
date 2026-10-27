"""Apply the real production hooks to the pin; verify incremental reapplication.

This test constructs a small source fixture via git show; it never resets the
upstream work checkout or its build cache.
"""
import ast
from pathlib import Path
import subprocess
import sys
import tempfile

here=Path(__file__).resolve().parent
host=here.parent/'host'
source=Path(sys.argv[1]).resolve() if len(sys.argv)>1 else here.parent/'work/xenia-canary'
paths=set()
for name in ['apply-hooks.py','apply-det-hooks.py','apply-scheduler-hooks.py']:
    for node in ast.walk(ast.parse((host/name).read_text())):
        if not isinstance(node,ast.Constant) or not isinstance(node.value,str):continue
        path=node.value
        if '\n' in path:continue
        if path.startswith('src/xenia/') and '/app/emucap/' not in path and path.endswith(('.h','.cc','.inl','.txt')):paths.add(path)
        elif path.startswith(('cpu/','kernel/','gpu/','base/')) and path.endswith(('.h','.cc','.inl')):
            paths.add('src/xenia/'+path)
with tempfile.TemporaryDirectory(prefix='xenia-scheduler-hooks-') as tmp:
    root=Path(tmp)
    for path in sorted(paths):
        target=root/path;target.parent.mkdir(parents=True,exist_ok=True)
        target.write_bytes(subprocess.check_output(['git','-C',str(source),'show','HEAD:'+path]))
    (root/'src/xenia/app/emucap').mkdir(parents=True,exist_ok=True)
    for name in ['apply-hooks.py','apply-det-hooks.py']:
        subprocess.run([sys.executable,str(host/name)],cwd=root,check=True)
    checked=paths|{'src/xenia/app/emucap/emucap_xenia_scheduler.h',
                   'src/xenia/app/emucap/emucap_xenia_code_cache.h'}
    before={path:((root/path).read_bytes(),(root/path).stat().st_mtime_ns) for path in checked}
    subprocess.run([sys.executable,str(host/'apply-scheduler-hooks.py')],cwd=root,check=True)
    assert all((root/path).read_bytes()==value[0] for path,value in before.items()),'scheduler reapplication changed source'
    assert all((root/path).stat().st_mtime_ns==value[1] for path,value in before.items()),'scheduler reapplication invalidated build cache'
    mismatches=[path for path in sorted(paths) if (source/path).read_bytes()!=(root/path).read_bytes()]
    if mismatches:
        print('Work checkout differs from reproducible production hooks:',*mismatches,sep='\n')
        sys.exit(1)
print('emucap_xenia_scheduler_hooks_test: ok')

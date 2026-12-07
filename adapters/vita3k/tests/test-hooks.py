"""Apply all adapter hooks twice to a fresh pinned source view; require identical bytes/mtimes."""
from pathlib import Path
import runpy
import subprocess
import tempfile
import os

HERE=Path(__file__).resolve().parents[1]
SRC=HERE/'work/Vita3K'
# Only files touched by these hook scripts: no graph indexing or source reset.
files={
'cmake/qt6.cmake', 'vita3k/display/src/display.cpp', 'vita3k/ctrl/src/ctrl.cpp',
'vita3k/sdl-frontend/src/frame_host.cpp', 'vita3k/sdl-frontend/src/session.cpp',
'vita3k/sdl-frontend/CMakeLists.txt', 'vita3k/kernel/src/thread.cpp',
'vita3k/kernel/include/kernel/thread/thread_state.h', 'vita3k/kernel/include/kernel/thread/wait.h',
'vita3k/kernel/include/kernel/sync_primitives.h', 'vita3k/kernel/src/sync_primitives.cpp',
'vita3k/modules/SceKernelThreadMgr/SceThreadmgr.cpp', 'vita3k/cpu/src/dynarmic_cpu.cpp',
'vita3k/rtc/src/rtc.cpp', 'vita3k/modules/SceLibKernel/SceLibRng.cpp',
'vita3k/modules/SceSblSsMgr/SceSblRng.cpp', 'vita3k/interface.cpp',
'vita3k/modules/SceLibKernel/SceLibKernel.cpp', 'vita3k/renderer/include/renderer/commands.h',
'vita3k/renderer/src/sync.cpp', 'vita3k/renderer/src/batch.cpp',
'vita3k/modules/SceGxm/SceGxm.cpp', 'vita3k/renderer/include/renderer/gxm_types.h', 'vita3k/modules/SceAudio/SceAudio.cpp', 'vita3k/io/src/io.cpp',
'vita3k/shader/src/translator/branch_cond.cpp', 'vita3k/shader/include/shader/usse_translator.h',
'vita3k/shader/include/shader/spirv_recompiler.h',
}
with tempfile.TemporaryDirectory(prefix='vita-hooks-') as temp:
    root=Path(temp)
    for rel in files:
        p=root/rel; p.parent.mkdir(parents=True,exist_ok=True)
        p.write_bytes(subprocess.check_output(['git','-C',str(SRC),'show','HEAD:'+rel]))
    (root/'vita3k/util/include/util').mkdir(parents=True)
    original=Path.cwd()
    os.chdir(root)
    try:
        for script in ('apply-hooks.py','apply-det-hooks.py','apply-capture-hooks.py','apply-usse-hooks.py'):
            runpy.run_path(str(HERE/'host'/script),run_name='__main__')
        before={str(p.relative_to(root)):(p.read_bytes(),p.stat().st_mtime_ns) for p in root.rglob('*') if p.is_file()}
        for script in ('apply-hooks.py','apply-det-hooks.py','apply-capture-hooks.py','apply-usse-hooks.py'):
            runpy.run_path(str(HERE/'host'/script),run_name='__main__')
        after={str(p.relative_to(root)):(p.read_bytes(),p.stat().st_mtime_ns) for p in root.rglob('*') if p.is_file()}
        assert before==after, 'hook reapplication changed bytes or incremental-cache timestamps'
    finally:
        os.chdir(original)
print('PASS: fresh pinned source hooks and byte/mtime idempotence')

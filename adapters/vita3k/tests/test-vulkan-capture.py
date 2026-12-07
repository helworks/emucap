"""Require the native Vulkan capture callback at the completed render boundary."""
from pathlib import Path
import runpy, os, tempfile
ROOT=Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp)/'vita3k/renderer/src/batch.cpp';p.parent.mkdir(parents=True)
 p.write_text('struct FeatureState;\nvoid (*g_emucap_render_begin_hook)() = nullptr;\n'+'        if (g_emucap_render_begin_hook) g_emucap_render_begin_hook();\n        state.render_frame(display, gxm, mem);\n        state.swap_window();\n        state.async_flip_requested.store(false, std::memory_order_relaxed);\n')
 old=Path.cwd();os.chdir(tmp)
 try:
  script=ROOT/'host/apply-capture-hooks.py'
  assert script.exists(), 'Missing renderer-independent capture hook; Vulkan never publishes an image'
  runpy.run_path(str(script),run_name='__main__')
  content=p.read_bytes();mtime=p.stat().st_mtime_ns
  runpy.run_path(str(script),run_name='__main__')
  assert p.read_bytes()==content and p.stat().st_mtime_ns==mtime
  s=content.decode();assert s.index('state.swap_window();')<s.index('g_emucap_render_capture_hook(state, display)')<s.index('state.async_flip_requested.store')
 finally:os.chdir(old)
print('PASS: native Vulkan capture boundary and idempotent source patch')

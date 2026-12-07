"""Publish native Vulkan readback after the render queue has submitted the frame."""
from pathlib import Path

p = Path('vita3k/renderer/src/batch.cpp')
s = p.read_text()
declaration = 'void (*g_emucap_render_capture_hook)(renderer::State&, DisplayState&) = nullptr;'
if declaration not in s:
    anchor = 'void (*g_emucap_render_begin_hook)() = nullptr;'
    assert s.count(anchor) == 1
    s = s.replace(anchor, anchor + '\n' + declaration)
call = '        if (g_emucap_render_capture_hook) g_emucap_render_capture_hook(state, display);'
if call not in s:
    anchor = '        state.swap_window();\n        state.async_flip_requested'
    assert s.count(anchor) == 1
    s = s.replace(anchor, '        state.swap_window();\n' + call + '\n        state.async_flip_requested')
if s != p.read_text():
    p.write_text(s)

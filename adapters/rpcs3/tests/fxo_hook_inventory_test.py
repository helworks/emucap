#!/usr/bin/env python3
"""Bounded lexer regression; not a Native execution/alias coverage proof."""
import importlib.util
from pathlib import Path
import sys

sys.dont_write_bytecode = True
experimental = Path(__file__).resolve().parents[1] / 'experimental'
sys.path.insert(0, str(experimental))
spec = importlib.util.spec_from_file_location('fxo_hooks', experimental / 'apply-fxo-lifetime-hooks.py')
hooks = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hooks)

sample = r'''
auto delay = 10'000;
g_fxo->need<PauseWorker>();
auto address = 0xffff'ffff;
g_fxo->init<Renderer>();
char escaped = '\'';
char quote = '"';
char prefixed = L'x';
g_fxo->reset();
// g_fxo->clear();
/* g_fxo->save(ar); */
const char* text = "g_fxo->init<Fake>();";
'''
actual = [match[1] for match in hooks.CALL.finditer(hooks.code_only(sample))]
assert actual == ['need', 'init', 'reset'], actual
source = experimental.parent / 'work/rpcs3'
rows = hooks.inventory(source)
sites = {(row['path'], site['method'], site['line']) for row in rows for site in row['sites']}
for path, method, line in (
    ('rpcs3/Emu/System.cpp', 'need', 3096),
    ('rpcs3/Emu/RSX/RSXThread.cpp', 'init', 847),
    ('rpcs3/Emu/Cell/PPUThread.cpp', 'init', 3004),
    ('rpcs3/Emu/Cell/PPUModule.cpp', 'init', 1523),
):
    assert (path, method, line) in sites, (path, method, line)
assert len(sites) == 72, len(sites)
print('FXO lexer: digit separators/character literals/comments/strings and 72 pinned direct sites PASS; header emitters/aliases remain open')

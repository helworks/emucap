#!/usr/bin/env python3
"""Two exact root seams; synthetic pin inventory, actual recipe/overlay IO.

The fixture does not claim Native Git/emitter/LTO coverage. SDK checks are separate.
"""
from pathlib import Path
import hashlib
import importlib.util
import json
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
EXPERIMENTAL = Path(__file__).resolve().parents[1] / 'experimental'
sys.path.insert(0, str(EXPERIMENTAL))
spec = importlib.util.spec_from_file_location('outer_recipe', EXPERIMENTAL / 'apply-fxo-lifetime-hooks.py')
recipe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(recipe)

SYSTEM = Path('rpcs3/Emu/System.cpp')
MMAPPER = Path('rpcs3/Emu/Cell/lv2/sys_mmapper.cpp')
TYPEMAP = Path('rpcs3/util/fixed_typemap.hpp')
SIGNATURES = {
    SYSTEM: 'void init_fxo_for_exec(utils::serial* ar, bool full = false)\n{\n',
    MMAPPER: 'void init_system_shared_memory()\n{\n',
}
BODIES = {
    SYSTEM: '''\tScope cleanup;
\tif (full) { g_fxo->need<Main>(); return; }
\tg_fxo->init(false, ar, [](){ first_drain(); });
\trenderer(); input();
\tsecond_drain();
''',
    MMAPPER: '''\tScope cleanup;
\tfor (auto key : {10'000, 20'000}) {
\t\timport([&] { g_fxo->need<Shared>(); });
\t}
''',
}
SYMBOLS = {SYSTEM: 'init_fxo_for_exec', MMAPPER: 'init_system_shared_memory'}
POSTFIX = '\n\t});\n}'


def prefix(symbol):
    return ('\t// EMUCAP_FXO_OUTER_ROOT_V1:' + symbol + '\n'
            '\treturn emucap_rpcs3::native_fxo_lifetime::outer_root_v1(g_fxo, [&]() {\n')


class OuterRecipeTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix='rpcs3-outer-recipe-')
        self.addCleanup(self.directory.cleanup)
        base = Path(self.directory.name)
        self.source, self.overlay = base / 'source', base / 'overlay'
        self.originals = {
            SYSTEM: ('#include "stdafx.h"\n' + SIGNATURES[SYSTEM] + BODIES[SYSTEM] + '}\n'
                     'void Emulator::Init()\n{\n}\n'
                     'void Emulator::Kill(bool allow_autoexit, bool savestate, savestate_stage* save_stage)\n{\n}\n'
                     'void Emulator::CleanUp()\n{\n}\n'
                     '// FOREIGN_HELPER_EOF_KEEP\n'),
            MMAPPER: '#include "stdafx.h"\n' + SIGNATURES[MMAPPER] + BODIES[MMAPPER] + '}\n// OTHER_EOF_KEEP\n',
            TYPEMAP: '#pragma once\n\t\tbool is_init() const noexcept\n\t\t{\n\t\t\treturn m_info != nullptr;\n\t\t}\n',
        }
        for name, text in self.originals.items():
            target = self.source / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(text)
        target = self.overlay / TYPEMAP
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(self.originals[TYPEMAP])

    def invoke(self):
        def fixture_git(args, **kwargs):
            if args[-2:] == ['rev-parse', 'HEAD']:
                return recipe.PIN + '\n'
            if args[-4:] == ['ls-tree', '-r', '--name-only', recipe.PIN]:
                return '\n'.join(str(p) for p in self.originals) + '\n'
            self.fail(('unexpected fixture process', args, kwargs))
        with patch.object(recipe.subprocess, 'check_output', side_effect=fixture_git):
            recipe.apply(self.source, self.overlay)

    def snapshot(self):
        return {str(p.relative_to(self.overlay)): p.read_bytes()
                for p in self.overlay.rglob('*') if p.is_file()}

    def test_complete_bodies_idempotent_and_source_unchanged(self):
        self.invoke()
        manifest = json.loads((self.overlay / 'fxo-lifetime-manifest.json').read_text())
        roots = {r['symbol']: r for r in manifest.get('outer_roots', [])}
        self.assertEqual(set(roots), set(SYMBOLS.values()), 'both actual whole-body outer roots are required')
        for name, symbol in SYMBOLS.items():
            result = (self.overlay / name).read_text()
            begin = result.index(SIGNATURES[name]) + len(SIGNATURES[name])
            self.assertTrue(result[begin:].startswith(prefix(symbol)))
            begin += len(prefix(symbol))
            end = result.index(POSTFIX, begin)
            expected = BODIES[name].replace('g_fxo->', 'emucap_rpcs3::native_fxo_lifetime::access_v1(g_fxo).')
            self.assertEqual(result[begin:end], expected, 'original composed body bytes must remain intact')
            self.assertEqual(roots[symbol]['body_sha256'], hashlib.sha256(expected.encode()).hexdigest())
            self.assertIn('EOF_KEEP', result)
        self.assertFalse(manifest['complete_hook_coverage'])
        first = self.snapshot()
        self.invoke()
        self.assertEqual(self.snapshot(), first, 'second apply must change no bytes')
        for name, text in self.originals.items():
            self.assertEqual((self.source / name).read_text(), text)

    def test_second_root_drift_rejects_before_any_write(self):
        target = self.source / MMAPPER
        target.write_text(target.read_text().replace('init_system_shared_memory()', 'init_system_shared_memory(int drift)'))
        before = self.snapshot()
        with self.assertRaisesRegex(SystemExit, 'outer root'):
            self.invoke()
        self.assertEqual(self.snapshot(), before)

    def test_existing_wrapper_tamper_and_duplicate_reject_atomically(self):
        self.invoke()
        target = self.overlay / SYSTEM
        original = target.read_text()
        for changed in (
            original.replace('outer_root_v1(g_fxo', 'different_frame(g_fxo', 1),
            original + '\n' + SIGNATURES[SYSTEM] + '}\n',
        ):
            target.write_text(changed)
            before = self.snapshot()
            with self.assertRaisesRegex(SystemExit, 'outer root'):
                self.invoke()
            self.assertEqual(self.snapshot(), before)


if __name__ == '__main__':
    unittest.main()

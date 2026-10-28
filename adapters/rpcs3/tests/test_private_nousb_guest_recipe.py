#!/usr/bin/env python3
"""Focal source contract checks, run only through the Docker runner."""
from pathlib import Path
import argparse
import importlib.util
import re
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path('/home/helena/dev/helworks-emu')
HERE = Path(__file__).resolve().parents[1]
SDK = ROOT / 'emucap/adapters/rpcs3/work/rpcs3'
CELL = Path('rpcs3/Emu/Cell')
TARGETS = [CELL/'lv2/sys_usbd.cpp', CELL/'lv2/lv2.cpp',
           CELL/'Modules/cellUsbd.cpp', CELL/'Modules/cellUsbpspcm.cpp']
QUERY = 'emucap_rpcs3::private_nousb::guest_unavailable_v1()'
GUARD = '\tif (' + QUERY + ') return not_an_error(CELL_ENOTSUP);\n'
BASELINE = False

def functions(text):
    return list(re.finditer(r'^error_code ((?:sys_usbd_|cellUsbd|cellUsbPspcm)\w+)\([^\n]*\)\n\{\n', text, re.M))

def load_recipe():
    path = HERE/'experimental/apply-private-nousb-guest-hooks.py'
    spec = importlib.util.spec_from_file_location('guest_recipe', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module

class GuestRecipeTests(unittest.TestCase):
    def test_guards_precede_all_guest_effects(self):
        # Removing a guard, moving it below wait/log, or success=0 must fail.
        with tempfile.TemporaryDirectory(prefix='nousb-guest-contract-') as tmp:
            tree = Path(tmp)
            if not BASELINE:
                load_recipe().apply(SDK, tree)
            counts = []
            for relative in (TARGETS[0], *TARGETS[2:]):
                text = ((SDK if BASELINE else tree)/relative).read_text()
                entries = functions(text)
                counts.append(len(entries))
                for match in entries:
                    with self.subTest(function=match[1]):
                        self.assertTrue(text[match.end():].startswith(GUARD),
                                        match[1]+' reaches original effects before NoUSB rejection')
            self.assertEqual(counts, [25, 29, 27])

    def test_nullslots_and_direct_callables_are_guarded(self):
        with tempfile.TemporaryDirectory(prefix='nousb-guest-slots-') as tmp:
            tree = Path(tmp)
            if not BASELINE:
                load_recipe().apply(SDK, tree)
            text = ((SDK if BASELINE else tree)/TARGETS[1]).read_text()
            for slot in (552, 553, 554, 555, 557):
                line = next(line for line in text.splitlines() if re.search(r'//'+str(slot)+r'\b', line))
                self.assertIn('private_nousb_null_func,', line, 'unprotected slot '+str(slot))
            self.assertEqual(text.count('BIND_PRIVATE_NOUSB_SYSC(sys_usbd_'), 25)
            signature = 'extern void ppu_execute_syscall(ppu_thread& ppu, u64 code)\n{\n'
            start = text.index(signature)
            end = text.index('extern ppu_intrp_func_t ppu_get_syscall', start)
            body = text[start:end]
            self.assertLess(body.index('private_nousb_reject_usb_'), body.index('g_fxo->'))

    def test_composition_and_normal_bytes(self):
        if BASELINE:
            self.skipTest('baseline guard RED only')
        recipe = load_recipe()
        with tempfile.TemporaryDirectory(prefix='nousb-guest-compose-') as tmp:
            tree = Path(tmp)
            relative = TARGETS[0]
            original = (SDK/relative).read_text()
            # Independent birth modifications before the HLE section + EOF.
            birth = original.replace('usb_handler_thread::usb_handler_thread()\n{\n',
                'usb_handler_thread::usb_handler_thread()\n{\n\t// BIRTH_OWNER_SENTINEL\n', 1)
            birth += '\n// BIRTH_OWNER_EOF_SENTINEL\n'
            target = tree/relative
            target.parent.mkdir(parents=True)
            target.write_text(birth)
            recipe.apply(SDK, tree)
            snapshots = {r:(tree/r).read_bytes() for r in (*TARGETS,recipe.MANIFEST)}
            recipe.apply(SDK, tree)
            self.assertEqual(snapshots, {r:(tree/r).read_bytes() for r in (*TARGETS,recipe.MANIFEST)})
            for r in TARGETS:
                expected = birth if r == relative else (SDK/r).read_text()
                self.assertEqual(recipe.unpatch(r, (tree/r).read_text()), expected)

    def test_mutated_seam_rejected_before_any_commit(self):
        if BASELINE:
            self.skipTest('baseline guard RED only')
        recipe = load_recipe()
        for kind in ('duplicate', 'missing', 'partial-marker'):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory(prefix='nousb-guest-bad-') as tmp:
                tree=Path(tmp)
                relative=TARGETS[-1]
                text=(SDK/relative).read_text()
                seam='error_code cellUsbPspcmInit()\n{\n'
                if kind=='duplicate': text+=seam+'\treturn CELL_OK;\n}\n'
                elif kind=='missing': text=text.replace(seam, seam.replace('Init','Changed'),1)
                else: text=text.replace(seam,seam+'\t// EMUCAP_PRIVATE_NOUSB_GUEST:corrupt\n',1)
                target=tree/relative
                target.parent.mkdir(parents=True)
                target.write_text(text)
                before=target.read_bytes()
                with self.assertRaises(SystemExit): recipe.apply(SDK,tree)
                self.assertEqual(target.read_bytes(),before)
                self.assertFalse((tree/TARGETS[0]).exists())

    def test_pin_and_source_hash_drift_reject_before_commit(self):
        if BASELINE:self.skipTest('baseline guard RED only')
        recipe=load_recipe()
        for kind in ('pin','source','error-header'):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory(prefix='nousb-source-mutant-') as tmp:
                root=Path(tmp)
                source=root/'sdk-copy'
                destination=root/'overlay'
                for rel in (*TARGETS,recipe.ERROR_HEADER):
                    target=source/rel
                    target.parent.mkdir(parents=True,exist_ok=True)
                    target.write_bytes((SDK/rel).read_bytes())
                if kind!='pin':
                    rel=TARGETS[-1] if kind=='source' else recipe.ERROR_HEADER
                    target=source/rel
                    target.write_bytes(target.read_bytes()+b'\n// SOURCE_DRIFT_MUTANT\n')
                pin='wrong-pin' if kind=='pin' else recipe.PIN
                # Only Git identity is injected. Real copied source bytes are
                # mutated and pass through apply's actual SHA/preflight logic.
                with patch.object(recipe.subprocess,'check_output',return_value=pin+'\n'):
                    with self.assertRaises(SystemExit):recipe.apply(source,destination)
                self.assertFalse(destination.exists())

    def test_unsafe_overlay_links_reject_before_write(self):
        if BASELINE:self.skipTest('baseline guard RED only')
        recipe=load_recipe()
        for kind in ('symlink','hardlink'):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory(prefix='nousb-link-mutant-') as tmp:
                tree=Path(tmp)/'overlay'
                outside=Path(tmp)/'outside'
                outside.write_text('outside sentinel')
                target=tree/TARGETS[-1]
                target.parent.mkdir(parents=True)
                if kind=='symlink':target.symlink_to(outside)
                else:target.hardlink_to(outside)
                with self.assertRaises(SystemExit):recipe.apply(SDK,tree)
                self.assertEqual(outside.read_text(),'outside sentinel')
                self.assertFalse((tree/TARGETS[0]).exists())

if __name__=='__main__':
    if not Path('/.dockerenv').exists(): raise SystemExit('Docker required')
    parser=argparse.ArgumentParser()
    parser.add_argument('--baseline',action='store_true')
    args,rest=parser.parse_known_args()
    BASELINE=args.baseline
    unittest.main(argv=['test_guest_recipe.py',*rest])

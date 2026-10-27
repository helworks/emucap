#!/usr/bin/env python3
"""Actual pinned source fixture, /tmp only; no Native compile or execution."""
from pathlib import Path
import hashlib,importlib.util,json,shutil,sys,tempfile,unittest
sys.dont_write_bytecode=True
ADAPTER=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ADAPTER/'experimental'))
RECIPE=ADAPTER/'experimental/apply-native-input-hooks.py'
if not RECIPE.is_file():raise SystemExit('missing private input recipe')
spec=importlib.util.spec_from_file_location('input_recipe',RECIPE)
recipe=importlib.util.module_from_spec(spec);spec.loader.exec_module(recipe)
SOURCE=ADAPTER/'work/rpcs3'

class RecipeTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='rpcs3-input-recipe-');self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)/'overlay';self.root.mkdir()
        self.base={p:(SOURCE/p).read_text() for p in recipe.TARGETS}
        for relative,text in self.base.items():
            path=self.root/relative;path.parent.mkdir(parents=True,exist_ok=True)
            path.write_text(text+'\n// FOREIGN_HELPER_EOF_KEEP\n')
    def snapshot(self):return {str(p.relative_to(self.root)):p.read_bytes() for p in self.root.rglob('*') if p.is_file()}
    def invoke(self):recipe.apply(SOURCE,self.root)
    def test_actual_seams_twice_and_native_services_unchanged(self):
        before={p:hashlib.sha256((SOURCE/p).read_bytes()).hexdigest() for p in recipe.TARGETS}
        self.invoke();first=self.snapshot();self.invoke();self.assertEqual(first,self.snapshot())
        for relative,data in self.snapshot().items():
            if relative.endswith('.json'):continue
            self.assertTrue(data.endswith(b'// FOREIGN_HELPER_EOF_KEEP\n'))
        main=(self.root/'rpcs3/main_application.cpp').read_text()
        self.assertIn('CreatorV1 emucap_input_creator;',main)
        self.assertIn('native_input_profile::requested() ? nullptr : get_thread()',main)
        cell=(self.root/'rpcs3/Emu/Cell/Modules/cellPad.cpp').read_text()
        # Preserve complete actual init: sys_config_start still creates Native
        # continuation and its event/dequeue/delay semantics stay unsupported.
        def body(text,start,end):return text[text.index(start):text.index(end,text.index(start))]
        self.assertEqual(body(cell,'error_code cellPadInit(','error_code cellPadEnd('),
                         body(self.base[Path('rpcs3/Emu/Cell/Modules/cellPad.cpp')],
                              'error_code cellPadInit(','error_code cellPadEnd('))
        for name in ('cellPadSetSensorMode','cellPadSetPortSetting'):
            function=cell[cell.index('error_code '+name+'('):]
            self.assertLess(function.index('CELL_PAD_ERROR_UNSUPPORTED_GAMEPAD'),function.index('std::lock_guard'))
        manifest=json.loads((self.root/recipe.MANIFEST).read_text())
        self.assertFalse(manifest['admission_supported']);self.assertFalse(manifest['complete_writer_coverage'])
        self.assertEqual(before,{p:hashlib.sha256((SOURCE/p).read_bytes()).hexdigest() for p in recipe.TARGETS})
    def test_last_target_symlink_hardlink_and_parent_before_any_write(self):
        relative=recipe.TARGETS[-1];leaf=self.root/relative;outside=Path(self.temp.name)/'outside'
        outside.write_bytes(leaf.read_bytes())
        for mode in ('leaf','parent','hardlink'):
            saved=leaf.read_bytes();leaf.unlink()
            if mode=='leaf':leaf.symlink_to(outside)
            elif mode=='hardlink':leaf.hardlink_to(outside)
            else:
                parent=leaf.parent;renamed=parent.with_name(parent.name+'-saved');parent.rename(renamed)
                parent.symlink_to(renamed,target_is_directory=True)
            before=self.snapshot()
            with self.assertRaises((SystemExit,OSError,ValueError)):self.invoke()
            self.assertEqual(before,self.snapshot())
            if mode=='parent':
                leaf.parent.unlink();renamed.rename(leaf.parent)
            else:leaf.unlink()
            leaf.write_bytes(saved)
    def test_unknown_header_and_conflicting_patch_are_atomic(self):
        header=self.root/'rpcs3/Input/pad_thread.h';original=header.read_text()
        header.write_text(original.replace('class pad_thread\n{','class pad_thread\n{\n int unknown_field;'))
        before=self.snapshot()
        with self.assertRaises(SystemExit):self.invoke()
        self.assertEqual(before,self.snapshot())
        header.write_text(original);self.invoke()
        target=self.root/'rpcs3/Input/pad_thread.cpp'
        target.write_text(target.read_text().replace('run_private_v1(*this)','run_private_v1_unknown(*this)'))
        before=self.snapshot()
        with self.assertRaises(SystemExit):self.invoke()
        self.assertEqual(before,self.snapshot())
    def test_outside_tmp_and_source_ancestor_rejected(self):
        for destination in (SOURCE,SOURCE.parent,Path('/var/tmp/rpcs3-input-forbidden')):
            with self.assertRaises(SystemExit):recipe.apply(SOURCE,destination)
        alias=Path(self.temp.name)/'alias';alias.symlink_to(self.root,target_is_directory=True)
        before=self.snapshot()
        with self.assertRaises(SystemExit):recipe.apply(SOURCE,alias)
        self.assertEqual(before,self.snapshot())
    def test_bootstrap_before_backup_seal_and_actual_worker_join(self):
        self.invoke()
        system=(self.root/'rpcs3/Emu/System.cpp').read_text()
        select=system.index('native_input_profile::select_before_backup_v1')
        backup=system.index('// Backup config',select)
        seal=system.index('native_profile::seal_resolved_before_fxo',backup)
        confirm=system.index('native_input_profile::confirm_static_seal_v1',seal)
        self.assertLess(select,backup);self.assertLess(backup,seal);self.assertLess(seal,confirm)
        self.assertIn('return game_boot_result::currently_restricted;',system[select:backup])
        self.assertIn('m_config_mode != cfg_mode::config_override',system[select-400:select])
        main=(self.root/'rpcs3/main_application.cpp').read_text()
        creator=main.index('CreatorV1 emucap_input_creator;')
        finish=main.index('finish_birth_v1(*emucap_input_actual)',creator)
        self.assertLess(finish,main.index('qt_events_aware_op',creator))
        save=system[system.index('void Emulator::SaveSettings('):]
        self.assertLess(save.index('ConfigWriterV1'),save.index('fs::pending_file'))
        audio=(self.root/'rpcs3/Emu/Audio/audio_utils.cpp').read_text()
        volume=audio[audio.index('void change_volume('):]
        self.assertLess(volume.index('reject_external_v1'),volume.index('g_fxo->'))
        self.assertLess(volume.index('reject_external_v1'),volume.index('g_cfg.audio.volume'))
    def test_gyro_preserves_actual_disabled_return_before_writer_guard(self):
        self.invoke()
        gyro=(self.root/'rpcs3/Input/mouse_gyro_handler.cpp').read_text()
        body=gyro[gyro.index('void mouse_gyro_handler::handle_event('):gyro.index('void mouse_gyro_handler::apply_gyro(')]
        self.assertLess(body.index('if (!m_enabled)'),body.index('reject_external_v1'))
        self.assertLess(body.index('reject_external_v1'),body.index('switch (ev->type())'))

if __name__=='__main__':unittest.main()

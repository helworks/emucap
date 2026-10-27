#!/usr/bin/env python3
"""Portable preparation contract; never launches RPCS3 or uses clock verdicts."""
from pathlib import Path
import importlib.util,json,os,sys,tempfile,unittest
from unittest.mock import patch
sys.dont_write_bytecode=True
ADAPTER=Path(__file__).resolve().parents[1]
WRAPPER=ADAPTER/'experimental/private-input-profile-exec.py'
if not WRAPPER.is_file():raise SystemExit('missing private input generation wrapper')
spec=importlib.util.spec_from_file_location('input_exec',WRAPPER)
wrapper=importlib.util.module_from_spec(spec);spec.loader.exec_module(wrapper)
BASE=('Core:\n  PPU Decoder: Interpreter (static)\n  SPU Decoder: Interpreter (static)\n'
      +''.join('  '+field+': false\n' for field in ('LLVM Precompilation','SPU Cache','PPU Profiler',
          'SPU Profiler','PPU Debug','SPU Debug','PPU Calling History'))
      +'  Libraries Control:\n    - "libgcm_sys.sprx:hle"\nVideo:\n  Renderer: Vulkan\n'
      +'Audio:\n  Renderer: Null\n# original UTF8 bytes: ç and final comment\n')

class PreparationTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory(prefix='rpcs3-input-exec-');self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name);self.generation=self.root/'generation';self.generation.mkdir()
        self.config=self.generation/'emucap-rpcs3.yml';self.config.write_bytes(BASE.encode())
        self.argv=['--no-gui','--config',str(self.config),'guest.self']
    def prepare(self):return wrapper.prepare(self.argv,self.generation)
    def snapshot(self):return {str(p.relative_to(self.generation)):p.read_bytes()
        for p in self.generation.rglob('*') if p.is_file()}
    def test_frozen_bytes_and_no_process_execution(self):
        result=self.prepare();bundle=Path(result['bundle']);receipt=wrapper.verify(bundle)
        main=(bundle/'emucap-rpcs3.yml').read_bytes();input_bytes=(bundle/'input-config.yml').read_bytes()
        self.assertTrue(main.startswith(BASE.encode()));self.assertEqual(self.config.read_bytes(),BASE.encode())
        self.assertIn(b'  Mouse: "Null"\n',main);self.assertIn(b'  Mouse-based gyro enabled: false\n',main)
        players=json.loads(input_bytes);self.assertEqual(len(players),7)
        for player in players.values():self.assertEqual(player,{'Handler':'Null','Device':'Null','Buddy Device':''})
        self.assertEqual(result['argv'][result['argv'].index('--config')+1],str(bundle/'emucap-rpcs3.yml'))
        self.assertEqual(receipt['admission_supported'],False)
        with patch.object(wrapper.os,'execv',side_effect=AssertionError('executed a process')):
            with self.assertRaisesRegex(RuntimeError,'not wired'):wrapper.execute(bundle,'/arbitrary/native')
    def test_divergent_invalid_and_missing_policy_before_any_write(self):
        cases=[BASE+'Input/Output:\n  Mouse: Basic\n',BASE+'Input/Output:\n  Mouse: "Null"\n  Mouse: "Null"\n',
            BASE+'Input/Output:\n  Mouse:\n',BASE+'Input/Output:\n  Mouse-based gyro enabled: true\n',
            BASE+'Input/Output:\n  <<: *unknown\n',BASE+'Core:\n',BASE.replace('SPU Cache: false','SPU Cache: true'),
            BASE.replace('  PPU Decoder: Interpreter (static)\n',''),BASE+'\x00',BASE+'\tbad\n',
            BASE.replace('  SPU Cache: false\n','  SPU Cache: false\n  SPU Cache: true\n')]
        for bad in cases:
            with self.subTest(bad=bad[-60:]):
                self.config.write_bytes(bad.encode());before=self.snapshot()
                with self.assertRaises((ValueError,OSError)):self.prepare()
                self.assertEqual(self.snapshot(),before)
        self.config.unlink()
        with self.assertRaises((ValueError,OSError)):self.prepare()
    def test_existing_null_policy_preserves_all_other_bytes(self):
        data=BASE+'Input/Output:\n  Mouse: "Null"\n  Background input enabled: false\n'
        self.config.write_text(data);result=self.prepare()
        selected=(Path(result['bundle'])/'emucap-rpcs3.yml').read_text()
        self.assertIn('  Background input enabled: false\n',selected)
        self.assertTrue(selected.startswith(BASE));self.assertEqual(self.config.read_text(),data)
    def test_arguments_and_paths_are_bounded(self):
        for argv in ([],['--config'],self.argv+['--config',str(self.config)],
                     ['--config='+str(self.config),'guest.self']):
            with self.assertRaises(ValueError):wrapper.prepare(argv,self.generation)
        outside=self.root/'outside.yml';outside.write_text(BASE)
        for mode in ('symlink','hardlink'):
            self.config.unlink()
            if mode=='symlink':self.config.symlink_to(outside)
            else:os.link(outside,self.config)
            with self.assertRaises((ValueError,OSError)):self.prepare()
            self.assertEqual(outside.read_text(),BASE)
        self.config.unlink();self.config.write_text(BASE)
        alias=self.root/'alias';alias.symlink_to(self.generation,target_is_directory=True)
        with self.assertRaises((ValueError,OSError)):wrapper.prepare(self.argv,alias)
    def test_bundle_tampering_missing_files_and_aliases_reject(self):
        result=self.prepare();bundle=Path(result['bundle']);path=bundle/'input-config.yml'
        original=path.read_bytes();path.chmod(0o600);path.write_bytes(original+b' ')
        with self.assertRaises((ValueError,OSError)):wrapper.verify(bundle)
        path.write_bytes(original);self.assertEqual(wrapper.verify(bundle)['profile'],'digital-v1')
        path.unlink()
        with self.assertRaises((ValueError,OSError)):wrapper.verify(bundle)
        outside=self.root/'same-bytes';outside.write_bytes(original);path.symlink_to(outside)
        with self.assertRaises((ValueError,OSError)):wrapper.verify(bundle)
    def test_two_fresh_plan_cannot_execute_or_claim_bootstrap(self):
        path=Path(__file__).resolve().parents[4]/'harness/continuation/rpcs3-private-input-menu.py'
        spec=importlib.util.spec_from_file_location('menu_prepare',path)
        harness=importlib.util.module_from_spec(spec);spec.loader.exec_module(harness)
        first=self.prepare();other=self.root/'fresh';other.mkdir();other_config=other/'emucap-rpcs3.yml';other_config.write_text(BASE)
        second=wrapper.prepare(['--no-gui','--config',str(other_config),'guest.self'],other)
        plan=harness.plan([first['bundle'],second['bundle']])
        self.assertEqual(len(plan['taps']),6);self.assertFalse(plan['native_bootstrap_proven'])
        self.assertFalse(plan['full_admission']);self.assertEqual(plan['execution'],'unavailable_until_source_wiring')
        with self.assertRaises(ValueError):harness.plan([first['bundle'],first['bundle']])

if __name__=='__main__':unittest.main()

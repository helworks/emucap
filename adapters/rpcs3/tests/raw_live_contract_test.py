#!/usr/bin/env python3
"""Concrete Raw-only harness guards, never an emulator or admission proof."""
from pathlib import Path
import importlib.util,json,sys,tempfile,unittest
from unittest.mock import patch
sys.dont_write_bytecode=True
HERE=Path(__file__).resolve().parent;ROOT=HERE.parents[3]
def load(name,path):
    spec=importlib.util.spec_from_file_location(name,path);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m
startup=load('raw_startup',HERE/'raw_live_exec.py')
driver=load('raw_driver',ROOT/'harness/continuation/rpcs3-raw-live.py')
prep=load('raw_base_fixture',HERE/'private_input_exec_test.py')
class RawContracts(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory(prefix='rpcs3-raw-contract-');self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name);self.generation=self.root/'generation';self.generation.mkdir()
        self.cfg=self.generation/'emucap-rpcs3.yml';self.cfg.write_text(prep.BASE)
    def test_identity_only_preserves_original_and_does_not_add_io_or_activate_input(self):
        argv=startup.prepare(['--no-gui','--config',str(self.cfg),'reference.elf'],self.generation)
        selected=Path(argv[argv.index('--config')+1]).read_text()
        self.assertEqual(self.cfg.read_text(),prep.BASE);self.assertTrue(selected.startswith(prep.BASE))
        self.assertNotIn('Input/Output:',selected);self.assertIn('  System Name: RPCS3-EMUCAP\n',selected)
        proof=json.loads((self.generation/'raw-spu-lease-startup.json').read_text())
        self.assertFalse(proof['private_input_enabled']);self.assertFalse(proof['full_admission'])
    def test_divergent_preexisting_system_or_alias_rejects_before_new_artifacts(self):
        self.cfg.write_text(prep.BASE+'System:\n  System Name: other\n')
        with self.assertRaises(ValueError):startup.prepare(['--config',str(self.cfg)],self.generation)
        self.assertEqual([p.name for p in self.generation.iterdir()],['emucap-rpcs3.yml'])
        self.cfg.unlink();self.cfg.symlink_to(self.root/'missing')
        with self.assertRaises(OSError):startup.prepare(['--config',str(self.cfg)],self.generation)
    def fixture_root(self):
        root=self.root/'kernel-words/root';root.mkdir(parents=True)
        values=[{'key':'present','value':1},{'key':'g_raw_spu_ctr','value':0}]
        values += [{'key':'g_raw_spu_id.'+str(i),'value':0} for i in range(5)]
        doc={'generation':7,'capture_serial':11,'tick':2,'actor':3,'sequence':4,'admitted':False,
            'canonical_admission_census':False,'lifecycle_status':[{'family':'raw_spu_cleanup','status':'captured',
            'presence_known':True,'present':True,'generation':7,'capture_serial':11,'values':values,'words':7}]}
        path=root/'generation-7-capture-11.json';path.write_text(json.dumps(doc))
        return path,doc,{'state':{'scheduler.tick':2,'scheduler.actor':3,'scheduler.sequence':4}}
    def test_actual_root_endpoint_requires_all_six_exact_globals_and_provenance(self):
        path,doc,state=self.fixture_root();self.assertEqual(len(driver.validate_root(self.root,state)['values']),7)
        for index in range(1,7):
            bad=json.loads(json.dumps(doc));bad['lifecycle_status'][0]['values'][index]['value']=1;path.write_text(json.dumps(bad))
            with self.assertRaises(RuntimeError):driver.validate_root(self.root,state)
        path.write_text(json.dumps(doc));state['state']['scheduler.sequence']+=1
        with self.assertRaises(RuntimeError):driver.validate_root(self.root,state)
    def test_unsupported_raw_class_never_counts_as_positive_live_receipt(self):
        path,doc,state=self.fixture_root();doc['lifecycle_status'][0].update(status='unsupported',values=[],words=0)
        path.write_text(json.dumps(doc))
        with self.assertRaisesRegex(RuntimeError,'unsupported'):driver.validate_root(self.root,state)
    def test_preserves_only_actual_bounded_guest_verdict(self):
        result=driver.qualify_result({'guest_verdict':True,'passed':True,'rsx_turn_proven':True})
        self.assertIs(result['set_reference_guest_verdict'],True);self.assertIsNone(result['guest_verdict'])
        self.assertTrue(result['raw_only']);self.assertFalse(result['full_input_profile'])
        self.assertFalse(result['full_state_proven']);self.assertFalse(result['full_admission'])
        failed=driver.qualify_result({'guest_verdict':None,'passed':False})
        self.assertIsNone(failed['set_reference_guest_verdict']);self.assertFalse(failed['passed'])
    def test_actual_driver_environment_enrolls_fxo_before_birth_and_preserves_selectors(self):
        # Exercise the production nested environment callback and the unchanged
        # baseline factory. Intercept only its run entry, before any MCP/Native.
        base=load('raw_environment_baseline',ROOT/'harness/continuation/rpcs3-rsx-reference.check.py')
        binary=self.root/'native';binary.write_bytes(b'bound test binary')
        binary_sha=driver.sha(binary);binding=self.root/'binding.json'
        binding.write_text(json.dumps({'binary_sha256':binary_sha}))
        selected={}
        class CapturedEnvironment(Exception):pass
        def capture_environment(*args):
            selected.update(base.make_environment(self.generation,self.root/'wrapper',binary,self.root/'output',12345))
            raise CapturedEnvironment
        tag='rpcs3-raw-environment-'+self.root.name.lower().replace('_','-')
        with patch.object(driver,'load',return_value=base),patch.object(base,'run',side_effect=capture_environment):
            with self.assertRaises(CapturedEnvironment):
                driver.run(tag,self.root/'guest.elf',self.root/'guest.json',binding,driver.sha(binding),binary_sha)
        self.assertEqual(selected.get('EMUCAP_RPCS3_FXO_LIFETIME'),'development-root-v1')
        expected={'EMUCAP_RPCS3_NATIVE_SCHEDULER':'development-static-ppu',
            'EMUCAP_RPCS3_RSX_TURNS':'development-packet-v1',
            'EMUCAP_RPCS3_HLE_VBLANK':'development-static-ppu',
            'EMUCAP_RPCS3_NATIVE_OBSERVE':'1','EMUCAP_RPCS3_RENDERER':'Null',
            'EMUCAP_RPCS3_PPU_DECODER':'Interpreter (static)',
            'EMUCAP_RPCS3_PROFILE_NATIVE_EXE':str(ROOT/'emucap/adapters/rpcs3/experimental/hle-profile-exec.py'),
            'EMUCAP_RPCS3_HLE_NATIVE_EXE':str(HERE/'raw_live_exec.py'),
            'EMUCAP_RAW_NATIVE_EXE':str(binary),'EMUCAP_RAW_NATIVE_SHA256':binary_sha,
            'EMUCAP_RAW_BINDING':str(binding),'EMUCAP_RAW_BINDING_SHA256':driver.sha(binding)}
        for key,value in expected.items():self.assertEqual(selected[key],value,key)
        self.assertNotIn('EMUCAP_RPCS3_PRIVATE_INPUT',selected)
if __name__=='__main__':unittest.main()

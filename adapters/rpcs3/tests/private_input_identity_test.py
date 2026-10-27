#!/usr/bin/env python3
"""Explicit virtual machine identity is configuration, never witness cleanup."""
from pathlib import Path
import importlib.util,sys,unittest
sys.dont_write_bytecode=True
spec=importlib.util.spec_from_file_location('preparation',Path(__file__).with_name('private_input_exec_test.py'))
base=importlib.util.module_from_spec(spec);spec.loader.exec_module(base)
class IdentityTests(base.PreparationTests):
    # Run only these new cases when selected explicitly, not inherited tests.
    def test_identity_explicit_nonzero_and_repeatable_before_exec(self):
        result=self.prepare();selected=(Path(result['bundle'])/'emucap-rpcs3.yml').read_text()
        self.assertIn('System:\n  System Name: RPCS3-EMUCAP\n  Console PSID: 0x454D554341502D494E5055542D303031\n',selected)
        self.assertEqual(base.wrapper._select_main(selected.encode()),selected.encode())
        self.assertEqual(len(bytes.fromhex('454D554341502D494E5055542D303031')),16)
        self.assertNotEqual(int('454D554341502D494E5055542D303031',16),0)
    def test_divergent_identity_rejects_before_bundle_write(self):
        for field,value in [('System Name','RPCS3-OTHER'),('Console PSID','0x0'),('Console PSID','bad')]:
            self.config.write_text(base.BASE+'System:\n  '+field+': '+value+'\n');before=self.snapshot()
            with self.assertRaises(ValueError):self.prepare()
            self.assertEqual(before,self.snapshot())
    def test_existing_explicit_identity_preserves_other_system_fields(self):
        raw=(base.BASE+'System:\n  Language: English (US)\n  System Name: RPCS3-EMUCAP\n'
             '  Console PSID: 0x454D554341502D494E5055542D303031\n  Console time offset (s): 0\n')
        self.config.write_text(raw);result=self.prepare()
        selected=(Path(result['bundle'])/'emucap-rpcs3.yml').read_text();self.assertTrue(selected.startswith(raw))
if __name__=='__main__':
    suite=unittest.TestSuite(IdentityTests(name) for name in (
        'test_identity_explicit_nonzero_and_repeatable_before_exec','test_divergent_identity_rejects_before_bundle_write',
        'test_existing_explicit_identity_preserves_other_system_fields'))
    raise SystemExit(not unittest.TextTestRunner().run(suite).wasSuccessful())

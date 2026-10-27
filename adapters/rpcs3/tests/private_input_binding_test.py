#!/usr/bin/env python3
"""Portable exec-boundary regression; no Native process is launched."""
from pathlib import Path
import importlib.util,json,os,sys,tempfile,unittest
from unittest.mock import patch
sys.dont_write_bytecode=True
HERE=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('prep_fixture',HERE/'private_input_exec_test.py')
fixture=importlib.util.module_from_spec(spec);spec.loader.exec_module(fixture)
wrapper=fixture.wrapper

class BindingTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory(prefix='rpcs3-input-binding-');self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name);self.generation=self.root/'generation';self.generation.mkdir()
        config=self.generation/'emucap-rpcs3.yml';config.write_text(fixture.BASE)
        self.staged=wrapper.prepare(['--no-gui','--config',str(config),'guest.self'],self.generation)
        self.binary=self.root/'native';self.binary.write_bytes(b'fixture executable bytes');self.binary.chmod(0o700)
        self.sha=wrapper.digest(self.binary.read_bytes());self.binding=self.root/'binding.json'
        self.proof={'schema':1,'private_input':True,'sdk_only':False,'admission_supported':False,
            'runtime_abi':'emucap-private-input-before-backup-v1','binary_sha256':self.sha}
        self.write_proof()
    def write_proof(self):
        self.binding.write_text(json.dumps(self.proof));self.proof_sha=wrapper.digest(self.binding.read_bytes())
    def execute(self):
        return wrapper.execute(self.staged['bundle'],self.binary,self.sha,self.binding,self.proof_sha)
    def test_exact_binding_executes_verified_fd_and_frozen_argv(self):
        class ExecBoundary(Exception):pass
        def capture(fd,argv,env):
            self.assertIsInstance(fd,int);self.assertEqual(os.pread(fd,100,0),self.binary.read_bytes())
            self.assertEqual(argv,[str(self.binary),*self.staged['argv']])
            self.assertEqual(env['EMUCAP_RPCS3_PRIVATE_INPUT'],'digital-v1')
            self.assertEqual(env['EMUCAP_RPCS3_PRIVATE_INPUT_MANIFEST'],self.staged['bundle']+'/manifest.json')
            raise ExecBoundary
        with patch.object(wrapper.os,'execve',capture),patch.object(wrapper.os,'supports_fd',{capture}):
            with self.assertRaises(ExecBoundary):self.execute()
    def test_invalid_compiler_receipts_reject_before_exec(self):
        for field,value in [('sdk_only',True),('admission_supported',True),('private_input',False),
                            ('runtime_abi','old'),('binary_sha256','0'*64)]:
            with self.subTest(field=field):
                old=self.proof[field];self.proof[field]=value;self.write_proof()
                with self.assertRaises(ValueError):self.execute()
                self.proof[field]=old
        self.write_proof();self.binding.write_bytes(self.binding.read_bytes()+b' ')
        with self.assertRaises(ValueError):self.execute()
    def test_changed_binary_and_symlink_reject_before_exec(self):
        self.binary.write_bytes(b'changed')
        with self.assertRaises(ValueError):self.execute()
        self.binary.unlink();self.binary.symlink_to(self.binding)
        with self.assertRaises(OSError):self.execute()

if __name__=='__main__':unittest.main()

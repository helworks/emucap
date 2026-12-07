#!/usr/bin/env python3
"""Exercise the actual compiler dependency-metadata body, without building RPCS3."""
from pathlib import Path
import ast, hashlib, json, shlex, tempfile, types, unittest

BUILDER=Path(__file__).resolve().parents[1]/'experimental/check-native.py'
TREE=ast.parse(BUILDER.read_text())
DUT_FUNCTIONS=[n for n in TREE.body if isinstance(n,ast.FunctionDef) and n.name in ('digest','private_nousb_alias')]
DEPENDENCIES=next(n for n in ast.walk(TREE) if isinstance(n,ast.For) and isinstance(n.target,ast.Name)
    and n.target.id=='name' and 'dependencies.read_text()' in ast.unparse(n.iter))
INVALID=next(n for n in ast.walk(TREE) if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='invalid_headers' for t in n.targets))
VALIDATE=next(n for n in ast.walk(TREE) if isinstance(n,ast.Assert) and 'invalid_headers' in ast.unparse(n.test))
WRITE=next(n for n in ast.walk(TREE) if isinstance(n,ast.Expr) and isinstance(n.value,ast.Call)
    and isinstance(n.value.func,ast.Attribute) and isinstance(n.value.func.value,ast.Name)
    and n.value.func.value.id=='metadata' and n.value.func.attr=='write_text')
# Preserve the actual metadata construction and conditional opt-in branch,
# rather than extracting its final write without the values it depends on.
METADATA_CONTAINER=next(value for node in ast.walk(TREE) for _,value in ast.iter_fields(node)
    if isinstance(value,list) and WRITE in value)
METADATA_START=next(i for i,n in enumerate(METADATA_CONTAINER) if isinstance(n,ast.Assign)
    and any(isinstance(t,ast.Name) and t.id=='metadata_value' for t in n.targets))
METADATA_WRITE=METADATA_CONTAINER[METADATA_START:METADATA_CONTAINER.index(WRITE)+1]
REUSE=next(n.body for n in ast.walk(TREE) if isinstance(n,ast.If)
    and 'output.exists()' in ast.unparse(n.test) and 'metadata.exists()' in ast.unparse(n.test))

def code(nodes):
    return compile(ast.fix_missing_locations(ast.Module(body=nodes,type_ignores=[])),str(BUILDER),'exec')

class HeaderProvenance(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(prefix='rpcs3-header-origin-')
        self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        self.adapter=self.root/'build/native-mcp-sources/selected/adapters/rpcs3'
        self.headers=self.root/'overlay/rpcs3/Emu/emucap'
        self.headers.mkdir(parents=True)
        for area in ('experimental','host'):(self.adapter/area).mkdir(parents=True)
        self.common=self.root/'emucap/adapters/_common';self.common.mkdir(parents=True)
        self.generated={}
        self.deps=self.root/'object.d'
        self.metadata=self.root/'object.json'
    def staged(self,name,source,raw=b'actual source header',effective=None):
        source.parent.mkdir(parents=True,exist_ok=True);source.write_bytes(raw)
        physical=self.headers/name;physical.write_bytes(raw if effective is None else effective)
        self.generated[str(physical.relative_to(self.root/'overlay'))]=hashlib.sha256(physical.read_bytes()).hexdigest()
        return physical
    def capture(self,*physical):
        self.deps.write_text('object.o: '+' '.join(shlex.quote(str(p)) for p in physical)+'\n')
        namespace=dict(Path=Path,hashlib=hashlib,json=json,shlex=shlex,root=self.root,adapter=self.adapter,
            overlay=self.root/'overlay',headers=self.headers,entry={'directory':str(self.root)},generated=self.generated,
            native_spu_vertical=False,private_watchdog=False,watchdog=types.SimpleNamespace(header_origin=lambda name:None),
            nousb_plan={'enabled':False,'files':{}},dependencies=self.deps,headers_used={},overlays_used={},
            header_hashes={},metadata=self.metadata,signature='unchanged-source-and-flags')
        exec(code(DUT_FUNCTIONS),namespace)
        exec(code([DEPENDENCIES,INVALID,VALIDATE,*METADATA_WRITE]),namespace)
        return json.loads(self.metadata.read_text()),namespace
    def capture_supported(self,*physical):
        try:return self.capture(*physical)
        except FileNotFoundError as error:self.fail("supported compiled header has no real provenance origin: "+str(error))
    def test_front_auth_records_real_common_origin_and_effective_bytes(self):
        source=self.common/'emucap_front_auth.h'
        physical=self.staged(source.name,source)
        saved,_=self.capture_supported(physical)
        self.assertEqual(saved['headers'],{str(source):hashlib.sha256(source.read_bytes()).hexdigest()})
        self.assertEqual(saved['overlay_headers'],self.generated)
        self.assertFalse((self.adapter/'host'/source.name).exists())
    def test_existing_common_producer_route_stays_bound(self):
        source=self.common/'emucap_producer.h';physical=self.staged(source.name,source)
        saved,_=self.capture_supported(physical)
        self.assertEqual(saved['headers'],{str(source):hashlib.sha256(source.read_bytes()).hexdigest()})
    def test_changed_common_source_invalidates_actual_reuse_predicate(self):
        source=self.common/'emucap_front_auth.h';physical=self.staged(source.name,source)
        saved,namespace=self.capture_supported(physical)
        namespace.update(old=saved,reuse=False,header_hashes={})
        exec(code(REUSE),namespace);self.assertTrue(namespace['reuse'])
        source.write_bytes(b'changed common header')
        namespace['header_hashes']={}
        exec(code(REUSE),namespace);self.assertFalse(namespace['reuse'])
    def test_unknown_alias_is_rejected_before_metadata_publication(self):
        physical=self.headers/'unknown_unowned.h';physical.write_bytes(b'compiled but no source alias')
        self.generated[str(physical.relative_to(self.root/'overlay'))]=hashlib.sha256(physical.read_bytes()).hexdigest()
        with self.assertRaises(FileNotFoundError):self.capture(physical)
        self.assertFalse(self.metadata.exists())
    def test_missing_common_source_does_not_fall_back_to_host_copy(self):
        source=self.common/'emucap_producer.h';physical=self.staged(source.name,source);source.unlink()
        (self.adapter/'host'/source.name).write_bytes(physical.read_bytes())
        with self.assertRaises(FileNotFoundError):self.capture(physical)
        self.assertFalse(self.metadata.exists())
    def test_generated_build_id_requires_effective_header_binding(self):
        physical=self.headers/'emucap_build_id.h';physical.write_bytes(b'generated only')
        with self.assertRaisesRegex(AssertionError,'generated build ID'):self.capture(physical)
        self.assertFalse(self.metadata.exists())
    def test_flattened_overlay_and_original_source_keep_distinct_hashes(self):
        source=self.adapter/'experimental/native_example.h'
        physical=self.staged(source.name,source,b'#include "../host/source.h"\n',b'#include "source.h"\n')
        saved,_=self.capture_supported(physical)
        self.assertEqual(saved['headers'][str(source)],hashlib.sha256(source.read_bytes()).hexdigest())
        self.assertEqual(saved['overlay_headers'],self.generated)
        self.assertNotEqual(saved['headers'][str(source)],next(iter(saved['overlay_headers'].values())))
if __name__=='__main__':unittest.main()

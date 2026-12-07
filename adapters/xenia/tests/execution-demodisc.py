"""Xenia current DemoDisc menu/cube, strict restart/cross and optional public probe.

Derived from replay_check.py; retains full server digest validation and the same
register/output/held-input/physical+VM mutation checks, with less guest advance.
"""
import argparse
import importlib.util
import threading
import hashlib
import json
import os
from pathlib import Path
import socket
import sys

ROOT = Path('/home/helena/dev/helworks-emu')
sys.path.insert(0, str(ROOT / 'harness/det-a/h'))
sys.path.insert(0, str(ROOT / 'harness/continuation'))
from mcpclient import Mcp
from runtime_evidence import private_runtime, archive_runtime


class BlockingMcp(Mcp):
    def _rpc(self, method, params, timeout=None):
        rid = self.next_id
        self.next_id += 1
        self._send({'jsonrpc': '2.0', 'id': rid, 'method': method, 'params': params})
        while True:
            msg = self.q.get()
            if msg is None:
                raise RuntimeError('emucap-mcp exited before its terminal reply')
            if msg.get('id') == rid:
                return msg


ap = argparse.ArgumentParser()
ap.add_argument('console', choices=['xenia'])
ap.add_argument('tag')
ap.add_argument('--boot', type=int, default=2)
ap.add_argument('--load-origin', type=Path)
ap.add_argument('--held', action='store_true')
ap.add_argument('--vm-write', action='store_true')
ap.add_argument('--control-core', type=Path, required=True)
ap.add_argument('--artifact', type=Path, required=True)
ap.add_argument('--native-exe', type=Path, required=True)
ap.add_argument('--host-wrapper', type=Path, required=True)
ap.add_argument('--deadline-seconds', type=float, default=600)
ap.add_argument('--public-probe-check', action='store_true')
ap.add_argument('--negative-checks', action='store_true')
ap.add_argument('--entry-snapshot', action='store_true',
                help='save at the controlled entry before executing guest callbacks or frames')
a = ap.parse_args()
if a.entry_snapshot:
    raise SystemExit('nonzero proof cannot use an entry snapshot')
assert a.boot>0,'nonzero proof requires executed guest frames'
settings = {
    'cemu': ('wiiu', 'wiiu/helengine_wiiu.wuhb', 'vm', 0x10000000),
    'xenia': ('x360', 'x360/helengine.xex', 'main', 0x00100000),
    'rpcs3': ('ps3', 'ps3/menu/helengine_ps3.self', 'vm', 0x10000),
}
system, game, memory_type, address = settings[a.console]
assert all(c in 'abcdefghijklmnopqrstuvwxyz0123456789-' for c in a.tag), 'safe fresh tag required'
OWN = Path(__file__).resolve().parent
out = OWN / 'evidence' / f'demodisc-{a.tag}'
out.mkdir(parents=True, exist_ok=False)
env = dict(os.environ)
assert a.deadline_seconds > 0
assert a.control_core.is_file() and a.native_exe.is_file() and a.host_wrapper.is_file() and a.artifact.is_file()
assert hashlib.sha256(a.native_exe.read_bytes()).hexdigest() == a.native_exe.parent.name, 'immutable native bundle required'
assert hashlib.sha256(a.artifact.read_bytes()).hexdigest() == 'e63b390111bd44cbecf702938ffb3cedcfd9611fdb0fc5b824114d7695e302a4', 'current DemoDisc artifact changed'
env.update(EMUCAP_XENIA_EXE=str(a.native_exe), EMUCAP_XENIA_BIN=str(a.host_wrapper), EMUCAP_XENIA_DETERMINISTIC='1')
with socket.socket() as sock:
    sock.bind(('127.0.0.1', 0))
    port = sock.getsockname()[1]
profile = private_runtime(f'{a.console}-{a.tag}')
env.update(EMUCAP_REPO_ROOT=str(ROOT / 'emucap'), EMUCAP_PORT=str(port),
           EMUCAP_EMU_HOME=str(profile))
if a.console == 'rpcs3':
    env.update(EMUCAP_RPCS3_FIRMWARE=str(ROOT / 'firmware/ps3/installed'),
               EMUCAP_RPCS3_CACHE=str(ROOT / 'build/rpcs3-cache'))
binary = a.control_core
m = BlockingMcp(str(binary), env, str(out))
launch_id = None
result = {'console': a.console, 'boot': a.boot, 'passed':False, 'guest_verdict':None,
          'scope':'current DemoDisc menu/cube; exact control and strict replay; no general-console/new-code claim',
          'driver_sha256':hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
          'watchdog_sha256':hashlib.sha256((OWN/'execution_watchdog.py').read_bytes()).hexdigest(),
          'control_core_sha256':hashlib.sha256(a.control_core.read_bytes()).hexdigest(),
          'binary_sha256':hashlib.sha256(a.native_exe.read_bytes()).hexdigest(),
          'title_sha256':hashlib.sha256(a.artifact.read_bytes()).hexdigest(),
          'general_console_determinism':False, 'code_rerun':False}
lock=threading.RLock()
def save():
    with lock:
        temporary=out/'result.partial'
        temporary.write_text(json.dumps(result,indent=2)+'\n')
        temporary.replace(out/'result.json')
spec=importlib.util.spec_from_file_location('execution_watchdog',OWN/'execution_watchdog.py')
operations=importlib.util.module_from_spec(spec);spec.loader.exec_module(operations)
outcome=operations.Outcome(result,save,lock)
watchdog=operations.Watchdog(m,profile,a.native_exe,out,result,save,a.deadline_seconds,outcome)


def call(name, args=None):
    result['pending_call']={'tool':name,'args':args};save()
    value=m.call(name,args)[0]
    result.pop('pending_call',None);save()
    return value


def observe(name):
    state = call('get_state')
    frame = state['frame']
    path = out / f'{name}.png'
    has_frame = frame > 0
    if has_frame:
        call('screenshot', {'save_path': str(path)})
    data = call('read_memory', {'memory_type': memory_type, 'address': address, 'length': 65536})
    # EXRPLY2 is the real replay codec: magic[8], frame u64 LE, guest_digest u64 LE.
    # guest_digest covers physical RAM, committed VM/metadata, PPC banks and
    # logical clock/input/scheduler/GPU/RNG state, as bound to the frozen sources.
    witness = None
    for suffix in ('full-check', 'full-check-repeat'):
        check = out / f'{name}-{suffix}.mss'
        call('save_state', {'path': str(check)})
        saved = check.read_bytes()
        assert saved[:8] == b'EMUCAPP1' and len(saved) >= 9
        frame_at = 9 + saved[8]
        payload_at = frame_at + 8
        assert int.from_bytes(saved[frame_at:payload_at], 'little') == frame
        payload = saved[payload_at:]
        assert len(payload) >= 32 and payload[:8] == b'EXRPLY2\0'
        assert int.from_bytes(payload[8:16], 'little') == frame
        value = payload[16:24].hex()
        assert int.from_bytes(payload[16:24], 'little') != 0
        if witness is not None:
            assert value == witness, 'full guest witness changes while frozen'
        witness = value
    assert call('get_state') == state, 'save_state changes frozen CPU/frame'
    if has_frame:
        after = out / f'{name}-after-save.png'
        call('screenshot', {'save_path': str(after)})
        assert after.read_bytes() == path.read_bytes(), 'save_state changes frozen image'
    for key in ('frame', 'frame_count', 'stop_epoch', 'generation'):
        state.pop(key, None)
    return {'full_guest_witness': witness,
            'screenshot': hashlib.sha256(path.read_bytes()).hexdigest() if has_frame else None,
            'ram': hashlib.sha256(bytes.fromhex(data['hex'])).hexdigest(),
            'state': state}


def virtual_byte(write):
    return call('read_memory', {'memory_type': 'vm', 'address': write['address'], 'length': 1})['hex']


def set_virtual_byte(write, value):
    call('write_memory', {'memory_type': 'vm', 'address': write['address'], 'hex': value})



def negative_checks():
    description = call('debug', {'operation': 'describe'})
    revision = description['capability_revision']
    cases = [
        ('step-zero', 'step', {'count': 0}),
        ('instruction-step-unsupported', 'step', {'unit': 'instructions', 'count': 1}),
        ('physical-limit', 'write_memory', {'memory_type': 'main', 'address': 512 << 20, 'hex': 'aa'}),
        ('virtual-overflow', 'write_memory', {'memory_type': 'vm', 'address': (1 << 64)-1, 'hex': 'aabb'}),
        ('input-name', 'debug', {'operation': 'set_input', 'arguments': {'buttons': ['not-a-button']}, 'known_capability_revision': revision}),
        ('input-port', 'debug', {'operation': 'set_input', 'arguments': {'buttons': ['a'], 'port': 1}, 'known_capability_revision': revision}),
        ('missing-state', 'load_state', {'path': str(out/'nonexistent-state.mss')}),
    ]
    original = (out/'origin-full-check.mss').read_bytes()
    trailing = out/'invalid-trailing.mss'
    trailing.write_bytes(original+b'\0')
    bad_frame = bytearray(original)
    at = 9+bad_frame[8]
    bad_frame[at:at+8] = (result['checkpoint_frame']+1).to_bytes(8,'little')
    mismatch = out/'invalid-frame.mss'
    mismatch.write_bytes(bad_frame)
    cases.extend([('replay-trailing', 'load_state', {'path': str(trailing)}),
                  ('replay-frame-mismatch', 'load_state', {'path': str(mismatch)})])
    result['negative_checks'] = []
    before_input = call('status')['input_override']
    for name, tool, args in cases:
        result['pending_call'] = {'tool': tool, 'args': args}
        save()
        response, failed, _ = m.call(tool, args, ok=False)
        result.pop('pending_call',None)
        result['negative_checks'].append({'name': name, 'rejected': failed, 'response': response})
        save()
        assert failed, 'invalid request unexpectedly succeeded: '+name
    assert call('status')['input_override'] == before_input, 'negative requests changed input'
    assert observe('after-negatives') == result['origin'], 'negative requests changed CPU/RAM/image/full witness'
    handles = watchdog.native()
    try:
        assert len(handles) == 1 and handles[0].pid == result['native_pid_binding']['pid'] and handles[0].command == result['native_pid_binding']['command'], 'negative restore replaced the Native generation'
    finally:
        for handle in handles:
            handle.close()
    result['negative_checks_passed'] = True
    save()


def prepare_public_probe():
    description = call('debug', {'operation': 'describe'})
    (out/'public-probe-description.json').write_text(json.dumps(description,indent=2)+'\n')
    operation = description.get('operations', {}).get('probe')
    if operation is None:
        result['public_probe'] = {'available': False, 'gap': 'fixed Control Core does not advertise debug/probe'}
        save()
        return
    schema = operation.get('arguments_schema')
    assert isinstance(schema,dict), 'probe advertisement has no argument schema'
    properties = schema.get('properties', {})
    assert all(k in properties for k in ('state','frame','memory_type','address','length')), 'probe schema cannot express the planned frame navigation'
    revision = description.get('capability_revision')
    assert revision, 'probe advertisement has no capability revision'
    result['public_probe_revision'] = revision
    result['public_probe_schema_sha256'] = hashlib.sha256(json.dumps(schema,sort_keys=True).encode()).hexdigest()
    before = call('status')['frame']
    call('step', {'count': 1})
    assert call('status')['frame'] == before+1, 'probe expected endpoint did not advance exactly one frame'
    result['probe_expected_frame'] = before+1
    result['probe_expected'] = observe('probe-expected')
    save()


def complete_public_probe():
    if 'probe_expected' not in result:
        return
    response = call('debug', {
        'operation': 'probe',
        'arguments': {'state': str(out/'live-end-full-check.mss'), 'frame': 1,
                      'memory_type': memory_type, 'address': address, 'length': 65536},
        'known_capability_revision': result['public_probe_revision']})
    assert response['status'] == 'completed' and response['state'] == 'frozen', 'public probe did not complete frozen'
    assert response['requested_frames'] == 1 and response['completed_frames'] == 1, 'public probe frame advance differs'
    raw = bytes.fromhex(response['hex'])
    assert len(raw) == 65536 and hashlib.sha256(raw).hexdigest() == result['probe_expected']['ram'], 'public probe read differs from executed original endpoint'
    assert call('status')['frame'] == result['probe_expected_frame'], 'public probe reached a different absolute frame'
    result['probe_end'] = observe('public-probe-end')
    assert result['probe_end'] == result['probe_expected'], 'public probe CPU/RAM/image/full witness endpoint differs'
    result['public_probe'] = {'available': True, 'passed': True, 'operation': 'debug/probe',
                              'frame_offset': 1, 'endpoint_frame': result['probe_expected_frame'],
                              'composition': response.get('composition'),
                              'schema_sha256': result['public_probe_schema_sha256']}
    save()


try:
    call('bootstrap')
    plan = call('launch_plan', {'system': system, 'content_path': str(a.artifact)})
    args = dict(plan['preferred_launcher']['args'], start_frozen=True)
    call('launch', args)
    status = call('status')
    launch_id = status['runtime_instance']['launch_id']
    (out / 'status.json').write_text(json.dumps(status, indent=2))
    call('pause')
    handles=watchdog.native()
    try:
        assert len(handles)==1,'exact native PID/profile binding unavailable'
        result['native_pid_binding']={'pid':handles[0].pid,'command':handles[0].command}
    finally:
        for handle in handles:handle.close()
    if a.load_origin:
        previous = json.loads((a.load_origin.parent / 'result.json').read_text())
        call('load_state', {'path': str(a.load_origin)})
        if 'held_input' in previous:
            assert call('status')['input_override'] == previous['held_input'], 'cross-process held input differs'
        params = {'memory_type': memory_type, 'address': address, 'length': 1}
        actual = call('read_memory', params)['hex']
        assert actual == previous['changed_byte'], 'cross-process load lost write_memory'
        if 'virtual_write' in previous:
            write = previous['virtual_write']
            assert virtual_byte(write) == write['changed'], 'cross-process load lost virtual write'
            set_virtual_byte(write, write['original'])
        call('write_memory', {'memory_type': memory_type, 'address': address,
                              'hex': previous['original_byte']})
        result['origin'] = observe('cross-origin')
        assert result['origin'] == previous['origin'], 'cross-process origin differs'
        result['checkpoint_frame']=call('status')['frame']
        assert result['checkpoint_frame']>0
        call('tap', {'buttons': ['up'], 'press_frames': 1, 'after_frames': 1})
        result['end'] = observe('cross-end')
        assert result['end'] == previous['live_end'], 'cross-process continuation differs'
        outcome.success(passed=True,control_scope_passed=True)
        assert not result.get('operational_inconclusive'), 'operational cancellation precludes PASS'
        sys.exit(0)
    if not a.entry_snapshot:
        before=call('status')['frame']
        call('step', {'count': a.boot})
        assert call('status')['frame']==before+a.boot,'step did not advance exact guest swaps'
        assert call('get_state')['execution_state']=='frozen'
        call('screenshot',{'save_path':str(out/'main-menu.png')})
        for label,after in [('rendering-menu',120),('cube-scene',300)]:
            before=call('status')['frame']
            call('tap',{'buttons':['a'],'press_frames':12,'after_frames':after})
            assert call('status')['frame']==before+12+after,'tap guest frame interval differs'
            assert call('get_state')['execution_state']=='frozen'
            call('screenshot',{'save_path':str(out/(label+'.png'))})
        description=call('debug',{'operation':'describe'})
        revision=description['capability_revision']
        call('debug',{'operation':'set_input','arguments':{'buttons':['up']},'known_capability_revision':revision})
        result['live_input']=call('status')['input_override']
        assert result['live_input']['engaged'] and result['live_input']['pressed_mask']!=0
        call('debug',{'operation':'set_input','arguments':{'buttons':[]},'known_capability_revision':revision})
        result['cleared_input']=call('status')['input_override']
        assert not result['cleared_input']['engaged'] and result['cleared_input']['pressed_mask']==0
    if a.held:
        description = call('debug', {'operation': 'describe'})
        call('debug', {'operation': 'set_input', 'arguments': {'buttons': ['a', 'b']},
                       'known_capability_revision': description['capability_revision']})
        result['held_input'] = call('status')['input_override']
    result['origin'] = observe('origin')
    result['checkpoint_frame']=call('status')['frame']
    assert result['checkpoint_frame']>0
    if a.negative_checks:
        negative_checks()
    # Save while a public memory mutation is present; don't execute the modified code byte.
    params = {'memory_type': memory_type, 'address': address, 'length': 1}
    original = call('read_memory', params)['hex']
    changed = f'{int(original, 16) ^ 0xff:02x}'
    result.update(original_byte=original, changed_byte=changed)
    write = {'memory_type': memory_type, 'address': address, 'hex': changed}
    call('write_memory', write)
    if a.vm_write:
        assert a.console == 'xenia', 'virtual mutation test needs the Xbox 360 stack register'
        # At entry r1 is the stack's upper boundary, immediately followed by a guard page.
        # After the prologue, a positive offset is inside the current frame.
        address_vm = result['origin']['state']['state']['cpu.r1'] + (-64 if a.entry_snapshot else 64)
        mutation = {'address': address_vm}
        mutation['original'] = virtual_byte(mutation)
        mutation['changed'] = f'{int(mutation["original"], 16) ^ 0xff:02x}'
        result['virtual_write'] = mutation
        set_virtual_byte(mutation, mutation['changed'])
    state_path = out / 'mutated.mss'
    call('save_state', {'path': str(state_path)})
    if a.vm_write:
        set_virtual_byte(result['virtual_write'], result['virtual_write']['original'])
    call('write_memory', dict(write, hex=original))
    call('tap', {'buttons': ['up'], 'press_frames': 1, 'after_frames': 1})
    result['live_end'] = observe('live-end')
    if a.public_probe_check:
        prepare_public_probe()
    for n in (1, 2):
        call('load_state', {'path': str(state_path)})
        if a.held:
            restored_input = call('status')['input_override']
            result[f'load{n}_input'] = restored_input
            assert restored_input == result['held_input'], 'load did not restore observable held buttons'
        actual = call('read_memory', params)['hex']
        result[f'load{n}_memory'] = actual
        assert actual == changed, f'load{n} lost write_memory: {actual} != {changed}'
        if a.vm_write:
            mutation = result['virtual_write']
            assert virtual_byte(mutation) == mutation['changed'], f'load{n} lost virtual write'
            set_virtual_byte(mutation, mutation['original'])
        call('write_memory', dict(write, hex=original))
        point = observe(f'load{n}')
        result[f'load{n}'] = point
        assert point == result['origin'], f'load{n} differs after restoring the mutated byte'
        call('tap', {'buttons': ['up'], 'press_frames': 1, 'after_frames': 1})
        result[f'load{n}_end'] = observe(f'load{n}-end')
        assert result[f'load{n}_end'] == result['live_end'], f'load{n} continuation differs'
    if a.public_probe_check:
        complete_public_probe()
    outcome.success(passed=True,control_scope_passed=True)
    assert not result.get('operational_inconclusive'), 'operational cancellation precludes PASS'
except Exception as exc:
    result['error'] = repr(exc)
    raise
finally:
    save()
    try:
        if launch_id:
            call('stop', {'launch_id': launch_id})
            result['stop_completed']=True
            save()
    finally:
        try:
            m.proc.stdin.close()
            m.proc.wait(timeout=10)
        finally:
            watchdog.finish()
            archive_runtime(profile, out)

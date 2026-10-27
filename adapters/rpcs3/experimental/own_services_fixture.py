"""Real PPU create/start/atomic/time/sleep/join controlled-start and pause regression."""
import json
import hashlib
import os
from pathlib import Path
import shutil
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
                raise RuntimeError('MCP exited before terminal response')
            if msg.get('id') == rid:
                return msg


tag = sys.argv[1]
live_write = os.environ.get('EMUCAP_RPCS3_NATIVE_LIVE_WRITE') == '1'
boundary_pause = os.environ.get('EMUCAP_RPCS3_NATIVE_BOUNDARY_PAUSE') == '1'
assert tag.startswith('rpcs3-')
out = ROOT / 'evidence/continuation-linux' / tag
out.mkdir(parents=True, exist_ok=False)
profile = private_runtime(tag)
(out / 'kernel-words').mkdir()
wrapper = out / 'emucap-rpcs3-host'
shutil.copy2(ROOT / 'emucap/adapters/rpcs3/experimental/emucap-rpcs3-static-host', wrapper)
wrapper.chmod(0o755)
with socket.socket() as sock:
    sock.bind(('127.0.0.1', 0))
    port = sock.getsockname()[1]
env = dict(os.environ, EMUCAP_REPO_ROOT=str(ROOT / 'emucap'), EMUCAP_PORT=str(port),
           EMUCAP_EMU_HOME=str(profile), EMUCAP_RPCS3_BIN=str(wrapper),
           EMUCAP_RPCS3_EXE=str(ROOT / 'emucap/adapters/rpcs3/work/scheduler/rpcs3'),
           EMUCAP_RPCS3_NATIVE_SCHEDULER='development-static-ppu',
           EMUCAP_RPCS3_NATIVE_PHASE_ADDRESS='0x30004',
           EMUCAP_RPCS3_NATIVE_PHASE_STOPS='4' if live_write or boundary_pause else '2,4',
           EMUCAP_RPCS3_NATIVE_OBSERVE=os.environ.get('EMUCAP_RPCS3_NATIVE_OBSERVE', '0'),
           EMUCAP_RPCS3_NATIVE_WORDS_DIR=str(out / 'kernel-words'),
           EMUCAP_RPCS3_PPU_DECODER='Interpreter (static)', EMUCAP_RPCS3_RENDERER='Null',
           EMUCAP_RPCS3_SHADER_MODE='Legacy Recompiler (single-threaded)',
           EMUCAP_RPCS3_FIRMWARE=str(ROOT / 'firmware/ps3/installed'))
m = BlockingMcp(str(ROOT / 'build/target-det-a/release/emucap-mcp'), env, str(out))
result = {'content': os.environ.get('EMUCAP_RPCS3_FIXTURE', str(ROOT / 'harness/continuation/ps3-threaded/threaded.elf')),
          'source_pin': '2d103407f8715a4feff64012bd2d195878965822',
          'executable_sha256': hashlib.file_digest(open(env['EMUCAP_RPCS3_EXE'], 'rb'), 'sha256').hexdigest()}
launch_id = None


def call(name, args=None):
    (out / 'pending.json').write_text(json.dumps({'tool': name, 'args': args}))
    reply = m.call(name, args)[0]
    (out / 'pending.json').unlink()
    return reply


def block():
    data = bytes.fromhex(call('read_memory', {'memory_type': 'vm', 'address': 0x30000,
                                             'length': 80})['hex'])
    phase = int.from_bytes(data[4:8], 'big')
    assert phase != 0xffffffff, f'fixture syscall error {data[76:80].hex()}'
    return data, phase


def checkpoint():
    (out / 'checkpoint.json').write_text(json.dumps(result, indent=2))


def stable(label):
    before, _ = block()
    state = call('get_state')
    if env['EMUCAP_RPCS3_NATIVE_OBSERVE'] == '1':
        assert 'observation.audio_subset' in state['state'], (label, 'native NoAudio projection missing', state)
        for domain in ('main_module', 'npdrm', 'pagefault', 'bgm', 'spu_group',
                       'own_fields', 'service', 'runtime', 'dispatch', 'prx_names', 'vm_globals', 'sysutil'):
            field = 'observation.' + domain + '_words_count'
            assert state['state'].get(field, 0) > 0, (label, 'native projection missing', field, state)
    for _ in range(10):
        assert block()[0] == before, f'{label}: RAM changed while frozen'
        assert call('get_state') == state, f'{label}: PPU registers changed while frozen'
    assert state['state']['observation.own_fields_complete'] == 0, 'USIO must remain unsupported'
    result[label] = {'memory': before.hex(), 'state': state, 'samples': 10}
    checkpoint()
    return before


try:
    call('bootstrap')
    plan = call('launch_plan', {'system': 'ps3', 'content_path': result['content']})
    call('launch', dict(plan['preferred_launcher']['args'], start_frozen=True))
    status = call('status')
    launch_id = status['runtime_instance']['launch_id']
    assert status['state'] == 'frozen', status
    assert stable('initial') == bytes(80), 'first guest instruction ran before resume'
    call('resume')
    while True:
        data, phase = block()
        if phase == 2:
            break
    if not live_write:
        call('pause')
        stable('workers_started')
        if boundary_pause:
            result['pause_acknowledged_at_native_boundary'] = True
    # Signal release while the real CPU actors are parked. It must remain frozen.
    call('write_memory', {'memory_type': 'vm', 'address': 0x30008, 'hex': '00000001'})
    if not live_write:
        stable('control_written_frozen')
        call('resume')
    while True:
        data, phase = block()
        if phase == 4:
            break
    call('pause')
    data = stable('joined')
    if live_write:
        state = result['joined']['state']['state']
        assert state['journal.events'] == 1, state
        assert state['journal.last.actor'] != 0 and state['journal.last.tick'] > 0, state
        assert state['journal.last.tick'] < state['scheduler.tick'], state
        result['live_write_acknowledged_at_native_boundary'] = True
    assert int.from_bytes(data[48:52], 'big') == 16
    assert int.from_bytes(data[52:56], 'big') == 16
    assert int.from_bytes(data[32:40], 'big') == 1
    assert int.from_bytes(data[40:48], 'big') == 2
    result['own_fields_complete'] = False
    result['expected_unsupported'] = ['usio_memory']
    result['family_captures'] = []
    for number in range(1,5):
        trace=json.loads((out / 'kernel-words' / f'{number}.json').read_text())
        assert trace['error'] == '', trace['error']
        assert trace['own_fields_attempted'] and not trace['own_fields_complete']
        families=trace['own_fields_status']
        unsupported=[x for x in families if x['status'] != 'captured']
        assert len(families) == 5 and len(unsupported) == 1, families
        assert unsupported[0]['family'] == 'usio_memory' and unsupported[0]['words'] == 0 and unsupported[0]['reason'], unsupported
        assert all(x['words'] > 0 and not x['reason'] for x in families if x['status'] == 'captured'), families
        services=trace['service_status']
        assert len(services) == 8 and all(x['status']=='captured' and x['words']>0 and not x['reason'] for x in services), services
        result['family_captures'].append({'own_fields':families,'services':services})
    result['passed'] = True
except Exception as exc:
    result['error'] = repr(exc)
    raise
finally:
    (out / 'result.json').write_text(json.dumps(result, indent=2))
    try:
        if launch_id:
            call('stop', {'launch_id': launch_id})
            result['stop_from_frozen'] = True
            (out / 'result.json').write_text(json.dumps(result, indent=2))
    finally:
        try:
            m.proc.stdin.close()
            m.proc.wait()
        finally:
            archive_runtime(profile, out)

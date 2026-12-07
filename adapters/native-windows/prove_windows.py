"""Qualify hwpause_win.py against the real Windows Demo Disc build. Writes receipt.json.

Every verdict comes from observed state. Host-time sleeps only space observations apart; the only timeouts are host
liveness guards that abort with an explicit error.
"""
import ctypes
import hashlib
import json
import os
import subprocess
import sys
import time

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from hwpause_win import NativeWindowsPauser, client  # noqa: E402
from pdb_fields import struct_fields  # noqa: E402

PACKAGE = r'C:\dev\helworks\builds\windows\package'
EXE = os.path.join(PACKAGE, 'helengine_windows.exe')
OUT = r'C:\temp\helworks-pause\windows'
BASE_ARGS = ['--idle-throttle', 'off', '--frames', '2000000000']  # --frames enables the player's frame counters
OBS_TIMES = [0.0, 0.5, 1.0, 2.0, 3.5]


def sha_file(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


FIELDS, APP_SIZE = struct_fields(EXE, 'helengine::windows::Win32Application')
OFF_R, OFF_I, OFF_A = FIELDS['RenderedFrameCount'][0], FIELDS['IdleFrameCount'][0], FIELDS['ActiveFrameCount'][0]


def launch(extra):
    si = subprocess.STARTUPINFO()
    si.dwFlags = 1      # STARTF_USESHOWWINDOW
    si.wShowWindow = 0  # SW_HIDE: the player's first ShowWindow(SW_SHOWDEFAULT) takes this -> no visible window
    args = [EXE] + BASE_ARGS + extra
    return subprocess.Popen(args, cwd=PACKAGE, startupinfo=si), args


def stacks(d):
    """Committed RW parts of every thread's stack allocation."""
    regs = d.regions()
    out = []
    for t, r in d.registers().items():
        if 'regs' not in r:
            continue
        rsp = int(r['regs']['Rsp'], 16)
        ab = next((a for b, s, st, p, ty, a in regs if b <= rsp < b + s), None)
        out += [(b, s) for b, s, st, p, ty, a in regs if a == ab and st == 0x1000 and (p & 0xFF) == 4 and not p & 0x100]
    return sorted(set(out))


def counter_candidates(d):
    cands = {}
    for b, s in stacks(d):
        data = d.read_memory(b, s)
        n = len(data) // 4
        u = np.frombuffer(data[:n * 4], dtype='<u4').astype(np.int64)
        idx = np.arange(0, n - (OFF_A // 4) - 1, 2)  # 8-byte aligned object base
        r, i, a = u[idx + OFF_R // 4], u[idx + OFF_I // 4], u[idx + OFF_A // 4]
        ok = (r > 0) & (r == i + a)
        for k in idx[ok]:
            cands[b + int(k) * 4] = int(u[k + OFF_R // 4])
    return cands


def locate_counter(d):
    """Find the Win32Application object on a stack: RenderedFrameCount == Idle + Active, and it grows while running."""
    d.pause()
    c1 = counter_candidates(d)
    d.resume(); d.pump(700)
    d.pause()
    c2 = counter_candidates(d)
    d.resume()
    good = [a for a in c1 if a in c2 and c2[a] > c1[a]]
    if len(good) != 1:
        raise RuntimeError(f'frame counter location ambiguous: {len(good)} candidates')
    return good[0]


def frame_counter(d, app):
    if app is None:
        return None
    b = d.read_memory(app, APP_SIZE)
    r, i, a = (int.from_bytes(b[o:o + 4], 'little') for o in (OFF_R, OFF_I, OFF_A))
    return {'rendered': r, 'idle': i, 'active': a}


def observe(d, app, label, t0):
    c_pre = d.thread_cycles()
    pc_pre = d.process_cycle_time()
    regs = d.registers()
    c_post = d.thread_cycles()
    dg = d.digest_private_writable(True)
    fc = frame_counter(d, app)
    pc_post = d.process_cycle_time()
    return {'label': label, 'host_t_s': round(time.perf_counter() - t0, 3), 'state': d.state,
            'thread_count': len(regs),
            'threads': {t: {'rip': v['regs']['Rip'], 'rsp': v['regs']['Rsp'], 'context_sha256': v['context_sha256'],
                            'kernel_100ns': v['kernel_100ns'], 'user_100ns': v['user_100ns']} if 'regs' in v else v
                        for t, v in regs.items()},
            'registers_sha256': hashlib.sha256(json.dumps({t: v.get('context_sha256') for t, v in regs.items()}, sort_keys=True).encode()).hexdigest(),
            'thread_cycles_pre': c_pre, 'thread_cycles_post': c_post, 'process_cycles_pre': pc_pre, 'process_cycles_post': pc_post,
            'memory': {'sha256': dg['sha256'], 'bytes': dg['bytes'], 'region_count': dg['region_count'],
                       'unreadable': len(dg['unreadable'])},
            '_regions': dg['regions'], 'frame_counter': fc}


def compare(obs):
    """Frozen checks across observations taken during one pause."""
    first = obs[0]
    reg_same = all(o['registers_sha256'] == first['registers_sha256'] and o['thread_count'] == first['thread_count'] for o in obs)
    times_same = all({t: (v.get('kernel_100ns'), v.get('user_100ns')) for t, v in o['threads'].items()} ==
                     {t: (v.get('kernel_100ns'), v.get('user_100ns')) for t, v in first['threads'].items()} for o in obs)
    # thread cycles between the end of one observation and the start of the next: no observer APCs in that window
    gaps = {}
    for a, b in zip(obs, obs[1:]):
        for t, c in b['thread_cycles_pre'].items():
            if t in a['thread_cycles_post'] and c != a['thread_cycles_post'][t]:
                gaps[t] = gaps.get(t, 0) + c - a['thread_cycles_post'][t]
    fc_same = all(o['frame_counter'] == first['frame_counter'] for o in obs)
    mem_same = all(o['memory']['sha256'] == first['memory']['sha256'] for o in obs)
    changed_regions = {}
    for a, b in zip(obs, obs[1:]):
        keys = set(a['_regions']) | set(b['_regions'])
        for k in keys:
            if a['_regions'].get(k) != b['_regions'].get(k):
                changed_regions.setdefault(k, []).append(f"{a['label']}->{b['label']}")
    return {'registers_identical': reg_same, 'thread_cpu_times_identical': times_same,
            'thread_cycles_between_observations': gaps, 'no_thread_cycles_between_observations': not gaps,
            'frame_counter_identical': fc_same, 'memory_digest_identical': mem_same,
            'memory_regions_that_changed': changed_regions,
            'changed_bytes_region_share': None}


def cycle(d, app, phase, t0):
    rec = {'phase': phase}
    rec['pre_pause'] = {'frame_counter': frame_counter(d, app), 'process_cycles': d.process_cycle_time()}
    ack = d.pause()
    rec['pause_ack'] = ack
    t_p = time.perf_counter()
    obs = []
    for k, at in enumerate(OBS_TIMES):
        while time.perf_counter() - t_p < at:
            time.sleep(0.01)
        obs.append(observe(d, app, f'obs{k}', t0))
    rec['pause_when_paused'] = d.pause()
    obs.append(observe(d, app, 'after_pause_when_paused', t0))
    rec['frozen'] = compare(obs)
    last = obs[-1]
    rec['resume_ack'] = d.resume()
    rec['resume_when_running'] = d.resume()
    d.pump(1500)
    # progress after resume: read while running (ReadProcessMemory needs no stop)
    run_fc = frame_counter(d, app)
    d.pause()
    after = observe(d, app, 'after_resume_1.5s', t0)
    d.resume()
    rec['progress'] = {
        'frame_counter_before': last['frame_counter'], 'frame_counter_running_sample': run_fc,
        'frame_counter_after': after['frame_counter'],
        'frame_counter_advanced': (app is not None and after['frame_counter']['rendered'] > last['frame_counter']['rendered']),
        'memory_changed': after['memory']['sha256'] != last['memory']['sha256'],
        'registers_changed': after['registers_sha256'] != last['registers_sha256'],
        'process_cycles_advanced': after['process_cycles_pre'] - last['process_cycles_post'],
    }
    for o in obs + [after]:
        o.pop('_regions', None)
        o.pop('thread_cycles_pre', None)
        o.pop('thread_cycles_post', None)
    rec['frozen_observations'] = obs
    rec['after_resume_observation'] = after
    f = rec['frozen']
    rec['checks'] = {
        'pause_ack_ok': ack.get('ok') is True and ack.get('changed') is True,
        'registers_identical_all_threads': f['registers_identical'],
        'thread_cpu_times_identical': f['thread_cpu_times_identical'],
        'no_thread_cycles_between_observations': f['no_thread_cycles_between_observations'],
        'frame_counter_identical': f['frame_counter_identical'] if app is not None else None,
        'private_writable_memory_digest_identical': f['memory_digest_identical'],
        'pause_when_paused_ok_no_change': rec['pause_when_paused'].get('ok') is True and rec['pause_when_paused'].get('changed') is False,
        'resume_ack_ok': rec['resume_ack'].get('ok') is True,
        'resume_when_running_refused': rec['resume_when_running'].get('ok') is False,
        'progress_after_resume': (rec['progress']['frame_counter_advanced'] if app is not None else True)
                                 and rec['progress']['memory_changed'] and rec['progress']['registers_changed'],
    }
    return rec


def startup_log_tail():
    p = os.path.join(PACKAGE, 'helengine_windows.startup.log')
    try:
        with open(p, encoding='utf-8', errors='replace') as f:
            return [l.strip() for l in f if 'scene' in l.lower()][-6:]
    except OSError:
        return None


def run_launch(extra, plan, t_settle_boot):
    proc, args = launch(extra)
    t0 = time.perf_counter()
    out = {'args': args, 'pid': proc.pid, 'cycles': []}
    d = NativeWindowsPauser(proc.pid)
    try:
        out['attach'] = d.attach()
        app = None
        for phase, at in plan:
            if phase.startswith('boot'):
                d.pump(int(t_settle_boot * 1000))
                out['cycles'].append(cycle(d, None, phase, t0))
                continue
            while time.perf_counter() - t0 < at:
                d.pump(100)
            if app is None:
                app = locate_counter(d)
                out['frame_counter_address'] = hex(app)
            out['cycles'][-1:] if False else None
            c = cycle(d, app, phase, t0)
            c['startup_log_scene_lines'] = startup_log_tail()
            out['cycles'].append(c)
        out['status_end'] = d.status()
        out['detach'] = d.detach()
        time.sleep(1.0)
        out['alive_after_detach'] = proc.poll() is None
    finally:
        if d.state not in ('detached',):
            try:
                d.detach()
            except Exception:
                pass
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    return out


def driver_death_test():
    """Kill the serving driver process while the player is paused: the player must survive and keep running."""
    proc, args = launch(['--scene', 'cube_test'])
    res = {'args': args, 'pid': proc.pid}
    port = 47119
    srv = subprocess.Popen([sys.executable, os.path.join(HERE, 'hwpause_win.py'), 'serve', str(proc.pid), str(port)],
                           stdout=subprocess.PIPE, text=True)
    try:
        res['serve_banner'] = json.loads(srv.stdout.readline())
        time.sleep(2)
        res['pause'] = client(port, 'pause')
        res['status_paused'] = {k: v for k, v in client(port, 'status').items() if k in ('state', 'process_alive', 'stop')}
        srv.kill(); srv.wait()
        time.sleep(1.5)
        res['player_alive_after_driver_killed'] = proc.poll() is None
        # attach a fresh driver: if the player is running freely, its threads advance
        d = NativeWindowsPauser(proc.pid)
        d.attach()
        a = d.process_cycle_time(); d.pump(1000); b = d.process_cycle_time()
        res['player_running_after_driver_killed_cycles_per_s'] = b - a
        d.detach()
        time.sleep(0.5)
        res['player_alive_after_second_detach'] = proc.poll() is None
        res['ok'] = res['player_alive_after_driver_killed'] and b > a and res['player_alive_after_second_detach']
    finally:
        if srv.poll() is None:
            srv.kill()
        if proc.poll() is None:
            proc.kill(); proc.wait()
    return res


def main():
    receipt = {
        'platform': 'windows', 'date': time.strftime('%Y-%m-%dT%H:%M:%S%z'),
        'mechanism': 'Win32 debug API: DebugActiveProcess + DebugSetProcessKillOnExit(FALSE); pause = DebugBreakProcess and '
                     'HOLD the resulting EXCEPTION_BREAKPOINT debug event (kernel keeps all debuggee threads frozen while a '
                     'debug event is outstanding); resume = ContinueDebugEvent(DBG_CONTINUE); registers = GetThreadContext '
                     '(CONTEXT_ALL) per thread; memory = VirtualQueryEx + ReadProcessMemory',
        'executable': {'path': EXE, 'sha256': sha_file(EXE)},
        'pdb': {'path': EXE[:-4] + '.pdb', 'sha256': sha_file(EXE[:-4] + '.pdb'),
                'frame_counter_fields': {'RenderedFrameCount': OFF_R, 'IdleFrameCount': OFF_I, 'ActiveFrameCount': OFF_A,
                                         'Win32Application_size': APP_SIZE}},
        'build_state': json.load(open(os.path.join(PACKAGE, '.helengine-build-state.json'), encoding='utf-8-sig')),
        'driver': {'path': os.path.join(HERE, 'hwpause_win.py'), 'sha256': sha_file(os.path.join(HERE, 'hwpause_win.py')),
                   'harness_sha256': sha_file(os.path.abspath(__file__))},
        'observation_schedule_s_after_ack': OBS_TIMES,
        'launches': [],
    }
    receipt['launches'].append(run_launch([], [('boot/loading', 0), ('menu (DemoDiscMainMenu, early)', 8), ('menu (later)', 14)], 0.4))
    receipt['launches'].append(run_launch(['--scene', 'cube_test'], [('boot/loading (scene launch)', 0), ('inside scene cube_test', 8), ('inside scene cube_test (later)', 13)], 0.8))
    receipt['driver_death_test'] = driver_death_test()
    totals = {}
    for L in receipt['launches']:
        for c in L['cycles']:
            for k, v in c['checks'].items():
                if v is None:
                    continue
                t = totals.setdefault(k, [0, 0])
                t[0] += bool(v); t[1] += 1
    receipt['totals_per_check'] = {k: f'{a}/{b}' for k, (a, b) in totals.items()}
    passed = sum(a for a, b in totals.values()) + int(receipt['driver_death_test'].get('ok', False))
    total = sum(b for a, b in totals.values()) + 1
    receipt['totals'] = {'passed': passed, 'total': total}
    with open(os.path.join(OUT, 'receipt.json'), 'w') as f:
        json.dump(receipt, f, indent=1)
    print(json.dumps({'totals': receipt['totals'], 'per_check': receipt['totals_per_check']}, indent=1))


if __name__ == '__main__':
    main()

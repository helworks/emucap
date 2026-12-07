"""Pause/resume driver for the native Windows helengine player (helengine_windows.exe).

Mechanism: the Win32 debug API. The driver attaches as a debugger (DebugActiveProcess), forces a stop with
DebugBreakProcess and holds the resulting EXCEPTION_BREAKPOINT debug event without continuing it. While a debug
event is outstanding the kernel keeps every thread of the debuggee frozen (DbgkpSuspendProcess), including threads
created later, so receiving that event IS the acknowledgment that all threads are stopped. resume continues the
held event (ContinueDebugEvent). DebugSetProcessKillOnExit(FALSE) is set immediately after attaching so that a
detach, or the driver dying, never kills the player.

Only the thread that called DebugActiveProcess receives debug events, so every operation runs on one owner thread.
Use the class in-process (single thread) or run `serve`, which owns the debug loop and accepts JSON-line commands on a
loopback TCP port (see README.md).
"""
import ctypes
import ctypes.wintypes as wt
import hashlib
import json
import queue
import socket
import socketserver
import struct
import sys
import threading
import time

k32 = ctypes.WinDLL('kernel32', use_last_error=True)

EXCEPTION_DEBUG_EVENT, CREATE_THREAD_DEBUG_EVENT, CREATE_PROCESS_DEBUG_EVENT = 1, 2, 3
EXIT_THREAD_DEBUG_EVENT, EXIT_PROCESS_DEBUG_EVENT, LOAD_DLL_DEBUG_EVENT = 4, 5, 6
UNLOAD_DLL_DEBUG_EVENT, OUTPUT_DEBUG_STRING_EVENT, RIP_EVENT = 7, 8, 9
DBG_CONTINUE = 0x00010002
DBG_EXCEPTION_NOT_HANDLED = 0x80010001
EXCEPTION_BREAKPOINT = 0x80000003
STATUS_WX86_BREAKPOINT = 0x4000001F
PROCESS_ALL_ACCESS = 0x1FFFFF
THREAD_ACCESS = 0x0002 | 0x0008 | 0x0040 | 0x0800  # SUSPEND_RESUME | GET_CONTEXT | QUERY_INFORMATION | QUERY_LIMITED
TH32CS_SNAPTHREAD = 0x4
MEM_COMMIT, MEM_PRIVATE = 0x1000, 0x20000
WRITABLE = {0x04, 0x08, 0x40, 0x80}  # RW, WRITECOPY, EXECUTE_READWRITE, EXECUTE_WRITECOPY
PAGE_GUARD = 0x100
CONTEXT_ALL = 0x10001F
CONTEXT_SIZE = 1232


class EXCEPTION_RECORD(ctypes.Structure):
    _fields_ = [('ExceptionCode', wt.DWORD), ('ExceptionFlags', wt.DWORD), ('ExceptionRecord', ctypes.c_void_p),
                ('ExceptionAddress', ctypes.c_void_p), ('NumberParameters', wt.DWORD),
                ('ExceptionInformation', ctypes.c_uint64 * 15)]


class EXCEPTION_DEBUG_INFO(ctypes.Structure):
    _fields_ = [('ExceptionRecord', EXCEPTION_RECORD), ('dwFirstChance', wt.DWORD)]


class CREATE_THREAD_DEBUG_INFO(ctypes.Structure):
    _fields_ = [('hThread', wt.HANDLE), ('lpThreadLocalBase', ctypes.c_void_p), ('lpStartAddress', ctypes.c_void_p)]


class CREATE_PROCESS_DEBUG_INFO(ctypes.Structure):
    _fields_ = [('hFile', wt.HANDLE), ('hProcess', wt.HANDLE), ('hThread', wt.HANDLE), ('lpBaseOfImage', ctypes.c_void_p),
                ('dwDebugInfoFileOffset', wt.DWORD), ('nDebugInfoSize', wt.DWORD), ('lpThreadLocalBase', ctypes.c_void_p),
                ('lpStartAddress', ctypes.c_void_p), ('lpImageName', ctypes.c_void_p), ('fUnicode', wt.WORD)]


class LOAD_DLL_DEBUG_INFO(ctypes.Structure):
    _fields_ = [('hFile', wt.HANDLE), ('lpBaseOfDll', ctypes.c_void_p), ('dwDebugInfoFileOffset', wt.DWORD),
                ('nDebugInfoSize', wt.DWORD), ('lpImageName', ctypes.c_void_p), ('fUnicode', wt.WORD)]


class EXIT_PROCESS_DEBUG_INFO(ctypes.Structure):
    _fields_ = [('dwExitCode', wt.DWORD)]


class _U(ctypes.Union):
    _fields_ = [('Exception', EXCEPTION_DEBUG_INFO), ('CreateThread', CREATE_THREAD_DEBUG_INFO),
                ('CreateProcessInfo', CREATE_PROCESS_DEBUG_INFO), ('LoadDll', LOAD_DLL_DEBUG_INFO),
                ('ExitProcess', EXIT_PROCESS_DEBUG_INFO)]


class DEBUG_EVENT(ctypes.Structure):
    _fields_ = [('dwDebugEventCode', wt.DWORD), ('dwProcessId', wt.DWORD), ('dwThreadId', wt.DWORD), ('u', _U)]


class MEMORY_BASIC_INFORMATION(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_uint64), ('AllocationBase', ctypes.c_uint64), ('AllocationProtect', wt.DWORD),
                ('PartitionId', wt.WORD), ('RegionSize', ctypes.c_uint64), ('State', wt.DWORD), ('Protect', wt.DWORD),
                ('Type', wt.DWORD)]


class THREADENTRY32(ctypes.Structure):
    _fields_ = [('dwSize', wt.DWORD), ('cntUsage', wt.DWORD), ('th32ThreadID', wt.DWORD), ('th32OwnerProcessID', wt.DWORD),
                ('tpBasePri', wt.LONG), ('tpDeltaPri', wt.LONG), ('dwFlags', wt.DWORD)]


for _name, _res, _args in [
    ('DebugActiveProcess', wt.BOOL, [wt.DWORD]), ('DebugActiveProcessStop', wt.BOOL, [wt.DWORD]),
    ('DebugSetProcessKillOnExit', wt.BOOL, [wt.BOOL]), ('DebugBreakProcess', wt.BOOL, [wt.HANDLE]),
    ('WaitForDebugEvent', wt.BOOL, [ctypes.POINTER(DEBUG_EVENT), wt.DWORD]),
    ('ContinueDebugEvent', wt.BOOL, [wt.DWORD, wt.DWORD, wt.DWORD]),
    ('OpenProcess', wt.HANDLE, [wt.DWORD, wt.BOOL, wt.DWORD]), ('OpenThread', wt.HANDLE, [wt.DWORD, wt.BOOL, wt.DWORD]),
    ('CloseHandle', wt.BOOL, [wt.HANDLE]),
    ('GetThreadContext', wt.BOOL, [wt.HANDLE, ctypes.c_void_p]),
    ('ReadProcessMemory', wt.BOOL, [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]),
    ('VirtualQueryEx', ctypes.c_size_t, [wt.HANDLE, ctypes.c_void_p, ctypes.POINTER(MEMORY_BASIC_INFORMATION), ctypes.c_size_t]),
    ('CreateToolhelp32Snapshot', wt.HANDLE, [wt.DWORD, wt.DWORD]),
    ('Thread32First', wt.BOOL, [wt.HANDLE, ctypes.POINTER(THREADENTRY32)]),
    ('Thread32Next', wt.BOOL, [wt.HANDLE, ctypes.POINTER(THREADENTRY32)]),
    ('QueryThreadCycleTime', wt.BOOL, [wt.HANDLE, ctypes.POINTER(ctypes.c_uint64)]),
    ('QueryProcessCycleTime', wt.BOOL, [wt.HANDLE, ctypes.POINTER(ctypes.c_uint64)]),
    ('GetThreadTimes', wt.BOOL, [wt.HANDLE] + [ctypes.POINTER(ctypes.c_uint64)] * 4),
    ('GetExitCodeProcess', wt.BOOL, [wt.HANDLE, ctypes.POINTER(wt.DWORD)]),
    ('GetModuleHandleW', wt.HMODULE, [wt.LPCWSTR]), ('GetProcAddress', ctypes.c_void_p, [wt.HMODULE, ctypes.c_char_p]),
]:
    _fn = getattr(k32, _name)
    _fn.restype, _fn.argtypes = _res, _args

_NTDLL = k32.GetModuleHandleW('ntdll.dll')
# ntdll is mapped at the same base in every process of a boot session, so this is the remote break address too.
DBG_BREAKPOINT_ADDRESS = k32.GetProcAddress(_NTDLL, b'DbgBreakPoint')

REG_NAMES = ['Rax', 'Rcx', 'Rdx', 'Rbx', 'Rsp', 'Rbp', 'Rsi', 'Rdi', 'R8', 'R9', 'R10', 'R11', 'R12', 'R13', 'R14', 'R15', 'Rip']


class DriverError(Exception):
    pass


def _err(what):
    return DriverError(f'{what} failed: WinError {ctypes.get_last_error()}')


class NativeWindowsPauser:
    """All methods must be called from the thread that called attach()."""

    def __init__(self, pid, pause_guard_seconds=30.0):
        self.pid = int(pid)
        self.pause_guard_seconds = pause_guard_seconds
        self.process = None
        self.state = 'detached'  # detached | running | paused | exited
        self.held_event = None  # (pid, tid) of the outstanding breakpoint while paused
        self.held_info = None
        self.event_counts = {}
        self.first_chance_exceptions = 0
        self.exit_code = None

    # ---- debug event plumbing -------------------------------------------------------------------------------
    def _note(self, key):
        self.event_counts[key] = self.event_counts.get(key, 0) + 1

    @staticmethod
    def _close_event_handles(ev):
        code = ev.dwDebugEventCode
        if code == CREATE_PROCESS_DEBUG_EVENT and ev.u.CreateProcessInfo.hFile:
            k32.CloseHandle(ev.u.CreateProcessInfo.hFile)
        elif code == LOAD_DLL_DEBUG_EVENT and ev.u.LoadDll.hFile:
            k32.CloseHandle(ev.u.LoadDll.hFile)

    @staticmethod
    def _is_break_event(ev):
        if ev.dwDebugEventCode != EXCEPTION_DEBUG_EVENT:
            return False
        return ev.u.Exception.ExceptionRecord.ExceptionCode in (EXCEPTION_BREAKPOINT, STATUS_WX86_BREAKPOINT)

    @staticmethod
    def _wait_event(timeout_ms):
        ev = DEBUG_EVENT()
        if not k32.WaitForDebugEvent(ctypes.byref(ev), timeout_ms):
            if ctypes.get_last_error() == 121:  # ERROR_SEM_TIMEOUT
                return None
            raise _err('WaitForDebugEvent')
        return ev

    @staticmethod
    def _continue(ev, status=DBG_CONTINUE):
        if not k32.ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, status):
            raise _err('ContinueDebugEvent')

    def _dispatch_running(self, ev):
        """Handle an event that is not the stop we are waiting for, and let the process continue."""
        code = ev.dwDebugEventCode
        self._note(code)
        self._close_event_handles(ev)
        if code == EXIT_PROCESS_DEBUG_EVENT:
            self.exit_code = ev.u.ExitProcess.dwExitCode
            self.state = 'exited'
            self._continue(ev)
            return
        if code == EXCEPTION_DEBUG_EVENT and not self._is_break_event(ev):
            # The player's own (C++) exceptions: never swallow them, hand them back to the process.
            self.first_chance_exceptions += 1
            self._continue(ev, DBG_EXCEPTION_NOT_HANDLED)
            return
        self._continue(ev)

    def pump(self, timeout_ms=0):
        """While running, service pending debug events so the player is never held by unrelated events."""
        if self.state != 'running':
            return
        deadline = time.monotonic() + timeout_ms / 1000.0
        while self.state == 'running':
            left = max(0, int((deadline - time.monotonic()) * 1000))
            ev = self._wait_event(min(left, 50))
            if ev is None:
                if time.monotonic() >= deadline:
                    return
                continue
            if self._is_break_event(ev):
                # A breakpoint nobody asked for: never hold it while "running".
                self._note('unrequested_breakpoint')
                self._continue(ev)
                continue
            self._dispatch_running(ev)

    def _wait_for_stop(self, what):
        deadline = time.monotonic() + self.pause_guard_seconds
        while True:
            if time.monotonic() > deadline:
                # Host liveness guard: an explicit error, never a success.
                raise DriverError(f'{what}: no stop event within the host liveness guard of {self.pause_guard_seconds}s')
            ev = self._wait_event(100)
            if ev is None:
                continue
            if self._is_break_event(ev):
                rec = ev.u.Exception.ExceptionRecord
                self.held_event = (ev.dwProcessId, ev.dwThreadId)
                self.held_info = {'break_thread_id': ev.dwThreadId,
                                  'exception_address': hex(rec.ExceptionAddress or 0),
                                  'is_ntdll_DbgBreakPoint': (rec.ExceptionAddress or 0) == DBG_BREAKPOINT_ADDRESS,
                                  'first_chance': bool(ev.u.Exception.dwFirstChance)}
                self.state = 'paused'
                self._note('stop_breakpoint')
                return
            self._dispatch_running(ev)
            if self.state == 'exited':
                raise DriverError(f'{what}: process exited (code {self.exit_code}) before stopping')

    # ---- public commands --------------------------------------------------------------------------------------
    def attach(self, leave_paused=False):
        if not k32.DebugActiveProcess(self.pid):
            raise _err('DebugActiveProcess')
        if not k32.DebugSetProcessKillOnExit(False):
            raise _err('DebugSetProcessKillOnExit')
        self.process = k32.OpenProcess(PROCESS_ALL_ACCESS, False, self.pid)
        if not self.process:
            raise _err('OpenProcess')
        self.state = 'running'
        # Attach delivers CREATE_PROCESS, CREATE_THREAD*, LOAD_DLL* and then the loader's attach breakpoint.
        self._wait_for_stop('attach')
        if not leave_paused:
            self.resume()
        return self.status()

    def pause(self):
        if self.state == 'paused':
            return {'ok': True, 'changed': False, 'state': 'paused', 'note': 'already paused; the held stop is unchanged',
                    'stop': self.held_info}
        if self.state != 'running':
            return {'ok': False, 'changed': False, 'state': self.state, 'error': f'cannot pause in state {self.state}'}
        t0 = time.perf_counter()
        if not k32.DebugBreakProcess(self.process):
            raise _err('DebugBreakProcess')
        self._wait_for_stop('pause')
        return {'ok': True, 'changed': True, 'state': 'paused', 'stop': self.held_info,
                'ack_latency_ms': round((time.perf_counter() - t0) * 1000, 3)}

    def resume(self):
        if self.state == 'running':
            return {'ok': False, 'changed': False, 'state': 'running', 'error': 'not paused; nothing to release'}
        if self.state != 'paused':
            return {'ok': False, 'changed': False, 'state': self.state, 'error': f'cannot resume in state {self.state}'}
        pid, tid = self.held_event
        if not k32.ContinueDebugEvent(pid, tid, DBG_CONTINUE):
            raise _err('ContinueDebugEvent')
        self.held_event = None
        self.held_info = None
        self.state = 'running'
        return {'ok': True, 'changed': True, 'state': 'running'}

    def status(self):
        code = wt.DWORD()
        alive = bool(self.process) and k32.GetExitCodeProcess(self.process, ctypes.byref(code)) and code.value == 259
        return {'ok': True, 'pid': self.pid, 'state': self.state, 'process_alive': bool(alive), 'stop': self.held_info,
                'first_chance_exceptions_passed_through': self.first_chance_exceptions,
                'event_counts': {str(k): v for k, v in self.event_counts.items()},
                'process_cycle_time': self.process_cycle_time()}

    def detach(self):
        if self.state == 'paused':
            self.resume()
        if self.state in ('running', 'exited'):
            k32.DebugActiveProcessStop(self.pid)
        if self.process:
            k32.CloseHandle(self.process)
            self.process = None
        self.state = 'detached'
        return {'ok': True, 'state': 'detached'}

    # ---- observation ------------------------------------------------------------------------------------------
    def process_cycle_time(self):
        if not self.process:
            return None
        v = ctypes.c_uint64()
        return v.value if k32.QueryProcessCycleTime(self.process, ctypes.byref(v)) else None

    def thread_ids(self):
        snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
        if snap in (None, wt.HANDLE(-1).value):
            raise _err('CreateToolhelp32Snapshot')
        try:
            te = THREADENTRY32()
            te.dwSize = ctypes.sizeof(THREADENTRY32)
            out = []
            ok = k32.Thread32First(snap, ctypes.byref(te))
            while ok:
                if te.th32OwnerProcessID == self.pid:
                    out.append(te.th32ThreadID)
                ok = k32.Thread32Next(snap, ctypes.byref(te))
            return sorted(out)
        finally:
            k32.CloseHandle(snap)

    def thread_cycles(self):
        """Per-thread cycle counters WITHOUT touching thread contexts (GetThreadContext itself charges cycles)."""
        out = {}
        for t in self.thread_ids():
            h = k32.OpenThread(THREAD_ACCESS, False, t)
            if not h:
                continue
            v = ctypes.c_uint64()
            k32.QueryThreadCycleTime(h, ctypes.byref(v))
            k32.CloseHandle(h)
            out[str(t)] = v.value
        return out

    def registers(self, tid=None):
        """Full CONTEXT_ALL for every thread (or one): tid -> {regs, eflags, context_sha256, times}."""
        tids = [tid] if tid is not None else self.thread_ids()
        raw = ctypes.create_string_buffer(CONTEXT_SIZE + 16)
        base = (ctypes.addressof(raw) + 15) & ~15
        out = {}
        for t in tids:
            h = k32.OpenThread(THREAD_ACCESS, False, t)
            if not h:
                out[str(t)] = {'error': f'OpenThread WinError {ctypes.get_last_error()}'}
                continue
            try:
                ctypes.memset(base, 0, CONTEXT_SIZE)
                struct.pack_into('<I', (ctypes.c_char * CONTEXT_SIZE).from_address(base), 48, CONTEXT_ALL)
                if not k32.GetThreadContext(h, base):
                    out[str(t)] = {'error': f'GetThreadContext WinError {ctypes.get_last_error()}'}
                    continue
                blob = ctypes.string_at(base, CONTEXT_SIZE)
                regs = dict(zip(REG_NAMES, struct.unpack_from('<17Q', blob, 120)))
                c, e, kt, ut = (ctypes.c_uint64() for _ in range(4))
                k32.GetThreadTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(kt), ctypes.byref(ut))
                out[str(t)] = {
                    'regs': {k: f'0x{v:016x}' for k, v in regs.items()},
                    'eflags': f'0x{struct.unpack_from("<I", blob, 68)[0]:08x}',
                    # Bytes 48.. = everything GetThreadContext fills (flags, mxcsr, segments, debug regs, GPRs, RIP,
                    # x87/XMM save area, vector registers, branch records). P1Home..P6Home are scratch and skipped.
                    'context_sha256': hashlib.sha256(blob[48:]).hexdigest(),
                    'kernel_100ns': kt.value, 'user_100ns': ut.value,
                }
            finally:
                k32.CloseHandle(h)
        return out

    def read_memory(self, address, size):
        buf = ctypes.create_string_buffer(size)
        got = ctypes.c_size_t()
        if not k32.ReadProcessMemory(self.process, ctypes.c_void_p(address), buf, size, ctypes.byref(got)):
            raise _err(f'ReadProcessMemory(0x{address:x},{size})')
        return buf.raw[:got.value]

    def regions(self):
        mbi = MEMORY_BASIC_INFORMATION()
        addr = 0
        out = []
        while addr < 0x7FFFFFFF0000:
            if not k32.VirtualQueryEx(self.process, ctypes.c_void_p(addr), ctypes.byref(mbi), ctypes.sizeof(mbi)):
                break
            out.append((mbi.BaseAddress, mbi.RegionSize, mbi.State, mbi.Protect, mbi.Type, mbi.AllocationBase))
            nxt = mbi.BaseAddress + mbi.RegionSize
            if nxt <= addr:
                break
            addr = nxt
        return out

    def writable_private_regions(self):
        return [(b, s, p) for b, s, st, p, ty, ab in self.regions()
                if st == MEM_COMMIT and ty == MEM_PRIVATE and (p & 0xFF) in WRITABLE and not (p & PAGE_GUARD)]

    def digest_private_writable(self, keep_region_digests=True):
        """SHA-256 over ALL committed, private, writable memory (every byte, no sampling)."""
        total = hashlib.sha256()
        per_region = {}
        total_bytes = 0
        count = 0
        unreadable = []
        chunk = 16 << 20
        buf = ctypes.create_string_buffer(chunk)
        got = ctypes.c_size_t()
        for base, size, prot in self.writable_private_regions():
            rh = hashlib.sha256()
            off = 0
            while off < size:
                n = min(chunk, size - off)
                if not k32.ReadProcessMemory(self.process, ctypes.c_void_p(base + off), buf, n, ctypes.byref(got)) or got.value != n:
                    unreadable.append({'base': hex(base + off), 'size': n, 'error': ctypes.get_last_error()})
                    rh.update(b'<unreadable>')
                else:
                    rh.update(ctypes.string_at(buf, n))
                    total_bytes += n
                off += n
            d = rh.digest()
            count += 1
            total.update(struct.pack('<QQI', base, size, prot) + d)
            if keep_region_digests:
                per_region[f'{base:#x}+{size:#x}'] = d.hex()[:16]
        return {'sha256': total.hexdigest(), 'bytes': total_bytes, 'region_count': count,
                'unreadable': unreadable, 'regions': per_region if keep_region_digests else None}


# ---- serve / client -----------------------------------------------------------------------------------------------
def serve(pid, port, attach_paused=False):
    """Own the debug loop on this thread; accept JSON-line commands on 127.0.0.1:port from worker threads."""
    commands = queue.Queue()
    drv = NativeWindowsPauser(pid)
    drv.attach(leave_paused=attach_paused)

    class Handler(socketserver.StreamRequestHandler):
        def handle(self):
            for line in self.rfile:
                reply = queue.Queue(1)
                commands.put((json.loads(line), reply))
                self.wfile.write((json.dumps(reply.get()) + '\n').encode())
                self.wfile.flush()

    srv = socketserver.ThreadingTCPServer(('127.0.0.1', port), Handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    print(json.dumps({'serving': port, 'pid': pid, 'state': drv.state}), flush=True)
    running = True
    while running:
        try:
            req, reply = commands.get(timeout=0.02)
        except queue.Empty:
            drv.pump(20)
            continue
        cmd = req.get('cmd')
        try:
            if cmd == 'pause':
                res = drv.pause()
            elif cmd == 'resume':
                res = drv.resume()
            elif cmd == 'status':
                res = drv.status()
            elif cmd == 'regs':
                res = {'ok': True, 'state': drv.state, 'threads': drv.registers(req.get('tid'))}
            elif cmd == 'read':
                res = {'ok': True, 'address': req['address'], 'hex': drv.read_memory(int(req['address'], 0), int(req['size'])).hex()}
            elif cmd == 'digest':
                res = {'ok': True, 'state': drv.state, **drv.digest_private_writable(req.get('regions', False))}
            elif cmd == 'detach':
                res = drv.detach()
                running = False
            else:
                res = {'ok': False, 'error': f'unknown command {cmd}'}
        except Exception as exc:  # report, never fake success
            res = {'ok': False, 'error': str(exc)}
        reply.put(res)
    srv.shutdown()


def client(port, cmd, **kw):
    with socket.create_connection(('127.0.0.1', port)) as s:
        s.sendall((json.dumps({'cmd': cmd, **kw}) + '\n').encode())
        return json.loads(s.makefile('r').readline())


def main(argv):
    if len(argv) >= 2 and argv[0] == 'serve':
        serve(int(argv[1]), int(argv[2]) if len(argv) > 2 and argv[2].isdigit() else 47110, attach_paused='--paused' in argv)
        return 0
    if argv and argv[0] in ('pause', 'resume', 'status', 'regs', 'read', 'digest', 'detach'):
        port, kw, rest = 47110, {}, argv[1:]
        if '--port' in rest:
            i = rest.index('--port')
            port = int(rest[i + 1])
            rest = rest[:i] + rest[i + 2:]
        if argv[0] == 'read':
            kw = {'address': rest[0], 'size': int(rest[1])}
        if argv[0] == 'regs' and rest:
            kw = {'tid': int(rest[0])}
        if argv[0] == 'digest' and '--regions' in rest:
            kw = {'regions': True}
        print(json.dumps(client(port, argv[0], **kw), indent=1))
        return 0
    print(__doc__)
    print('usage: hwpause_win.py serve <pid> [port] [--paused]\n'
          '       hwpause_win.py (pause|resume|status|regs [tid]|read <addr> <size>|digest [--regions]|detach) [--port N]')
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

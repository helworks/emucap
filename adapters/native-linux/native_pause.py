#!/usr/bin/env python3
"""Whole-process pause driver for native Linux HelEngine players (helengine_linux).

Mechanism: GDB/MI in all-stop mode. The driver owns one gdb process which launches the game
(Yama ptrace_scope=1 only allows ancestors to trace, so gdb must be the game's parent and this
driver must be gdb's parent to read /proc/<pid>/mem). gdb traces every thread, including threads
created later (PTRACE_O_TRACECLONE), so an all-stop interrupt freezes the whole thread group.

A pause is reported ok only after
  1. gdb acknowledged the stop with a *stopped record,
  2. -thread-info lists every thread as "stopped",
  3. every tid in /proc/<pid>/task is in state 't' (ptrace stop), and the tid set equals gdb's.
Otherwise the call returns an explicit error and never claims a freeze.

The engine is not modified and has no pause command; the freeze is external.

Usage:
  native_pause.py serve --socket S --log GAME_LOG [--cwd DIR] [--env K=V ...] -- EXE [ARGS...]
  native_pause.py call --socket S METHOD [JSON_PARAMS]
Methods: hello, status, pause, resume, read_registers, read_memory, observe, detach, terminate.
"""
import argparse
import hashlib
import json
import os
import queue
import shlex
import signal
import socket
import subprocess
import sys
import threading
import time

LIVENESS_GUARD_SECONDS = 60.0
MEMORY_CHUNK = 16 * 1024 * 1024
MAX_READ_MEMORY = 1024 * 1024
PAGE = os.sysconf("SC_PAGE_SIZE")


class MiError(Exception):
    """An explicit failure reported to the caller (never converted into success)."""

    def __init__(self, kind, message):
        super().__init__(message)
        self.Kind = kind


def parse_mi_value(text, index):
    """Parse one GDB/MI value (c-string, tuple or list) starting at index."""
    char = text[index]
    if char == '"':
        out = []
        index += 1
        while True:
            c = text[index]
            if c == '\\':
                nxt = text[index + 1]
                mapping = {'n': '\n', 't': '\t', '"': '"', '\\': '\\', 'r': '\r'}
                if nxt in mapping:
                    out.append(mapping[nxt])
                    index += 2
                elif nxt.isdigit():
                    out.append(chr(int(text[index + 1:index + 4], 8)))
                    index += 4
                else:
                    out.append(nxt)
                    index += 2
            elif c == '"':
                return ''.join(out), index + 1
            else:
                out.append(c)
                index += 1
    if char == '{':
        result = {}
        index += 1
        if text[index] == '}':
            return result, index + 1
        while True:
            key, index = parse_mi_name(text, index)
            value, index = parse_mi_value(text, index + 1)
            result[key] = value
            if text[index] == '}':
                return result, index + 1
            index += 1
    if char == '[':
        result = []
        index += 1
        if text[index] == ']':
            return result, index + 1
        while True:
            if text[index] in '"{[':
                value, index = parse_mi_value(text, index)
            else:
                _, index = parse_mi_name(text, index)
                value, index = parse_mi_value(text, index + 1)
            result.append(value)
            if text[index] == ']':
                return result, index + 1
            index += 1
    raise ValueError("bad MI value at %d: %r" % (index, text[index:index + 40]))


def parse_mi_name(text, index):
    """Parse an MI variable name up to '='."""
    end = text.index('=', index)
    return text[index:end], end


def parse_mi_results(text):
    """Parse ',name=value,...' result lists into a dict."""
    result = {}
    index = 0
    while index < len(text):
        if text[index] == ',':
            index += 1
        key, index = parse_mi_name(text, index)
        value, index = parse_mi_value(text, index + 1)
        result[key] = value
    return result


def proc_thread_states(pid):
    """Return {tid: {state, utime, stime, sched_ns}} read from /proc for every task."""
    threads = {}
    for name in os.listdir("/proc/%d/task" % pid):
        tid = int(name)
        try:
            with open("/proc/%d/task/%d/stat" % (pid, tid)) as handle:
                stat = handle.read()
            with open("/proc/%d/task/%d/schedstat" % (pid, tid)) as handle:
                sched = handle.read().split()
            with open("/proc/%d/task/%d/comm" % (pid, tid)) as handle:
                comm = handle.read().strip()
        except FileNotFoundError:
            continue
        fields = stat[stat.rindex(')') + 2:].split()
        threads[tid] = {"comm": comm, "state": fields[0], "utime": int(fields[11]), "stime": int(fields[12]),
                        "sched_ns": int(sched[0]), "sched_slices": int(sched[2])}
    return threads


def digest_private_writable(pid):
    """Hash every writable private mapping in full via /proc/pid/mem."""
    total = hashlib.sha256()
    regions = []
    total_bytes = 0
    unread_bytes = 0
    with open("/proc/%d/maps" % pid) as handle:
        maps = handle.read().splitlines()
    fd = os.open("/proc/%d/mem" % pid, os.O_RDONLY)
    try:
        for line in maps:
            parts = line.split(None, 5)
            perms = parts[1]
            if perms[1] != 'w' or perms[3] != 'p':
                continue
            start, end = (int(x, 16) for x in parts[0].split('-'))
            region = hashlib.sha256()
            offset = start
            failed = 0
            while offset < end:
                size = min(MEMORY_CHUNK, end - offset)
                try:
                    data = os.pread(fd, size, offset)
                except OSError:
                    data = b''
                if len(data) == size:
                    region.update(data)
                    offset += size
                    continue
                # Short read: walk page by page so only truly unreadable pages (e.g. MADV_GUARD_INSTALL
                # guard pages of thread stacks, VmFlags "gu") are skipped; every readable byte is hashed.
                chunk_end = offset + size
                while offset < chunk_end:
                    try:
                        page = os.pread(fd, PAGE, offset)
                    except OSError:
                        page = b''
                    if len(page) != PAGE:
                        failed += PAGE
                        region.update(b'\0' * PAGE)
                    else:
                        region.update(page)
                    offset += PAGE
            digest = region.hexdigest()
            total.update(("%x-%x:%s;" % (start, end, digest)).encode())
            total_bytes += end - start
            unread_bytes += failed
            regions.append({"range": parts[0], "path": parts[5] if len(parts) > 5 else "",
                            "bytes": end - start, "unread": failed, "sha256": digest})
    finally:
        os.close(fd)
    return {"sha256": total.hexdigest(), "regions": len(regions), "bytes": total_bytes,
            "unread_bytes": unread_bytes, "per_region": regions}


class GdbSession:
    """One gdb/MI process that launched and traces one game process."""

    def __init__(self, exe, args, log, cwd, env):
        self.Lock = threading.Lock()
        self.Cond = threading.Condition()
        self.Results = {}
        self.Token = 100
        self.State = "starting"
        self.StopCount = 0
        self.LastStop = None
        self.Pid = None
        self.Detached = False
        gdb_env = dict(os.environ)
        gdb_env["SHELL"] = "/bin/sh"
        self.Gdb = subprocess.Popen(["gdb", "--interpreter=mi3", "-nx", "-q"], stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, bufsize=1,
                                    env=gdb_env, start_new_session=True)
        self.Reader = threading.Thread(target=self.read_loop, daemon=True)
        self.Reader.start()
        for command in ["-gdb-set mi-async on", "-gdb-set non-stop off", "-gdb-set pagination off",
                        "-gdb-set confirm off", "-gdb-set auto-load off", "-gdb-set debuginfod enabled off",
                        "-gdb-set print thread-events off", "-gdb-set print inferior-events off",
                        "-gdb-set startup-with-shell on", "-gdb-set detach-on-fork on",
                        "-gdb-set follow-fork-mode parent",
                        "-interpreter-exec console \"handle all nostop noprint pass\"",
                        "-interpreter-exec console \"handle SIGINT stop print nopass\""]:
            self.command(command)
        for key, value in env.items():
            self.command("-interpreter-exec console %s" % mi_quote("set environment %s=%s" % (key, value)))
        self.command("-environment-cd %s" % mi_quote(cwd))
        self.command("-file-exec-and-symbols %s" % mi_quote(exe), timeout=300)
        redirect = " ".join(shlex.quote(a) for a in args) + " >%s 2>&1 </dev/null" % shlex.quote(log)
        self.command("-exec-arguments %s" % redirect)
        self.command("-exec-run")
        with self.Cond:
            ok = self.Cond.wait_for(lambda: self.State in ("running", "stopped", "exited"), LIVENESS_GUARD_SECONDS)
        if not ok:
            raise MiError("launch_unacknowledged", "gdb never reported the inferior running")
        groups = self.command("-list-thread-groups")
        for group in groups.get("groups", []):
            if "pid" in group:
                self.Pid = int(group["pid"])
        if not self.Pid:
            raise MiError("launch_failed", "no inferior pid after -exec-run")

    def read_loop(self):
        """Consume gdb stdout, routing results by token and tracking exec state."""
        for line in self.Gdb.stdout:
            line = line.rstrip('\n')
            if not line or line == "(gdb) ":
                continue
            token = ""
            index = 0
            while index < len(line) and line[index].isdigit():
                index += 1
            token, body = line[:index], line[index:]
            kind = body[0]
            if kind not in "^*=":
                continue
            comma = body.find(',')
            klass = body[1:] if comma < 0 else body[1:comma]
            payload = {}
            if comma >= 0:
                try:
                    payload = parse_mi_results(body[comma + 1:])
                except (ValueError, IndexError):
                    payload = {"unparsed": body[comma + 1:]}
            with self.Cond:
                if kind == '^' and token:
                    self.Results[int(token)] = (klass, payload)
                elif kind == '*' and klass == "running":
                    self.State = "running"
                elif kind == '*' and klass == "stopped":
                    reason = payload.get("reason", "")
                    self.StopCount += 1
                    self.LastStop = payload
                    self.State = "exited" if reason.startswith("exited") else "stopped"
                elif kind == '=' and klass == "thread-group-exited":
                    self.State = "exited"
                self.Cond.notify_all()
        with self.Cond:
            self.State = "gdb_gone"
            self.Cond.notify_all()

    def command(self, text, timeout=LIVENESS_GUARD_SECONDS):
        """Send one MI command and wait for its result record; ^error raises."""
        with self.Lock:
            self.Token += 1
            token = self.Token
            self.Gdb.stdin.write("%d%s\n" % (token, text))
            self.Gdb.stdin.flush()
        with self.Cond:
            ok = self.Cond.wait_for(lambda: token in self.Results or self.State == "gdb_gone", timeout)
            if not ok:
                raise MiError("liveness_guard", "no gdb result for %r within host guard" % text)
            if token not in self.Results:
                raise MiError("gdb_gone", "gdb exited")
            klass, payload = self.Results.pop(token)
        if klass == "error":
            raise MiError("gdb_error", payload.get("msg", "unknown gdb error"))
        return payload

    def gdb_threads(self):
        """Return gdb's thread table: [{id, lwp, state}]."""
        info = self.command("-thread-info")
        threads = []
        for thread in info.get("threads", []):
            target = thread.get("target-id", "")
            # "Thread 0x... (LWP N)" once libthread_db is active; "process N" for the lone initial thread.
            if "LWP " in target:
                lwp = int(target.split("LWP ")[1].rstrip(")").split()[0])
            elif target.startswith("process "):
                lwp = int(target.split()[1])
            else:
                lwp = None
            threads.append({"id": thread["id"], "lwp": lwp, "state": thread.get("state"),
                            "name": thread.get("name", "")})
        return threads

    def verify_frozen(self):
        """Prove the whole thread group is stopped: gdb view and kernel view agree."""
        threads = self.gdb_threads()
        proc = proc_thread_states(self.Pid)
        gdb_lwps = {t["lwp"] for t in threads}
        problems = []
        not_stopped = [t for t in threads if t["state"] != "stopped"]
        if not_stopped:
            problems.append("gdb threads not stopped: %s" % not_stopped)
        not_traced = {tid: s["state"] for tid, s in proc.items() if s["state"] != 't'}
        if not_traced:
            problems.append("/proc tasks not in ptrace stop: %s" % not_traced)
        if gdb_lwps != set(proc):
            problems.append("tid mismatch gdb=%s proc=%s" % (sorted(gdb_lwps), sorted(proc)))
        return problems, threads, proc

    def require_alive(self):
        if self.Detached:
            raise MiError("detached", "driver already detached from the process")
        if self.State in ("exited", "gdb_gone"):
            raise MiError("exited", "game process is gone (state %s)" % self.State)

    def pause(self):
        self.require_alive()
        changed = False
        if self.State == "running":
            before = self.StopCount
            self.command("-exec-interrupt")
            with self.Cond:
                ok = self.Cond.wait_for(lambda: self.StopCount > before or self.State in ("exited", "gdb_gone"),
                                        LIVENESS_GUARD_SECONDS)
            if not ok:
                raise MiError("pause_unacknowledged", "gdb did not report *stopped (host liveness guard)")
            self.require_alive()
            changed = True
        problems, threads, proc = self.verify_frozen()
        if problems:
            raise MiError("not_frozen", "; ".join(problems))
        return {"state": "frozen", "changed": changed, "threads": len(threads), "tids": sorted(proc),
                "stop": self.LastStop if changed else None}

    def resume(self):
        self.require_alive()
        if self.State != "stopped":
            raise MiError("not_paused", "resume is only valid while frozen (state %s)" % self.State)
        self.command("-exec-continue")
        with self.Cond:
            ok = self.Cond.wait_for(lambda: self.State != "stopped", LIVENESS_GUARD_SECONDS)
        if not ok:
            raise MiError("resume_unacknowledged", "gdb did not report *running (host liveness guard)")
        self.require_alive()
        proc = proc_thread_states(self.Pid)
        traced = {tid: s["state"] for tid, s in proc.items() if s["state"] == 't'}
        return {"state": "running", "changed": True, "threads": len(proc), "still_in_ptrace_stop": traced}

    def status(self):
        proc = proc_thread_states(self.Pid) if self.State not in ("exited", "gdb_gone") else {}
        return {"state": "frozen" if self.State == "stopped" else self.State, "pid": self.Pid,
                "detached": self.Detached, "threads": len(proc),
                "proc_states": sorted({s["state"] for s in proc.values()})}

    def read_registers(self, thread=None):
        """Read every register of one gdb thread id, or of all threads when thread is None."""
        self.require_alive()
        if self.State != "stopped":
            raise MiError("not_paused", "registers are only read while frozen")
        if not hasattr(self, "RegisterNames"):
            self.RegisterNames = self.command("-data-list-register-names")["register-names"]
        ids = [thread] if thread else [t["id"] for t in self.gdb_threads()]
        result = {}
        for tid in ids:
            values = self.command("-data-list-register-values --thread %s --frame 0 x" % tid)["register-values"]
            regs = {self.RegisterNames[int(v["number"])]: v["value"] for v in values
                    if self.RegisterNames[int(v["number"])]}
            result[tid] = regs
        return result

    def read_memory(self, address, length):
        self.require_alive()
        if self.State != "stopped":
            raise MiError("not_paused", "memory is only read while frozen")
        if length <= 0 or length > MAX_READ_MEMORY:
            raise MiError("bad_length", "length must be 1..%d" % MAX_READ_MEMORY)
        payload = self.command("-data-read-memory-bytes %d %d" % (address, length))
        blocks = payload.get("memory", [])
        data = "".join(b["contents"] for b in blocks)
        if len(data) != 2 * length:
            raise MiError("partial_read", "read %d of %d bytes" % (len(data) // 2, length))
        return {"address": address, "hex": data}

    def observe(self, include_regions=False):
        """Full frozen-state observation: registers of all threads, /proc times, memory digest."""
        problems, threads, proc = self.verify_frozen()
        regs = self.read_registers()
        per_thread = []
        lwp_of = {t["id"]: t["lwp"] for t in threads}
        for tid, values in regs.items():
            blob = json.dumps(values, sort_keys=True).encode()
            per_thread.append({"gdb_id": tid, "lwp": lwp_of[tid], "pc": values.get("rip"), "sp": values.get("rsp"),
                               "regs_count": len(values), "regs_sha256": hashlib.sha256(blob).hexdigest()})
        memory = digest_private_writable(self.Pid)
        if not include_regions:
            memory.pop("per_region")
        main_bt = self.command("-stack-list-frames --thread 1 0 12")
        frames = [f.get("func", "??") for f in main_bt.get("stack", [])]
        return {"host_time": time.time(), "frozen_problems": problems, "threads": per_thread,
                "proc": {str(k): v for k, v in proc.items()}, "memory": memory, "main_thread_frames": frames}

    def detach(self):
        self.require_alive()
        if self.State == "running":
            self.pause()
        self.command("-target-detach")
        self.Detached = True
        return {"state": "detached", "pid": self.Pid}

    def terminate(self):
        """Kill only the game process this driver launched, then gdb."""
        pid = self.Pid
        try:
            os.kill(pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        try:
            self.Gdb.stdin.write("-gdb-exit\n")
            self.Gdb.stdin.flush()
        except (BrokenPipeError, OSError):
            pass
        return {"state": "terminated", "pid": pid}


def mi_quote(text):
    return '"' + text.replace('\\', '\\\\').replace('"', '\\"') + '"'


def dispatch(session, method, params):
    if method == "hello":
        return {"driver": "native-linux-gdb-mi", "methods": ["hello", "status", "pause", "resume", "read_registers",
                "read_memory", "observe", "detach", "terminate"], "pid": session.Pid}
    if method == "status":
        return session.status()
    if method == "pause":
        return session.pause()
    if method == "resume":
        return session.resume()
    if method == "read_registers":
        return session.read_registers(params.get("thread"))
    if method == "read_memory":
        return session.read_memory(int(str(params["address"]), 0), int(params["length"]))
    if method == "observe":
        return session.observe(bool(params.get("regions")))
    if method == "detach":
        return session.detach()
    if method == "terminate":
        return session.terminate()
    raise MiError("unknown_method", method)


def serve(arguments):
    env = dict(item.split("=", 1) for item in arguments.env)
    session = GdbSession(arguments.exe, arguments.args, arguments.log, arguments.cwd, env)
    if os.path.exists(arguments.socket):
        os.unlink(arguments.socket)
    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    server.bind(arguments.socket)
    server.listen(4)
    print(json.dumps({"ready": True, "pid": session.Pid, "driver_pid": os.getpid()}), flush=True)
    while True:
        conn, _ = server.accept()
        with conn:
            data = b""
            while not data.endswith(b"\n"):
                chunk = conn.recv(65536)
                if not chunk:
                    break
                data += chunk
            try:
                request = json.loads(data)
                result = {"ok": True, "result": dispatch(session, request["method"], request.get("params", {}))}
            except MiError as error:
                result = {"ok": False, "error": {"kind": error.Kind, "message": str(error)}}
            except Exception as error:  # report, never mask as success
                result = {"ok": False, "error": {"kind": "driver_exception", "message": repr(error)}}
            conn.sendall((json.dumps(result) + "\n").encode())
            if request.get("method") == "terminate":
                server.close()
                os.unlink(arguments.socket)
                return


def call(socket_path, method, params=None, timeout=None):
    client = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    client.settimeout(timeout)
    client.connect(socket_path)
    client.sendall((json.dumps({"method": method, "params": params or {}}) + "\n").encode())
    data = b""
    while not data.endswith(b"\n"):
        chunk = client.recv(1 << 20)
        if not chunk:
            break
        data += chunk
    client.close()
    return json.loads(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="mode", required=True)
    s = sub.add_parser("serve")
    s.add_argument("--socket", required=True)
    s.add_argument("--log", required=True)
    s.add_argument("--cwd", default=os.getcwd())
    s.add_argument("--env", action="append", default=[])
    s.add_argument("exe")
    s.add_argument("args", nargs=argparse.REMAINDER)
    c = sub.add_parser("call")
    c.add_argument("--socket", required=True)
    c.add_argument("method")
    c.add_argument("params", nargs="?", default="{}")
    arguments = parser.parse_args()
    if arguments.mode == "serve":
        if arguments.args and arguments.args[0] == "--":
            arguments.args = arguments.args[1:]
        serve(arguments)
    else:
        print(json.dumps(call(arguments.socket, arguments.method, json.loads(arguments.params)), indent=1))


if __name__ == "__main__":
    main()

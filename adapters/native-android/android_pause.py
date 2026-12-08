"""Android pause/resume driver: NDK lldb-server (gdbserver mode, ptrace) attached to the
Demo Disc process via run-as, driven over adb forward by the stdlib GDB RSP client (rsp.py).

pause  : ^C -> lldb-server stops EVERY thread of the process (SIGSTOP + ptrace) and replies
         with a stop packet only after all threads are stopped.
resume : 'c' (vCont;c) resumes all threads.
observe: qfThreadInfo + per-thread 'g' registers, qMemoryRegionInfo walk, sha256 of every
         rw region read in full through 'm' (unreadable regions are listed, never skipped
         silently).

Device rules baked in: every adb call carries -s <serial>; only the Demo Disc package is
started/stopped; only our own adb forward is removed; never logcat -c / kill-server.
"""
import hashlib
import subprocess
import time

from rsp import Rsp, RspError

ADB = r"C:\Users\Helena\AppData\Local\Android\Sdk\platform-tools\adb.exe"
LLDB_SERVER = r"C:\Users\Helena\AppData\Local\Android\Sdk\ndk\27.0.12077973\toolchains\llvm\prebuilt\windows-x86_64\lib\clang\18\lib\linux\aarch64\lldb-server"
PKG = "com.helengine.android.scaffold"
ACTIVITY = "com.helengine.android.HelengineActivity"
SOCK = "/helworks-pause-gdb"  # abstract socket name (leading slash is part of the name)
DEVICE_TMP = "/data/local/tmp/helworks-pause-lldb-server"
MEMHASH_LOCAL = __import__("os").path.join(__import__("os").path.dirname(__import__("os").path.abspath(__file__)), "memhash.sh")
MEMHASH_DEVICE = "/data/local/tmp/helworks-pause-memhash.sh"


class PauseError(Exception):
    pass


class Adb:
    def __init__(self, serial, dry_run=False, log=None):
        if not serial:
            raise ValueError("serial is mandatory")
        self.serial = serial
        self.dry_run = dry_run
        self.log = log or (lambda s: None)

    def argv(self, *args):
        return [ADB, "-s", self.serial] + list(args)

    def run(self, *args, check=True, timeout=60):
        cmd = self.argv(*args)
        self.log("ADB " + " ".join(cmd[1:]))
        if self.dry_run:
            return ""
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        if check and r.returncode != 0:
            raise PauseError("adb %s failed (%d): %s %s" % (" ".join(args), r.returncode, r.stdout, r.stderr))
        return r.stdout

    def popen(self, *args):
        cmd = self.argv(*args)
        self.log("ADB& " + " ".join(cmd[1:]))
        if self.dry_run:
            return None
        return subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


class AndroidPauseDriver:
    def __init__(self, serial, port=27031, dry_run=False, log=print, trace_path=None):
        self.adb = Adb(serial, dry_run, log)
        self.port = port
        self.dry_run = dry_run
        self.log = log
        self.trace_path = trace_path
        self.server = None
        self.rsp = None
        self.pid = None
        self.state = "detached"
        self.forwarded = False

    # ------------------------------------------------------------ device setup
    def check_debuggable(self):
        out = self.adb.run("shell", "dumpsys", "package", PKG)
        if not self.dry_run and "DEBUGGABLE" not in out:
            raise PauseError("%s is not installed as a DEBUGGABLE package" % PKG)

    def stage_lldb_server(self):
        self.adb.run("push", LLDB_SERVER, DEVICE_TMP, timeout=180)
        self.adb.run("shell", "chmod", "755", DEVICE_TMP)
        self.adb.run("shell", "run-as", PKG, "cp", DEVICE_TMP, "./lldb-server")
        self.adb.run("shell", "run-as", PKG, "chmod", "700", "./lldb-server")
        self.adb.run("push", MEMHASH_LOCAL, MEMHASH_DEVICE)

    def memory_digest_on_device(self):
        """Hash every rw mapping in full on the device (as the app uid, /proc/<pid>/mem of the
        ptrace-stopped process).  Only text crosses wireless adb."""
        out = self.adb.run("shell", "run-as", PKG, "sh", MEMHASH_DEVICE, str(self.pid), timeout=1800)
        if self.dry_run:
            return {"digest": None, "bytes": 0, "regions": [], "unreadable": []}
        if "END" not in out:
            raise PauseError("memhash did not finish: %s" % out[-300:])
        regions, unreadable = [], []
        whole = hashlib.sha256()
        total = 0
        for line in out.splitlines():
            p = line.split(None, 7)
            if not p or p[0] != "R":
                continue
            rng, perms, size, got, h = p[1], p[2], int(p[3]), int(p[4]), p[5]
            path = p[6] if len(p) > 6 else ""
            rec = {"range": rng, "perm": perms, "size": size, "bytes_read": got, "sha256": h, "path": path}
            if got != size or h == "none":
                unreadable.append(rec)
            else:
                total += size
            regions.append(rec)
            whole.update((rng + h + str(got)).encode())
        return {"digest": whole.hexdigest(), "bytes": total, "regions": regions, "unreadable": unreadable,
                "unreadable_bytes": sum(u["size"] - u["bytes_read"] for u in unreadable)}

    def logcat_markers(self):
        """Count this PID's HelengineAndroid lines (frame marker every 120 frames).  Reads the
        buffer with -d; never clears it."""
        out = self.adb.run("logcat", "-d", "--pid=%d" % self.pid, "-s", "HelengineAndroid:I", check=False, timeout=60)
        lines = [l for l in out.splitlines() if "HelengineAndroid" in l]
        frames = [l for l in lines if "Authored runtime update" in l]
        return {"lines": len(lines), "frame_markers": len(frames), "last_frame_marker": frames[-1] if frames else None}

    def launch(self, scene=None):
        # -S: force-stop the Demo Disc first, so a still-running instance is never reused (it would
        # ignore the startup-scene extra and turn a "boot" observation into a mid-game one)
        args = ["shell", "am", "start", "-S", "-W", "-n", "%s/%s" % (PKG, ACTIVITY)]
        if scene:
            args += ["--es", "helengine.startup_scene", scene]
        self.adb.run(*args, timeout=120)
        if self.dry_run:
            self.pid = 0
            return 0
        for _ in range(100):
            out = self.adb.run("shell", "pidof", PKG, check=False).strip()
            if out:
                self.pid = int(out.split()[0])
                return self.pid
            time.sleep(0.1)
        raise PauseError("liveness guard: %s never got a pid" % PKG)

    def attach(self, attempts=100):
        self.server = self.adb.popen("shell", "run-as", PKG, "./lldb-server", "gdbserver",
                                     "unix-abstract-accept://" + SOCK, "--attach", str(self.pid))
        self.adb.run("forward", "tcp:%d" % self.port, "localabstract:" + SOCK)
        self.forwarded = True
        if self.dry_run:
            self.state = "paused"
            return
        last = None
        for _ in range(attempts):
            if self.server.poll() is not None:
                raise PauseError("lldb-server exited: %s" % self.server.stdout.read().decode(errors="replace"))
            try:
                self.rsp = Rsp("127.0.0.1", self.port, timeout=60,
                               log=open(self.trace_path, "ab") if self.trace_path else None)
                self.rsp.handshake()
                stop = self.rsp.send("?")
                if stop[:1] not in (b"T", b"S"):
                    raise PauseError("attach: no stop reply: %r" % stop)
                # ART raises SIGSEGV (implicit null checks), SIGQUIT, real-time signals etc. on its
                # own; without this lldb-server stops the whole process on the first one after
                # 'resume' and the game silently never runs.  Deliver every signal straight to the
                # app except SIGTRAP(5), SIGKILL(9) and SIGSTOP(0x13), which pause relies on.
                passed = ";".join("%x" % s for s in range(1, 65) if s not in (5, 9, 0x13))
                r = self.rsp.send("QPassSignals:" + passed)
                if r != b"OK":
                    raise PauseError("attach: QPassSignals rejected: %r" % r)
                self.state = "paused"  # attach stops all threads
                self.last_stop = stop
                return
            except (OSError, RspError) as e:
                last = e
                if self.rsp:
                    self.rsp.close()
                    self.rsp = None
                time.sleep(0.1)
        raise PauseError("liveness guard: could not attach through forward: %s" % last)

    # ------------------------------------------------------------------ control
    def pause(self):
        if self.state == "paused":
            stop = self.rsp.send("?")
            if stop[:1] not in (b"T", b"S"):
                raise PauseError("pause while paused: stub did not report a stop: %r" % stop)
            return {"ok": True, "already_paused": True, "stop": stop.decode()}
        if self.rsp.pending():
            stop = self.rsp.wait_stop()
            self.state = "paused"
            return {"ok": True, "self_stopped": True, "stop": stop.decode()}
        t0 = time.perf_counter()
        stop = self.rsp.interrupt()
        if stop[:1] in (b"W", b"X"):
            raise PauseError("process exited: %r" % stop)
        self.state = "paused"
        return {"ok": True, "already_paused": False, "stop": stop.decode(), "ack_seconds": round(time.perf_counter() - t0, 4)}

    def resume(self):
        if self.state != "paused":
            return {"ok": False, "error": "not-paused", "detail": "resume rejected: target is %s" % self.state}
        if self.dry_run:
            self.log("RSP vCont;c")
            self.state = "running"
            return {"ok": True}
        self.rsp.cont(b"vCont;c")
        self.state = "running"
        return {"ok": True}

    # -------------------------------------------------------------- observation
    def regions(self):
        out = []
        addr = 0
        while addr < (1 << 64) - 1:
            r = self.rsp.send("qMemoryRegionInfo:%x" % addr).decode()
            if r.startswith("E"):
                break
            kv = dict(p.split(":", 1) for p in r.strip(";").split(";") if ":" in p)
            start, size = int(kv["start"], 16), int(kv["size"], 16)
            if size == 0:
                break
            perms = kv.get("permissions", "")
            name = bytes.fromhex(kv["name"]).decode(errors="replace") if "name" in kv else ""
            if perms:
                out.append({"start": start, "end": start + size, "perm": perms, "name": name})
            addr = start + size
        return out

    def observe_registers(self):
        if self.state != "paused":
            raise PauseError("observe requires a paused target")
        threads = self.rsp.threads()
        regs = {}
        for tid in threads:
            g = self.rsp.regs(tid)
            regs[tid] = {"pc": "%016x" % int.from_bytes(bytes.fromhex(g[32 * 16:33 * 16]), "little"),
                         "sha256": hashlib.sha256(g.encode()).hexdigest(), "nbytes": len(g) // 2}
        rd = hashlib.sha256("".join(k + v["sha256"] for k, v in sorted(regs.items())).encode()).hexdigest()
        return {"threads": regs, "thread_count": len(threads), "registers_digest": rd}

    def observe(self):
        """RSP-only variant (registers + memory over the forward); slow over wireless adb."""
        if self.state != "paused":
            raise PauseError("observe requires a paused target")
        t0 = time.perf_counter()
        threads = self.rsp.threads()
        regs = {}
        for tid in threads:
            g = self.rsp.regs(tid)
            regs[tid] = {"pc": "%016x" % int.from_bytes(bytes.fromhex(g[32 * 16:33 * 16]), "little"),
                         "sha256": hashlib.sha256(g.encode()).hexdigest(), "nbytes": len(g) // 2}
        regions, unreadable = [], []
        total = 0
        whole = hashlib.sha256()
        for m in self.regions():
            if "w" not in m["perm"] or "r" not in m["perm"]:
                continue
            size = m["end"] - m["start"]
            try:
                data = self.rsp.read_mem(m["start"], size, max_chunk=0x10000)
            except RspError as e:
                unreadable.append({"start": hex(m["start"]), "size": size, "name": m["name"], "error": str(e)[:120]})
                continue
            h = hashlib.sha256(data).hexdigest()
            regions.append({"start": hex(m["start"]), "size": size, "perm": m["perm"], "name": m["name"], "sha256": h})
            whole.update(m["start"].to_bytes(8, "little") + bytes.fromhex(h))
            total += size
        rd = hashlib.sha256("".join(k + v["sha256"] for k, v in sorted(regs.items())).encode()).hexdigest()
        return {"host_time": time.time(), "threads": regs, "thread_count": len(threads), "registers_digest": rd,
                "writable_digest": whole.hexdigest(), "writable_bytes": total, "regions": regions,
                "unreadable": unreadable, "unreadable_bytes": sum(u["size"] for u in unreadable),
                "observe_seconds": round(time.perf_counter() - t0, 3)}

    # ------------------------------------------------------------------ cleanup
    def detach_and_stop(self):
        try:
            if self.rsp and not self.dry_run:
                if self.state == "running":
                    self.pause()
                self.rsp.send("D")
        except (OSError, RspError, PauseError):
            pass
        finally:
            if self.rsp:
                self.rsp.close()
        if self.forwarded:
            self.adb.run("forward", "--remove", "tcp:%d" % self.port, check=False)
        self.adb.run("shell", "am", "force-stop", PKG, check=False)  # Demo Disc package only
        if self.server and self.server.poll() is None:
            self.server.kill()

    def cleanup_device(self):
        """Remove only the files this driver staged."""
        self.adb.run("shell", "run-as", PKG, "rm", "-f", "./lldb-server", check=False)
        self.adb.run("shell", "rm", "-f", DEVICE_TMP, MEMHASH_DEVICE, check=False)

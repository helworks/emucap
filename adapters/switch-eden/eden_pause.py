"""Eden (Switch) pause/resume driver over Eden's GDB stub (eden-cli -d <port>).

pause(): sends ^C and requires the stub's stop reply.  resume(): sends 'c'.  observe(): every
guest thread's full register file ('g') plus a sha256 of every guest-writable mapping read
in full through 'm' (and, informationally, every readable non-code mapping).  State is
decided from stub replies and observed state; socket timeouts raise explicit errors.
"""
import hashlib
import re
import time

from rsp import Rsp, RspError

MAP_RE = re.compile(r"0x([0-9a-f]+) - 0x([0-9a-f]+)\s+(\S{3})\s+(\S+)")


class PauseError(Exception):
    pass


class EdenPauseDriver:
    def __init__(self, host="127.0.0.1", port=26543, timeout=60.0, trace_path=None):
        self.rsp = Rsp(host, port, timeout=timeout, log=open(trace_path, "ab") if trace_path else None)
        self.supported = self.rsp.handshake()
        # Eden suspends every thread of the process when a debugger attaches.
        self.last_stop = self.rsp.send("?")
        if self.last_stop[:1] not in (b"T", b"S"):
            raise PauseError("attach: no stop reply: %r" % self.last_stop)
        self.state = "paused"

    # ------------------------------------------------------------------ control
    def pause(self):
        if self.state == "paused":
            stop = self.rsp.send("?")  # verify with the stub, do not trust local state
            if stop[:1] not in (b"T", b"S"):
                raise PauseError("pause while paused: stub did not report a stop: %r" % stop)
            return {"ok": True, "already_paused": True, "stop": stop.decode()}
        if self.rsp.pending():
            stop = self.rsp.wait_stop()  # target stopped by itself (break/exception)
            self.state = "paused"
            self.last_stop = stop
            return {"ok": True, "already_paused": False, "self_stopped": True, "stop": stop.decode()}
        t0 = time.perf_counter()
        stop = self.rsp.interrupt()
        dt = time.perf_counter() - t0
        if stop[:1] in (b"W", b"X"):
            raise PauseError("process exited: %r" % stop)
        self.state = "paused"
        self.last_stop = stop
        return {"ok": True, "already_paused": False, "stop": stop.decode(), "ack_seconds": round(dt, 4)}

    def resume(self):
        if self.state == "running":
            return {"ok": False, "error": "not-paused", "detail": "resume rejected: target is already running"}
        self.rsp.cont()
        self.state = "running"
        return {"ok": True}

    # -------------------------------------------------------------- observation
    def mappings(self):
        text = self.rsp.monitor("get mappings")
        out = []
        for m in MAP_RE.finditer(text):
            start, end, perm, kind = int(m.group(1), 16), int(m.group(2), 16), m.group(3), m.group(4)
            if kind in ("Free", "Inaccessible"):
                continue
            out.append({"start": start, "end": end + 1, "perm": perm, "kind": kind})
        return out

    def observe(self, include_readonly_data=True, keep=None):
        """keep: optional list of (start, size) ranges whose raw bytes are returned (for counters)."""
        if self.state != "paused":
            raise PauseError("observe requires a paused target")
        t0 = time.perf_counter()
        threads = self.rsp.threads()
        regs = {}
        for tid in threads:
            g = self.rsp.regs(tid)
            regs[tid] = {
                "pc": "%016x" % int.from_bytes(bytes.fromhex(g[32 * 16:33 * 16]), "little"),
                "sp": "%016x" % int.from_bytes(bytes.fromhex(g[31 * 16:32 * 16]), "little"),
                "sha256": hashlib.sha256(g.encode()).hexdigest(),
                "nbytes": len(g) // 2,
            }
        maps = self.mappings()
        regions, unreadable, kept = [], [], {}
        total_w = total_ro = 0
        whole_w, whole_ro = hashlib.sha256(), hashlib.sha256()
        for m in maps:
            writable = "w" in m["perm"]
            if not writable and (not include_readonly_data or m["perm"][0] != "r" or m["kind"] == "Code"):
                continue
            size = m["end"] - m["start"]
            try:
                data = self.rsp.read_mem(m["start"], size)
            except RspError as e:
                unreadable.append({"start": hex(m["start"]), "size": size, "kind": m["kind"], "error": str(e)})
                continue
            if len(data) != size:
                unreadable.append({"start": hex(m["start"]), "size": size, "kind": m["kind"], "error": "short read %d" % len(data)})
                continue
            if keep:
                for ks, kn in keep:
                    if m["start"] <= ks and ks + kn <= m["end"]:
                        kept[ks] = data[ks - m["start"]:ks - m["start"] + kn]
            h = hashlib.sha256(data).hexdigest()
            regions.append({"start": hex(m["start"]), "size": size, "perm": m["perm"], "kind": m["kind"], "sha256": h})
            tgt = whole_w if writable else whole_ro
            tgt.update(m["start"].to_bytes(8, "little") + bytes.fromhex(h))
            if writable:
                total_w += size
            else:
                total_ro += size
        stop = self.rsp.send("?").decode()
        reg_digest = hashlib.sha256("".join(k + v["sha256"] for k, v in sorted(regs.items())).encode()).hexdigest()
        return {
            "host_time": time.time(),
            "stop_reply": stop,
            "threads": regs,
            "thread_count": len(threads),
            "registers_digest": reg_digest,
            "writable_digest": whole_w.hexdigest(),
            "writable_bytes": total_w,
            "readonly_data_digest": whole_ro.hexdigest(),
            "readonly_data_bytes": total_ro,
            "regions": regions,
            "unreadable": unreadable,
            "observe_seconds": round(time.perf_counter() - t0, 3),
            "_kept": kept,
        }

    def close(self):
        self.rsp.close()

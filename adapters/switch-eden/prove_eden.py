"""Pause/resume qualification for Eden (Switch) through its GDB stub.

usage: python -I prove_eden.py <nro> <out_dir> [--port 26543] [--cycles boot:0.15,early:1.0,steady:6]
       [--obs 5] [--spacing 2.0]

Launches the portable Eden copy (owned by PID), attaches, then for each cycle: resume, run
<seconds> of host time, pause, take <obs> observations spread across host time, check
pause-when-paused, resume, check resume-when-running.  Every observation records each
thread's PC + full register digest and sha256 of every guest-writable mapping (full ranges).
A cycle passes only if all observations of that cycle are identical.  Progress after resume
is decided by comparing the next cycle's first observation with this cycle's last.
Writes <out_dir>/receipt.json.  Stops only the Eden process it started.
"""
import argparse
import hashlib
import json
import os
import platform
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import eden_launch  # noqa: E402
from eden_pause import EdenPauseDriver, PauseError  # noqa: E402
from rsp import RspError  # noqa: E402


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def summary(o):
    return {
        "host_time": o["host_time"],
        "observe_seconds": o["observe_seconds"],
        "stop_reply": o["stop_reply"],
        "thread_count": o["thread_count"],
        "threads": {t: {"pc": v["pc"], "sp": v["sp"], "regs_sha256": v["sha256"], "reg_bytes": v["nbytes"]} for t, v in o["threads"].items()},
        "registers_digest": o["registers_digest"],
        "writable_digest": o["writable_digest"],
        "writable_bytes": o["writable_bytes"],
        "readonly_data_digest": o["readonly_data_digest"],
        "readonly_data_bytes": o["readonly_data_bytes"],
        "regions": o["regions"],
        "unreadable": o["unreadable"],
    }


def key(o):
    return (o["registers_digest"], o["writable_digest"], tuple(sorted(r["start"] for r in o["regions"])))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("nro")
    ap.add_argument("out_dir")
    ap.add_argument("--port", type=int, default=26543)
    ap.add_argument("--cycles", default="boot:0.15,early:1.0,steady:6")
    ap.add_argument("--obs", type=int, default=5)
    ap.add_argument("--spacing", type=float, default=2.0)
    ap.add_argument("--timeout", type=float, default=120.0, help="host liveness guard per stub reply (explicit error)")
    a = ap.parse_args()
    os.makedirs(a.out_dir, exist_ok=True)
    cycles = [(c.split(":")[0], float(c.split(":")[1])) for c in a.cycles.split(",")]

    receipt = {
        "platform": "switch",
        "mechanism": "Eden GDB stub (eden-cli -d <port>) driven by a stdlib Python GDB RSP client: ^C interrupt -> stop reply = pause; 'c' = resume; qfThreadInfo/Hg/g per-thread registers; 'm' full reads of every rw mapping from 'monitor get mappings'",
        "emulator": {"path": eden_launch.EDEN_CLI, "sha256": sha256_file(eden_launch.EDEN_CLI), "version": "Eden v0.2.0-rc2 (portable copy of C:\\dev\\helworks\\emus\\Eden-Windows-v0.2.0-rc2-amd64-msvc-standard)", "user_dir": os.path.join(eden_launch.EDEN_DIR, "user")},
        "artifact": {"path": a.nro, "sha256": sha256_file(a.nro), "size": os.path.getsize(a.nro)},
        "launch": {"argv": [eden_launch.EDEN_CLI, "-d", str(a.port), a.nro], "window": "SW_SHOWMINNOACTIVE", "port": a.port},
        "host": platform.platform(),
        "started": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "cycles": [],
        "checks": [],
        "errors": [],
    }

    def check(name, ok, detail=None):
        receipt["checks"].append({"check": name, "pass": bool(ok), "detail": detail})
        print(("PASS " if ok else "FAIL ") + name + ("  " + json.dumps(detail)[:300] if detail is not None else ""), flush=True)

    proc = eden_launch.launch(a.nro, a.port, a.out_dir)
    receipt["launch"]["pid"] = proc.pid
    print("eden pid", proc.pid, flush=True)
    prev_last = None
    d = None
    try:
        eden_launch.wait_listening(a.port, proc)
        d = EdenPauseDriver(port=a.port, timeout=a.timeout, trace_path=os.path.join(a.out_dir, "rsp-trace.log"))
        receipt["stub_supported"] = d.supported
        attach = d.observe()
        receipt["attach_observation"] = summary(attach)
        prev_last = attach
        for phase, run_s in cycles:
            cyc = {"phase": phase, "run_seconds": run_s, "observations": []}
            receipt["cycles"].append(cyc)
            r = d.resume()
            cyc["resume"] = r
            check("%s: resume acknowledged" % phase, r["ok"], r)
            rr = d.resume()
            cyc["resume_when_running"] = rr
            check("%s: resume-when-running rejected without hanging" % phase, rr["ok"] is False and rr.get("error") == "not-paused", rr)
            t_run = time.time()
            time.sleep(run_s)  # host time only spaces the phases; results come from observed state
            if proc.poll() is not None:
                raise RuntimeError("eden exited (code %s) while running phase %s" % (proc.returncode, phase))
            p = d.pause()
            cyc["pause"] = p
            cyc["ran_host_seconds"] = round(time.time() - t_run, 3)
            check("%s: pause acknowledged with stop reply" % phase, p["ok"] and p["stop"][:1] in "TS", p)
            obs = []
            for i in range(a.obs):
                if i:
                    time.sleep(a.spacing)
                o = d.observe()
                obs.append(o)
                cyc["observations"].append(summary(o))
                print("  obs %d t=%.2f pcs=%s regs=%s w=%s (%d B) ro=%s (%d B) unreadable=%d took=%.1fs" % (
                    i, o["host_time"], [v["pc"] for v in o["threads"].values()], o["registers_digest"][:12],
                    o["writable_digest"][:12], o["writable_bytes"], o["readonly_data_digest"][:12], o["readonly_data_bytes"],
                    len(o["unreadable"]), o["observe_seconds"]), flush=True)
                if i == 1:
                    pp = d.pause()
                    cyc["pause_when_paused"] = pp
                    check("%s: pause-when-paused reports already paused without hanging" % phase, pp["ok"] and pp.get("already_paused"), pp)
            same_regs = len({o["registers_digest"] for o in obs}) == 1
            same_w = len({o["writable_digest"] for o in obs}) == 1
            same_maps = len({tuple(r["start"] for r in o["regions"]) for o in obs}) == 1
            ro_same = len({o["readonly_data_digest"] for o in obs}) == 1
            span = obs[-1]["host_time"] - obs[0]["host_time"]
            changed = []
            for o2 in obs[1:]:
                a0 = {r["start"]: r["sha256"] for r in obs[0]["regions"]}
                changed.append(sorted({r["start"] for r in o2["regions"] if a0.get(r["start"]) != r["sha256"]} | (set(a0) ^ {r["start"] for r in o2["regions"]})))
            check("%s: %d observations over %.1fs host time identical (all thread registers + every writable mapping)" % (phase, len(obs), span),
                  same_regs and same_w and same_maps,
                  {"registers_identical": same_regs, "writable_memory_identical": same_w, "mapping_set_identical": same_maps,
                   "regions_changed_vs_obs0": changed, "writable_bytes": obs[0]["writable_bytes"],
                   "unreadable": obs[0]["unreadable"]})
            cyc["readonly_data_identical_info"] = ro_same
            if prev_last is not None:
                progressed = key(obs[0]) != key(prev_last)
                check("%s: guest progressed between previous pause and this one (resume works)" % phase, progressed,
                      {"prev_pcs": [v["pc"] for v in prev_last["threads"].values()], "now_pcs": [v["pc"] for v in obs[0]["threads"].values()]})
            prev_last = obs[-1]
        # final: resume and verify progress once more
        d.resume()
        time.sleep(1.0)
        if proc.poll() is None:
            p = d.pause()
            o = d.observe()
            check("final: guest progressed after last resume", key(o) != key(prev_last), {"pcs": [v["pc"] for v in o["threads"].values()]})
            d.resume()
        else:
            receipt["errors"].append("eden exited (code %s) after final resume" % proc.returncode)
    except (RspError, PauseError, RuntimeError, OSError) as e:
        receipt["errors"].append("%s: %s" % (type(e).__name__, e))
        print("ERROR", e, flush=True)
    finally:
        receipt["eden_exit_code_before_stop"] = proc.poll()
        if d:
            d.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait(10)
        receipt["finished"] = time.strftime("%Y-%m-%dT%H:%M:%S%z")
        passed = sum(1 for c in receipt["checks"] if c["pass"])
        receipt["totals"] = {"checks": len(receipt["checks"]), "passed": passed, "failed": len(receipt["checks"]) - passed,
                             "cycles_completed": len(receipt["cycles"]), "errors": len(receipt["errors"])}
        with open(os.path.join(a.out_dir, "receipt.json"), "w") as f:
            json.dump(receipt, f, indent=1)
        print(json.dumps(receipt["totals"]))


if __name__ == "__main__":
    main()

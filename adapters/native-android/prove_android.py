"""Pause/resume qualification for the Android Demo Disc on a physical device.

usage: python -I prove_android.py <apk> <out_dir> --serial 192.168.15.4:36883
         [--port 27031] [--scene <sceneId>] [--obs 5] [--spacing 2] [--dry-run]

Run 1 (normal launch -> splash/loading -> menu): attach right after launch, cycles
  boot:0.5s and menu:10s.  Run 2 (if --scene): relaunch with --es helengine.startup_scene,
  cycle scene:8s.  Each cycle: resume, run, pause (^C), <obs> observations spread over host
  time (every thread's registers via RSP 'g'; full sha256 of every rw mapping computed on the
  device from /proc/<pid>/mem; HelengineAndroid logcat line count for this PID), pause-when-
  paused, resume-when-running.  Progress is decided from state: next pause's registers/memory
  differ and logcat frame markers advanced.  Installs the APK (install -r) on the given serial
  only; stops only the Demo Disc package; removes only its own adb forward.
"""
import argparse
import hashlib
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_pause import AndroidPauseDriver, PauseError, PKG, LLDB_SERVER  # noqa: E402
from rsp import RspError  # noqa: E402


def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("apk")
    ap.add_argument("out_dir")
    ap.add_argument("--serial", required=True)
    ap.add_argument("--port", type=int, default=27031)
    ap.add_argument("--scene", default=None)
    ap.add_argument("--obs", type=int, default=5)
    ap.add_argument("--spacing", type=float, default=2.0)
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    os.makedirs(a.out_dir, exist_ok=True)
    log_lines = []

    def log(s):
        log_lines.append(s)
        print(s, flush=True)

    receipt = {"platform": "android", "mechanism": "NDK r27 lldb-server gdbserver (ptrace) attached via run-as, RSP over adb forward to a unix-abstract socket; ^C interrupt = pause (all threads SIGSTOPped before the stop reply); vCont;c = resume",
               "apk": {"path": a.apk, "sha256": None if a.dry_run else sha256_file(a.apk)},
               "lldb_server": {"path": LLDB_SERVER, "sha256": sha256_file(LLDB_SERVER)},
               "package": PKG, "serial": a.serial, "runs": [], "checks": [], "errors": [], "dry_run": a.dry_run,
               "started": time.strftime("%Y-%m-%dT%H:%M:%S%z")}

    def check(name, ok, detail=None):
        receipt["checks"].append({"check": name, "pass": bool(ok), "detail": detail})
        log(("PASS " if ok else "FAIL ") + name + ("  " + json.dumps(detail)[:300] if detail is not None else ""))

    d = AndroidPauseDriver(a.serial, a.port, a.dry_run, log, os.path.join(a.out_dir, "rsp-trace.log"))
    if not a.dry_run:
        receipt["device"] = {k: d.adb.run("shell", "getprop", k).strip() for k in
                             ("ro.product.model", "ro.build.fingerprint", "ro.product.cpu.abi", "ro.build.version.sdk")}

    def observe():
        o = {"host_time": time.time()}
        if a.dry_run:
            d.adb.run("shell", "run-as", PKG, "sh", "/data/local/tmp/helworks-pause-memhash.sh", "<pid>")
            d.adb.run("logcat", "-d", "--pid=<pid>", "-s", "HelengineAndroid:I")
            return o
        r = d.observe_registers()
        o.update(r)
        o["memory"] = d.memory_digest_on_device()
        o["logcat"] = d.logcat_markers()
        o["key"] = [o["registers_digest"], o["memory"]["digest"], o["logcat"]["lines"]]
        log("  obs t=%.2f threads=%d regs=%s mem=%s (%d B, unreadable %d B) logcat=%d frames=%d" % (
            o["host_time"], o["thread_count"], o["registers_digest"][:12], (o["memory"]["digest"] or "")[:12],
            o["memory"]["bytes"], o["memory"]["unreadable_bytes"], o["logcat"]["lines"], o["logcat"]["frame_markers"]))
        return o

    def run_session(name, cycles, scene=None):
        run = {"name": name, "scene": scene, "cycles": []}
        receipt["runs"].append(run)
        try:
            pid = d.launch(scene)
            run["pid"] = pid
            d.attach()
            prev = observe()
            run["attach_observation"] = prev
            for phase, secs in cycles:
                cyc = {"phase": phase, "run_seconds": secs, "observations": []}
                run["cycles"].append(cyc)
                r = d.resume()
                check("%s/%s: resume acknowledged" % (name, phase), r["ok"], r)
                rr = d.resume()
                check("%s/%s: resume-when-running rejected without hanging" % (name, phase), rr["ok"] is False, rr)
                if not a.dry_run:
                    time.sleep(secs)
                if a.dry_run:
                    log("RSP ^C (interrupt) -> wait for stop reply")
                    d.state = "paused"
                p = {"ok": True, "stop": "T(dry)"} if a.dry_run else d.pause()
                cyc["pause"] = p
                check("%s/%s: pause acknowledged with stop reply" % (name, phase), p["ok"] and p["stop"][:1] in "TS", p)
                obs = []
                for i in range(a.obs):
                    if i and not a.dry_run:
                        time.sleep(a.spacing)
                    obs.append(observe())
                    if i == 1:
                        pp = {"ok": True, "already_paused": True} if a.dry_run else d.pause()
                        check("%s/%s: pause-when-paused reports already paused" % (name, phase), pp["ok"] and pp.get("already_paused"), pp)
                cyc["observations"] = obs
                if a.dry_run:
                    continue
                same = len({json.dumps(o["key"]) for o in obs}) == 1
                check("%s/%s: %d observations over %.1fs identical (registers, all rw memory, logcat)" % (
                    name, phase, len(obs), obs[-1]["host_time"] - obs[0]["host_time"]), same,
                    {"distinct_register_digests": len({o["key"][0] for o in obs}), "distinct_memory_digests": len({o["key"][1] for o in obs}),
                     "logcat_lines": [o["key"][2] for o in obs], "memory_bytes": obs[0]["memory"]["bytes"],
                     "unreadable": obs[0]["memory"]["unreadable"]})
                check("%s/%s: progressed since previous pause" % (name, phase), obs[0]["key"][:2] != prev["key"][:2],
                      {"logcat_lines_prev": prev["key"][2], "logcat_lines_now": obs[0]["key"][2]})
                prev = obs[-1]
            r = d.resume()
            if not a.dry_run:
                time.sleep(2)
                p = d.pause()
                o = observe()
                check("%s/final: progressed after last resume" % name, o["key"][:2] != prev["key"][:2] and o["logcat"]["lines"] >= prev["key"][2], None)
        except (PauseError, RspError, OSError) as e:
            receipt["errors"].append("%s: %s: %s" % (name, type(e).__name__, e))
            log("ERROR %s" % e)
        finally:
            d.detach_and_stop()

    try:
        d.adb.run("install", "-r", a.apk, timeout=600)
        d.check_debuggable()
        d.stage_lldb_server()
        run_session("menu", [("boot", 0.5), ("menu", 10.0)])
        if a.scene:
            run_session("scene", [("scene", 8.0)], a.scene)
    finally:
        d.cleanup_device()
        passed = sum(1 for c in receipt["checks"] if c["pass"])
        receipt["totals"] = {"checks": len(receipt["checks"]), "passed": passed, "failed": len(receipt["checks"]) - passed, "errors": len(receipt["errors"])}
        receipt["finished"] = time.strftime("%Y-%m-%dT%H:%M:%S%z")
        receipt["command_log"] = log_lines
        with open(os.path.join(a.out_dir, "receipt-dry-run.json" if a.dry_run else "receipt.json"), "w") as f:
            json.dump(receipt, f, indent=1, default=str)
        log(json.dumps(receipt["totals"]))


if __name__ == "__main__":
    main()

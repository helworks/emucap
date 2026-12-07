#!/usr/bin/env python3
"""Qualify native_pause.py against a real helengine_linux player and write a receipt.

Launches a private Xvfb, starts the driver (which launches the player under gdb), then runs pause
cycles at distinct phases. Every verdict is decided from observed state; the only time limit is a
host liveness guard that aborts with an explicit error.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import native_pause  # noqa: E402

GUARD_SECONDS = 600.0
FRAME_RE = re.compile(rb"frame_ms frame=(\d+)")


class Guard(Exception):
    pass


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


class Qualifier:
    def __init__(self, arguments):
        self.Args = arguments
        self.Work = arguments.work
        self.Socket = os.path.join(self.Work, "driver.sock")
        self.GameLog = os.path.join(self.Work, "game.log")
        self.Checks = []
        self.Cycles = []

    def call(self, method, params=None):
        return native_pause.call(self.Socket, method, params)

    def check(self, name, passed, detail=None):
        self.Checks.append({"check": name, "pass": bool(passed), "detail": detail})
        print(("PASS " if passed else "FAIL ") + name + ("" if detail is None else " :: " + json.dumps(detail)[:300]),
              flush=True)
        return passed

    def progress(self):
        """Observable progress: log byte size and last frame index printed by the player."""
        with open(self.GameLog, "rb") as handle:
            data = handle.read()
        frames = FRAME_RE.findall(data)
        return {"log_bytes": len(data), "last_frame": int(frames[-1]) if frames else None}

    def wait_until(self, predicate, what):
        start = time.monotonic()
        while True:
            value = predicate()
            if value:
                return value
            if time.monotonic() - start > GUARD_SECONDS:
                raise Guard("host liveness guard expired waiting for " + what)
            time.sleep(0.25)

    def launch(self):
        os.makedirs(self.Work, exist_ok=True)
        read_fd, write_fd = os.pipe()
        self.Xvfb = subprocess.Popen(["Xvfb", "-displayfd", str(write_fd), "-screen", "0", "1280x720x24",
                                      "-nolisten", "tcp"], pass_fds=(write_fd,), stdout=subprocess.DEVNULL,
                                     stderr=open(os.path.join(self.Work, "xvfb.log"), "w"))
        os.close(write_fd)
        self.Display = ":" + os.read(read_fd, 32).decode().strip()
        os.close(read_fd)
        player = self.Args.player
        content = self.Args.content
        env = ["LD_LIBRARY_PATH=%s/lib:/home/helena/dev/helworks/tools/linux-native/usr/lib/x86_64-linux-gnu" % content,
               "VK_DRIVER_FILES=/usr/share/vulkan/icd.d/nvidia_icd.json", "HELENGINE_LINUX_FRAME_TIMINGS=1",
               "DISPLAY=" + self.Display]
        self.LaunchArgs = [player, "--content", content]
        command = [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), "native_pause.py"),
                   "serve", "--socket", self.Socket, "--log", self.GameLog, "--cwd", self.Work]
        for item in env:
            command += ["--env", item]
        command += ["--"] + self.LaunchArgs
        self.Env = env
        self.Driver = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=open(os.path.join(self.Work, "driver.err"), "w"),
                                       text=True)
        ready = json.loads(self.Driver.stdout.readline())
        self.Pid = ready["pid"]
        print("launched pid", self.Pid, "display", self.Display, flush=True)

    def observe(self, label, index):
        reply = self.call("observe", {"regions": True})
        if not reply["ok"]:
            raise Guard("observe failed: %s" % reply["error"])
        result = reply["result"]
        result["progress"] = self.progress()
        with open(os.path.join(self.Work, "obs-%s-%d.json" % (label, index)), "w") as handle:
            json.dump(result, handle)
        regs = hashlib.sha256(json.dumps(sorted((t["lwp"], t["regs_sha256"]) for t in result["threads"])).encode()).hexdigest()
        times = {tid: [p["utime"], p["stime"], p["sched_ns"], p["state"]] for tid, p in result["proc"].items()}
        return {"host_time": result["host_time"], "threads": len(result["threads"]),
                "pcs": {str(t["lwp"]): t["pc"] for t in result["threads"]}, "regs_sha256": regs,
                "proc_times": times, "memory_sha256": result["memory"]["sha256"],
                "memory_bytes": result["memory"]["bytes"], "memory_regions": result["memory"]["regions"],
                "memory_unread_bytes": result["memory"]["unread_bytes"], "progress": result["progress"],
                "frozen_problems": result["frozen_problems"], "main_thread_frames": result["main_thread_frames"]}

    def cycle(self, label, extra_checks=False):
        print("== cycle", label, flush=True)
        before = self.progress()
        reply = self.call("pause")
        record = {"phase": label, "progress_before_pause": before, "pause_reply": reply}
        if not self.check(label + ": pause acknowledged ok", reply["ok"], reply.get("error")):
            self.Cycles.append(record)
            return record
        observations = []
        for index in range(self.Args.observations):
            observations.append(self.observe(label, index))
            if index + 1 < self.Args.observations:
                time.sleep(self.Args.spacing)
        if extra_checks:
            again = self.call("pause")
            self.check(label + ": pause-when-paused returns ok, changed=false, verified frozen",
                       again["ok"] and again["result"]["changed"] is False and again["result"]["state"] == "frozen",
                       again)
            observations.append(self.observe(label, len(observations)))
            record["pause_when_paused"] = again
        record["observations"] = observations
        first = observations[0]
        record["thread_count"] = first["threads"]
        record["memory_bytes"] = first["memory_bytes"]
        record["memory_unread_bytes"] = first["memory_unread_bytes"]
        record["host_span_seconds"] = observations[-1]["host_time"] - first["host_time"]
        self.check(label + ": >=5 observations over host time", len(observations) >= 5 and record["host_span_seconds"] > 5,
                   {"count": len(observations), "span_s": round(record["host_span_seconds"], 2)})
        self.check(label + ": every observation verified frozen (gdb all stopped, /proc all 't', tid sets equal)",
                   all(not o["frozen_problems"] for o in observations))
        self.check(label + ": all-thread PCs+registers identical", all(o["pcs"] == first["pcs"] and o["regs_sha256"] == first["regs_sha256"] for o in observations))
        self.check(label + ": per-thread utime/stime/sched_ns identical", all(o["proc_times"] == first["proc_times"] for o in observations))
        self.check(label + ": full private-writable memory digest identical",
                   all(o["memory_sha256"] == first["memory_sha256"] for o in observations),
                   {"bytes": first["memory_bytes"], "regions": first["memory_regions"], "unread_guard_bytes": first["memory_unread_bytes"]})
        self.check(label + ": progress counter frozen (log bytes + last frame)", all(o["progress"] == first["progress"] for o in observations), first["progress"])
        reply = self.call("read_memory", {"address": first["pcs"][str(self.Pid)], "length": 16})
        self.check(label + ": read_memory at main-thread PC", reply["ok"] and len(reply["result"]["hex"]) == 32, reply.get("result", reply.get("error")))
        paused_sched = {tid: v[2] for tid, v in first["proc_times"].items()}
        reply = self.call("resume")
        record["resume_reply"] = reply
        self.check(label + ": resume acknowledged ok", reply["ok"], reply.get("error"))
        if extra_checks:
            again = self.call("resume")
            self.check(label + ": resume-when-running returns explicit not_paused error (no hang, no false ok)",
                       (not again["ok"]) and again["error"]["kind"] == "not_paused", again)
            record["resume_when_running"] = again
        # progress resumed: main thread consumes CPU again, and (once frames exist) the frame counter advances
        def advanced():
            proc = native_pause.proc_thread_states(self.Pid)
            main = proc.get(self.Pid)
            now = self.progress()
            cpu = main and main["sched_ns"] > paused_sched[str(self.Pid)]
            if first["progress"]["last_frame"] is None:
                moved = now["log_bytes"] > first["progress"]["log_bytes"] or cpu
            else:
                moved = now["last_frame"] is not None and now["last_frame"] > first["progress"]["last_frame"]
            return {"progress": now, "main_sched_ns": main["sched_ns"] if main else None} if (cpu and moved) else None
        after = self.wait_until(advanced, label + " progress after resume")
        record["progress_after_resume"] = after
        self.check(label + ": progress resumes after resume", True, after)
        self.Cycles.append(record)
        return record

    def run(self):
        self.launch()
        # Cycle 1: boot -- paused right after launch, before the player creates its worker threads, so
        # every later thread is created after a pause/resume and must still be captured by later pauses.
        boot = self.cycle("boot-loading", extra_checks=True)
        if "observations" not in boot:
            raise Guard("boot pause failed; aborting qualification")
        self.check("boot-loading: paused before first frame (phase evidence)",
                   boot.get("progress_before_pause", {}).get("last_frame") is None and
                   boot["observations"][0]["progress"]["last_frame"] is None,
                   boot["observations"][0]["main_thread_frames"][:8])
        # Cycle 2: in scene, early frames.
        self.wait_until(lambda: (self.progress()["last_frame"] or 0) >= 20, "frame 20")
        early = self.cycle("in-scene-early")
        # Cycle 3: in scene, later; also exercises the second idempotency pair.
        target = self.progress()["last_frame"] + 150
        self.wait_until(lambda: (self.progress()["last_frame"] or 0) >= target, "frame +150")
        late = self.cycle("in-scene-late", extra_checks=True)
        tids_boot = set(boot["observations"][0]["pcs"])
        tids_late = set(late["observations"][0]["pcs"])
        self.check("threads created after launch are inside the frozen set (gdb tid set == /proc tid set at every late observation)",
                   all(not o["frozen_problems"] for o in late["observations"]), {"boot_tids": len(tids_boot), "late_tids": len(tids_late),
                          "created_after_boot_pause": len(tids_late - tids_boot)})
        # Detach: the process must keep running normally, untraced.
        frame_before = self.progress()["last_frame"]
        reply = self.call("detach")
        self.check("detach acknowledged", reply["ok"], reply.get("result", reply.get("error")))
        def free():
            with open("/proc/%d/status" % self.Pid) as handle:
                tracer = [l for l in handle if l.startswith("TracerPid:")][0].split()[1]
            states = {s["state"] for s in native_pause.proc_thread_states(self.Pid).values()}
            last = self.progress()["last_frame"]
            return {"tracer_pid": tracer, "states": sorted(states), "last_frame": last} \
                if tracer == "0" and 't' not in states and last >= frame_before + 60 else None
        after = self.wait_until(free, "progress after detach")
        self.check("after detach: untraced, no thread in ptrace stop, frames keep advancing (+60)", True, after)
        exe = self.Args.player
        receipt = {
            "platform": "linux-native", "host": os.uname().nodename, "kernel": os.uname().release,
            "mechanism": "gdb/MI all-stop (gdb %s) launched as the player's parent; -exec-interrupt + *stopped ack, "
                         "verified by -thread-info and /proc/<pid>/task/*/stat state 't' with equal tid sets" %
                         subprocess.run(["gdb", "--version"], capture_output=True, text=True).stdout.splitlines()[0],
            "subject": self.Args.subject,
            "executable": exe, "executable_sha256": sha256_file(exe),
            "launch": {"argv": self.LaunchArgs, "env": self.Env, "display": self.Display + " (private Xvfb 1280x720x24)",
                       "pid": self.Pid},
            "observations_per_cycle": self.Args.observations, "observation_spacing_seconds": self.Args.spacing,
            "cycles": self.Cycles, "checks": self.Checks,
            "totals": {"passed": sum(c["pass"] for c in self.Checks), "total": len(self.Checks)},
        }
        with open(self.Args.receipt, "w") as handle:
            json.dump(receipt, handle, indent=1)
        print("TOTAL %d/%d" % (receipt["totals"]["passed"], receipt["totals"]["total"]), flush=True)

    def cleanup(self):
        try:
            print("terminate:", self.call("terminate"), flush=True)
        except Exception as error:  # report cleanup problems explicitly
            print("terminate failed:", repr(error), flush=True)
        for proc in (getattr(self, "Driver", None), getattr(self, "Xvfb", None)):
            if proc and proc.poll() is None:
                proc.terminate()
                proc.wait()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--player", required=True)
    parser.add_argument("--content", required=True)
    parser.add_argument("--subject", required=True)
    parser.add_argument("--work", required=True)
    parser.add_argument("--receipt", required=True)
    parser.add_argument("--observations", type=int, default=5)
    parser.add_argument("--spacing", type=float, default=2.0)
    arguments = parser.parse_args()
    qualifier = Qualifier(arguments)
    try:
        qualifier.run()
    except Guard as error:
        qualifier.check("host liveness guard", False, str(error))
        with open(arguments.receipt + ".partial.json", "w") as handle:
            json.dump({"error": str(error), "checks": qualifier.Checks, "cycles": qualifier.Cycles}, handle, indent=1)
        sys.exit(2)
    finally:
        qualifier.cleanup()


if __name__ == "__main__":
    main()

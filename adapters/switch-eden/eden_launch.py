"""Launch the portable Eden copy with its GDB stub (eden-cli -d <port>).

The copy lives in C:\\temp\\helworks-pause\\switch\\eden with a 'user' folder next to the exe
(portable mode), so Helena's %APPDATA%\\eden settings and saves are never read or written.
"""
import os
import subprocess
import time

EDEN_DIR = r"C:\temp\helworks-pause\switch\eden"
EDEN_CLI = os.path.join(EDEN_DIR, "eden-cli.exe")


def launch(nro, port, log_dir):
    out = open(os.path.join(log_dir, "eden-stdout.log"), "wb")
    err = open(os.path.join(log_dir, "eden-stderr.log"), "wb")
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7  # SW_SHOWMINNOACTIVE: do not steal focus
    return subprocess.Popen([EDEN_CLI, "-d", str(port), nro], cwd=EDEN_DIR, stdout=out, stderr=err, startupinfo=si)


def wait_listening(port, proc, attempts=120):
    """Poll netstat until the stub listens (Eden accepts one peer, so never probe-connect)."""
    for _ in range(attempts):
        if proc.poll() is not None:
            raise RuntimeError("eden-cli exited with %s before its GDB stub listened" % proc.returncode)
        out = subprocess.run(["netstat", "-ano", "-p", "TCP"], capture_output=True, text=True).stdout
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 5 and parts[1].endswith(":%d" % port) and parts[3] == "LISTENING" and parts[4] == str(proc.pid):
                return
        time.sleep(0.5)
    raise RuntimeError("liveness guard: GDB stub on port %d never listened" % port)

# native-android pause driver (lldb-server over adb)

Pause/resume for the Android Demo Disc on a physical device through the NDK's `lldb-server`
in gdbserver mode (ptrace), attached via `run-as` to the debuggable Demo Disc package and
driven by a stdlib Python GDB RSP client over an `adb forward` to a unix-abstract socket.
No engine changes.

- `pause`: RSP `^C` -> lldb-server SIGSTOPs the process, waits until every thread is
  ptrace-stopped, then sends the stop reply. `pause` while paused re-queries `?` and reports
  `already_paused`.
- `resume`: `vCont;c` (all threads). `resume` while running is rejected (`not-paused`) without
  touching the target.
- observation: every thread's full register file (`qfThreadInfo` + `Hg`/`g`), a sha256 of every
  `rw` mapping hashed in full on the device from `/proc/<pid>/mem` (run as the app uid by
  `memhash.sh`; regions that cannot be read are listed with bytes read), and the count of this
  PID's `HelengineAndroid` logcat lines (the host logs `Authored runtime update` every 120
  frames = progress counter). `logcat -d` only; the buffer is never cleared.

Files: `rsp.py` (RSP client), `android_pause.py` (driver), `memhash.sh` (on-device hasher),
`prove_android.py` (qualification, writes `receipt.json`).

```
python -I prove_android.py <debug-apk> <out_dir> --serial 192.168.15.4:36883 --scene <sceneId>
python -I prove_android.py <apk> <out_dir> --serial <serial> --dry-run   # prints the adb plan only
```

Requirements: debuggable APK (`com.helengine.android.scaffold`, debug build profile), NDK r27
`lldb-server` (aarch64). Every adb call uses `-s <serial>`; only the Demo Disc package is
started/stopped; only the driver's own forward (`tcp:27031`) is removed; staged files
(`/data/local/tmp/helworks-pause-*`, app-private `./lldb-server`) are deleted at the end.

What a ptrace stop does NOT freeze: the kernel and wall/monotonic clocks (the engine computes
frame `elapsed` from `steady_clock`, so the first frame after resume sees the whole pause),
SurfaceFlinger (keeps showing the last frame), audioserver/AAudio HAL (the stream underruns),
GPU work already submitted (may still complete and write to GPU-shared mappings - the memory
digest would show it). Status: NOT YET RUN on a device (see receipt).

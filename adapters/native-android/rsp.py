"""Minimal GDB Remote Serial Protocol client (stdlib only).

Used by the Switch/Eden pause driver and by the Android lldb-server (gdbserver mode) driver.
Every wait is bounded by an explicit socket timeout; a timeout raises RspTimeout and never
counts as success.
"""
import socket


class RspError(Exception):
    pass


class RspTimeout(RspError):
    pass


class Rsp:
    def __init__(self, host, port, timeout=30.0, log=None):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.buf = b""
        self.noack = False
        self.log = log
        self.packet_size = 0x1000
        self.supported = ""

    def _trace(self, prefix, data):
        if self.log:
            self.log.write(prefix + data[:200] + b"\n")
            self.log.flush()

    # ---------- framing ----------
    @staticmethod
    def _frame(payload: bytes) -> bytes:
        return b"$" + payload + b"#" + ("%02x" % (sum(payload) & 0xFF)).encode()

    def _recv_more(self):
        try:
            data = self.sock.recv(1 << 20)
        except socket.timeout as e:
            raise RspTimeout("liveness guard: no data from stub within socket timeout") from e
        if not data:
            raise RspError("stub closed the connection")
        self._trace(b"<< ", data)
        self.buf += data

    def _read_packet(self) -> bytes:
        while True:
            i = self.buf.find(b"$")
            if i < 0:
                self.buf = b""
                self._recv_more()
                continue
            self.buf = self.buf[i:]
            j = self.buf.find(b"#")
            if j < 0 or len(self.buf) < j + 3:
                self._recv_more()
                continue
            payload = self.buf[1:j]
            csum = self.buf[j + 1:j + 3]
            self.buf = self.buf[j + 3:]
            if int(csum, 16) != (sum(payload) & 0xFF):
                if not self.noack:
                    self.sock.sendall(b"-")
                continue
            if not self.noack:
                self.sock.sendall(b"+")
            return self._unescape(payload)

    @staticmethod
    def _unescape(p: bytes) -> bytes:
        if b"}" not in p and b"*" not in p:
            return p
        out = bytearray()
        i = 0
        while i < len(p):
            c = p[i]
            if c == 0x7D:
                out.append(p[i + 1] ^ 0x20)
                i += 2
            elif c == 0x2A and out:  # run-length encoding
                out += bytes([out[-1]]) * (p[i + 1] - 29)
                i += 2
            else:
                out.append(c)
                i += 1
        return bytes(out)

    def send(self, payload, expect_reply=True):
        if isinstance(payload, str):
            payload = payload.encode()
        self._trace(b">> ", payload)
        self.sock.sendall(self._frame(payload))
        if not expect_reply:
            return None
        return self._read_packet()

    def pending(self, wait=0.0):
        """Return True if the stub has sent unsolicited bytes (e.g. an async stop reply)."""
        if b"$" in self.buf:
            return True
        self.sock.settimeout(wait if wait > 0 else 0.0001)
        try:
            data = self.sock.recv(1 << 20)
            if data:
                self._trace(b"<< ", data)
                self.buf += data
        except (socket.timeout, BlockingIOError):
            pass
        finally:
            self.sock.settimeout(self._timeout)
        return b"$" in self.buf

    # ---------- session ----------
    def handshake(self):
        self._timeout = self.sock.gettimeout()
        sup = self.send("qSupported:multiprocess+;swbreak+;hwbreak+;xmlRegisters=aarch64;vContSupported+")
        self.supported = sup.decode(errors="replace")
        for item in self.supported.split(";"):
            if item.startswith("PacketSize="):
                self.packet_size = int(item.split("=")[1], 16)
        if "QStartNoAckMode+" in self.supported and self.send("QStartNoAckMode") == b"OK":
            self.noack = True
        return self.supported

    def interrupt(self):
        """Send ^C and wait for the stop reply. Returns the stop packet."""
        self._trace(b">> ", b"^C")
        self.sock.sendall(b"\x03")
        return self.wait_stop()

    def wait_stop(self):
        while True:
            r = self._read_packet()
            if r[:1] in (b"T", b"S", b"W", b"X"):
                return r
            if r[:1] == b"O":
                continue
            raise RspError("unexpected packet while waiting for stop: %r" % r[:80])

    def cont(self, packet=b"c"):
        self._trace(b">> ", packet)
        self.sock.sendall(self._frame(packet))
        if not self.noack:
            while b"+" not in self.buf:
                self._recv_more()
            k = self.buf.find(b"+")
            self.buf = self.buf[k + 1:]

    def threads(self):
        out = []
        r = self.send("qfThreadInfo")
        while r.startswith(b"m"):
            out += [t for t in r[1:].decode().split(",") if t]
            r = self.send("qsThreadInfo")
        return out

    def regs(self, tid):
        r = self.send("Hg" + tid)
        if r != b"OK":
            raise RspError("Hg%s -> %r" % (tid, r))
        g = self.send("g")
        if len(g) == 3 and g.startswith(b"E"):
            raise RspError("g for %s -> %r" % (tid, g))
        return g.decode()

    def read_mem(self, addr, length, max_chunk=0x8000):
        """Read memory fully; raises RspError on an error reply."""
        chunk = min(max(0x100, (self.packet_size - 16) // 2), max_chunk)
        out = bytearray()
        a = addr
        end = addr + length
        while a < end:
            n = min(chunk, end - a)
            r = self.send("m%x,%x" % (a, n))
            if (len(r) == 3 and r.startswith(b"E")) or len(r) == 0:
                raise RspError("m%x,%x -> %r" % (a, n, r))
            out += bytes.fromhex(r.decode())
            a += len(r) // 2
        return bytes(out)

    def monitor(self, cmd):
        r = self.send("qRcmd," + cmd.encode().hex())
        text = ""
        while r.startswith(b"O") and r != b"OK":
            text += bytes.fromhex(r[1:].decode()).decode(errors="replace")
            r = self._read_packet()
        if r != b"OK" and not (len(r) == 3 and r.startswith(b"E")):
            try:
                text += bytes.fromhex(r.decode()).decode(errors="replace")
            except ValueError:
                text += r.decode(errors="replace")
        return text

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass

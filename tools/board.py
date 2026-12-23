#!/usr/bin/env python3
"""Talk to the board over the USB Ethernet link (usb-mode device; tools/usbnet-up.sh on the PC).

  board.py run 'COMMAND'            run a shell command, print its output and exit with its status
  board.py push LOCAL REMOTE        copy a file to the board (nc), check md5
  board.py pull REMOTE LOCAL        copy a file from the board (nc), check md5
  board.py shell                    interactive shell (telnet)

Board address: $BOARD or 192.168.7.2. Uses the board's telnetd (port 23) and BusyBox nc; no ssh needed.
"""
import hashlib
import os
import random
import socket
import subprocess
import sys
import time

HOST = os.environ.get("BOARD", "192.168.7.2")
TELNET_PORT = int(os.environ.get("BOARD_TELNET_PORT", "23"))
IAC, DONT, DO, WONT, WILL, SB, SE = 255, 254, 253, 252, 251, 250, 240


class Telnet:
    """Minimal telnet client: refuses every option, so the shell talks plain text."""

    def __init__(self, host, port=23, timeout=10):
        self.s = socket.create_connection((host, port), timeout=timeout)
        self.buf = b""

    def _recv(self):
        data = self.s.recv(65536)
        if not data:
            raise EOFError("connection closed")
        out, i = bytearray(), 0
        while i < len(data):
            b = data[i]
            if b == IAC and i + 1 < len(data):
                cmd = data[i + 1]
                if cmd in (DO, DONT, WILL, WONT) and i + 2 < len(data):
                    opt = data[i + 2]
                    self.s.sendall(bytes([IAC, WONT if cmd in (DO, DONT) else DONT, opt]))
                    i += 3
                    continue
                if cmd == SB:
                    j = data.find(bytes([IAC, SE]), i)
                    i = len(data) if j < 0 else j + 2
                    continue
                i += 2
                continue
            out.append(b)
            i += 1
        return bytes(out)

    def read_until(self, marker, timeout=30):
        end = time.time() + timeout
        while marker not in self.buf:
            if time.time() > end:
                raise TimeoutError("no reply from the board; last output: %r" % self.buf[-300:])
            self.s.settimeout(max(0.1, end - time.time()))
            try:
                self.buf += self._recv()
            except socket.timeout:
                pass
        i = self.buf.index(marker) + len(marker)
        out, self.buf = self.buf[:i], self.buf[i:]
        return out

    def send(self, line):
        self.s.sendall(line.encode() + b"\n")


def q(tag):
    """The shell command that prints tag, written so the echoed command line never contains tag itself."""
    return "echo '%s''%s'" % (tag[:3], tag[3:])


def connect():
    """Telnet to the board; if it doesn't answer (e.g. after a reboot the PC end of the USB link has no address),
    run tools/usbnet-up.sh once and try again."""
    try:
        return Telnet(HOST, TELNET_PORT, timeout=3)
    except OSError:
        if HOST != "192.168.7.2":
            raise
        up = os.path.join(os.path.dirname(os.path.abspath(__file__)), "usbnet-up.sh")
        subprocess.run(["sh", up], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)
        return Telnet(HOST, TELNET_PORT)


def session():
    t = connect()
    tag = "__B%06d__" % random.randrange(10 ** 6)
    t.send("stty -echo 2>/dev/null; PS1=''; " + q(tag))
    t.read_until((tag + "\r\n").encode(), timeout=10)
    return t


def run(cmd, timeout=600):
    t = session()
    tag = "__E%06d__" % random.randrange(10 ** 6)
    t.send("( %s ) 2>&1; __s=$?; echo; %s \" $__s\"" % (cmd, q(tag)))
    out = t.read_until(tag.encode(), timeout=timeout)
    status = t.read_until(b"\n", timeout=10)
    text = out[: -len(tag)].decode(errors="replace").replace("\r\n", "\n")
    if text.endswith("\n\n"):
        text = text[:-1]
    return text, int(status.strip() or 1)


def md5_local(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def md5_remote(path):
    out, st = run("md5sum '%s'" % path)
    return out.split()[0] if st == 0 and out.split() else None


def push(local, remote):
    port = random.randrange(20000, 30000)
    size = os.path.getsize(local)
    t = session()
    t.send("nc -l -p %d < /dev/null > '%s.part' && mv '%s.part' '%s' && sync; %s" % (port, remote, remote, remote, q("__PUSHED__")))
    time.sleep(0.5)
    t0 = time.time()
    with socket.create_connection((HOST, port), timeout=10) as s, open(local, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            s.sendall(chunk)
        s.shutdown(socket.SHUT_WR)
    t.read_until(b"__PUSHED__", timeout=120)
    dt = time.time() - t0
    want, got = md5_local(local), md5_remote(remote)
    ok = want == got
    print("%s: %s %d bytes in %.1f s (%.0f KB/s), md5 %s" % ("OK" if ok else "FAIL", remote, size, dt,
                                                           size / 1024 / max(dt, 0.001), got))
    return 0 if ok else 1


def pull(remote, local):
    port = random.randrange(20000, 30000)
    t = session()
    t.send("nc -l -p %d < '%s'; %s" % (port, remote, q("__PULLED__")))
    time.sleep(0.5)
    with socket.create_connection((HOST, port), timeout=10) as s, open(local, "wb") as f:
        while True:
            data = s.recv(1 << 16)
            if not data:
                break
            f.write(data)
    t.read_until(b"__PULLED__", timeout=60)
    want, got = md5_remote(remote), md5_local(local)
    print("%s: %s (md5 %s)" % ("OK" if want == got else "FAIL", local, got))
    return 0 if want == got else 1


def main():
    a = sys.argv[1:]
    if len(a) == 2 and a[0] == "run":
        out, st = run(a[1])
        sys.stdout.write(out)
        return st
    if len(a) == 3 and a[0] == "push":
        return push(a[1], a[2])
    if len(a) == 3 and a[0] == "pull":
        return pull(a[1], a[2])
    if a == ["shell"]:
        return subprocess.call(["telnet", HOST]) if shutil_which("telnet") else print("no telnet client; use run")
    print(__doc__)
    return 2


def shutil_which(name):
    import shutil
    return shutil.which(name)


if __name__ == "__main__":
    sys.exit(main() or 0)

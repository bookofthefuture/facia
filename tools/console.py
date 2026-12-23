#!/usr/bin/env python3
"""Serial console helper for the F900CAN UART0 (CH340 passed through to WSL).

  console.py daemon [--port /dev/ttyUSB0]   hold the port; log everything to build/console.log;
                                            take input from the FIFO build/console.in
  console.py send "command" [--wait S]      send a line, print the output that arrives within S seconds
  console.py spam [--seconds N]             send a space every 50 ms (to catch U-Boot's countdown)
  console.py tail [--lines N]               show the end of the log
  console.py upload LOCAL REMOTE            copy a file to the board's Linux shell as base64
                                            (needs BusyBox base64 + md5sum), then verify by MD5

Only the daemon touches the serial port, so output is captured even between commands
(e.g. a full boot log after a power-cycle).
"""
import argparse
import os
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOG = os.path.join(ROOT, "build", "console.log")
FIFO = os.path.join(ROOT, "build", "console.in")


def daemon(port, baud=115200):
    import serial
    ser = serial.Serial(port, baud, timeout=0.1)
    if not os.path.exists(FIFO):
        os.mkfifo(FIFO)
    log = open(LOG, "ab", buffering=0)

    def reader():
        while True:
            data = ser.read(4096)
            if data:
                log.write(data)

    threading.Thread(target=reader, daemon=True).start()
    while True:
        with open(FIFO, "rb") as f:  # blocks until a writer opens it
            for chunk in iter(lambda: f.read(1), b""):
                if chunk == b"\x00":  # spam marker from `spam`: one space
                    ser.write(b" ")
                else:
                    ser.write(chunk)


def write_fifo(data):
    with open(FIFO, "wb") as f:
        f.write(data)


def send(cmd, wait):
    start = os.path.getsize(LOG)
    write_fifo(cmd.encode() + b"\r")
    time.sleep(wait)
    with open(LOG, "rb") as f:
        f.seek(start)
        sys.stdout.write(f.read().decode(errors="replace").replace("\r", ""))


def spam(seconds):
    with open(FIFO, "wb", buffering=0) as f:
        end = time.time() + seconds
        while time.time() < end:
            f.write(b"\x00")
            time.sleep(0.05)


def upload(local, remote):
    import base64
    import hashlib
    data = open(local, "rb").read()
    want = hashlib.md5(data).hexdigest()
    enc = base64.encodebytes(data)  # 76-char lines
    tmp = remote + ".part"
    send(f"stty -echo; base64 -d > {tmp}; stty echo", 1)
    total = len(enc)
    with open(FIFO, "wb") as f:
        for i in range(0, total, 7600):
            f.write(enc[i:i + 7600])
            f.flush()
            if i % (7600 * 40) == 0:
                print(f"  {100 * i // total}%", flush=True)
        f.write(b"\x04")  # end of input for base64 -d (sent at the start of a line)
    time.sleep(12)  # pipe + serial buffers can still hold ~6 s of data at 115200 (less when faster)
    start = os.path.getsize(LOG)
    write_fifo(f"sync; md5sum {tmp}\r".encode())
    time.sleep(5)
    with open(LOG, "rb") as f:
        f.seek(start)
        out = f.read().decode(errors="replace")
    if want in out:
        send(f"mv {tmp} {remote}; sync; ls -l {remote}", 3)
        print(f"OK: {remote} matches {want}")
    else:
        print(f"MD5 MISMATCH (want {want}); board said:\n{out}")
        sys.exit(1)


def tail(lines):
    with open(LOG, "rb") as f:
        data = f.read().decode(errors="replace").replace("\r", "")
    print("\n".join(data.splitlines()[-lines:]))


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("daemon"); d.add_argument("--port", default="/dev/ttyUSB0"); d.add_argument("--baud", type=int, default=115200)
    s = sub.add_parser("send"); s.add_argument("line"); s.add_argument("--wait", type=float, default=2)
    p = sub.add_parser("spam"); p.add_argument("--seconds", type=float, default=15)
    t = sub.add_parser("tail"); t.add_argument("--lines", type=int, default=40)
    u = sub.add_parser("upload"); u.add_argument("local"); u.add_argument("remote")
    a = ap.parse_args()
    if a.cmd == "daemon":
        daemon(a.port, a.baud)
    elif a.cmd == "send":
        send(a.line, a.wait)
    elif a.cmd == "spam":
        spam(a.seconds)
    elif a.cmd == "upload":
        upload(a.local, a.remote)
    else:
        tail(a.lines)


if __name__ == "__main__":
    main()

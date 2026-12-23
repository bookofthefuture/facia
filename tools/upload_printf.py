#!/usr/bin/env python3
"""Upload a small file to a board shell that has no base64 (the stock F900CAN rootfs), with the console.py
daemon running.

  upload_printf.py LOCAL REMOTE

Terminal echo is turned off and a shell `read -r` loop turns lines of octal escapes back into bytes with
`echo -ne` (BusyBox printf stops at NUL bytes). Typing the escapes at the interactive prompt instead loses
characters, because the line editor can't keep up. Check the md5 it prints against the board's md5sum.
"""
import hashlib
import sys
import time

local, remote = sys.argv[1], sys.argv[2]
data = open(local, "rb").read()
FIFO = "build/console.in"


def send(text):
    with open(FIFO, "w") as f:
        f.write(text)


send("stty -echo; while read -r l; do [ \"$l\" = END ] && break; echo -ne \"$l\"; done > %s.part; stty echo\n"
     % remote)
time.sleep(1)
for i in range(0, len(data), 64):
    send("".join("\\0%03o" % b for b in data[i:i + 64]) + "\n")
    time.sleep(0.05)
send("END\n")
time.sleep(2)
send("mv %s.part %s; ls -l %s; md5sum %s\n" % (remote, remote, remote, remote))
print("sent %d bytes; expect md5 %s" % (len(data), hashlib.md5(data).hexdigest()))

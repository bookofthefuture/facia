# stand-in for facia-aa's music input: consumes 48 kHz stereo s16 at real-time pace, logs connections.
# touching ./kick closes the current connection (as facia-aa does to pause facia-music).
import socket, os, sys, time
P, OUT = sys.argv[1], sys.argv[2]
try: os.unlink(P)
except: pass
s = socket.socket(socket.AF_UNIX); s.bind(P); s.listen(1)
o = open(OUT, "wb")
while True:
    c, _ = s.accept(); print(time.strftime("%T"), "connected", flush=True)
    t0 = time.time(); got = 0
    while True:
        if os.path.exists("kick"):
            os.unlink("kick"); print(time.strftime("%T"), "kicked", flush=True); break
        due = (time.time() - t0) * 192000 - got
        if due < 19200: time.sleep(0.01); continue   # keep ~0.1 s ahead like facia-aa
        b = c.recv(int(min(due, 65536)))
        if not b: break
        o.write(b); o.flush(); got += len(b)
    c.close(); print(time.strftime("%T"), "closed after %.2f s of audio" % (got / 192000), flush=True)

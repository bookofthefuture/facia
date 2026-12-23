import socket, sys
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); f = s.makefile("rw")
for cmd in sys.argv[2:]:
    f.write(cmd + "\n"); f.flush()
    while True:
        l = f.readline().rstrip("\n")
        print(cmd, "=>", l.replace("\t", " | "))
        if l == "OK" or l.startswith("ERR") or not l: break

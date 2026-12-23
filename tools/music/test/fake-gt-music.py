import socket, os, sys, threading
P = sys.argv[1]
albums = [(0,"Kind of Blue","Miles Davis",5,1),(1,"Blue Train","John Coltrane",5,0),(2,"OK Computer","Radiohead",12,1),
          (3,"In Rainbows","Radiohead",10,0),(4,"Now That's What I Call Driving","Various artists",22,0)]
if os.environ.get("FAKE_BIG"):	# a big library for the A-Z jump: 430 albums, some letters empty
    import random
    random.seed(1)
    names = ["10cc", "2Pac", "Abba", "The Beatles", "Bowie", "The Cure", "Daft Punk", "Elbow", "Fleetwood Mac",
             "Gorillaz", "Hot Chip", "Iron Maiden", "Johnny Cash", "Kraftwerk", "Leftfield", "Massive Attack",
             "Mighty Dub Katz", "New Order", "Orbital", "Portishead", "Radiohead", "The Smiths", "Talking Heads",
             "Underworld", "Van Morrison", "Wire", "Yello", "Zero 7"]
    artists = sorted([n + (" %d" % i if i else "") for n in names for i in range(15)],
                     key=lambda a: (a[4:] if a.lower().startswith("the ") else a).lower())
    albums = [(i, "Album %d" % (i + 1), a, 10, 0) for i, a in enumerate(artists[:430])]
os.makedirs("art", exist_ok=True)
with open("art/art-1-240.bgra","wb") as f:
    for y in range(240):
        for x in range(240):
            f.write(bytes([(x*255)//239, 80, (y*255)//239, 255]))
def handle(c):
    f = c.makefile("rw")
    for line in f:
        cmd = line.strip().split(" ",1)
        out = []
        if cmd[0]=="status":
            out.append("S\tplay\t95000\t562000\t1\t5\tFreddie Freeloader\tMiles Davis\tKind of Blue\t1\t1\t54\t")
        elif cmd[0]=="albums":
            out.append("G\t1")
            for a in albums:
                if len(cmd)==1 or cmd[1]==a[2]: out.append("A\t%d\t%s\t%s\t%d\t%d"%a)
        elif cmd[0]=="artists":
            seen = []
            for a in albums:
                if a[2] not in seen: seen.append(a[2])
            out += ["G\t1"] + ["R\t%s\t%d" % (n, sum(1 for a in albums if a[2] == n)) for n in seen]
        elif cmd[0]=="tracks":
            for i,t in enumerate(["So What","Freddie Freeloader","Blue in Green","All Blues","Flamenco Sketches"]):
                out.append("T\t%d\t%s\tMiles Davis\t%d"%(i,t,300000+i*31000))
        elif cmd[0]=="art":
            out.append("P\t" + os.path.abspath("art/art-1-240.bgra"))
        f.write("\n".join(out+["OK"])+"\n"); f.flush()
s = socket.socket(socket.AF_UNIX); 
try: os.unlink(P)
except: pass
s.bind(P); s.listen(4)
while True:
    c,_ = s.accept(); threading.Thread(target=handle,args=(c,),daemon=True).start()

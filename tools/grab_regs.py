#!/usr/bin/env python3
"""Parse the last REGDUMP-BEGIN..REGDUMP-END block (sunxi_dump output) from the console log into
"ADDR VALUE" lines.  grab_regs.py OUT.txt [LOG]"""
import sys,re
t=open(sys.argv[2] if len(sys.argv) > 2 else "build/console.log",errors="replace").read().replace("\r","")
s=t.rindex("REGDUMP-BEGIN\n"); e=t.index("REGDUMP-END",s)
regs={}
for line in t[s:e].splitlines():
    m=re.match(r"0x([0-9a-f]{8}):((?: 0x[0-9a-f]{8})+)\s*$",line)
    if m:
        a=int(m.group(1),16)
        for i,v in enumerate(m.group(2).split()): regs[a+4*i]=int(v,16)
open(sys.argv[1],"w").write("".join("%08x %08x\n"%(a,regs[a]) for a in sorted(regs)))
print(len(regs),"registers")

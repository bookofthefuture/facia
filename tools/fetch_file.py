#!/usr/bin/env python3
# Fetch a file from the board over the serial console in md5-checked 8 KB chunks (the PC side of the
# link drops bytes on long transfers). Usage: tools/fetch_file.py REMOTE LOCAL SIZE  (console.py daemon running)
import sys,subprocess,base64,re,hashlib,time
remote,local,size=sys.argv[1],sys.argv[2],int(sys.argv[3])
CH=8192; out=bytearray()
def run(cmd,wait):
    s=open('build/console.log','rb').seek(0,2) if False else len(open('build/console.log','rb').read())
    subprocess.run(['python3','tools/console.py','send',cmd,'--wait',str(wait)],capture_output=True)
    return open('build/console.log','rb').read()[s:].decode(errors='replace')
n=(size+CH-1)//CH
for i in range(n):
    for attempt in range(5):
        d=run(f"echo B{i}; dd if={remote} bs={CH} skip={i} count=1 2>/dev/null | md5sum; dd if={remote} bs={CH} skip={i} count=1 2>/dev/null | base64; echo E{i}",4)
        m=re.search(rf'\nB{i}\r?\n([0-9a-f]{{32}})  -\r?\n(.*?)\r?\nE{i}',d,re.S)
        if m:
            try:
                b=base64.b64decode(re.sub(r'[^A-Za-z0-9+/=]','',m.group(2)))
                if hashlib.md5(b).hexdigest()==m.group(1): out+=b; break
            except Exception: pass
    else:
        sys.exit(f'chunk {i} failed')
open(local,'wb').write(out); print('ok',len(out),hashlib.md5(out).hexdigest())

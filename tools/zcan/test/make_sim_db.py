#!/usr/bin/env python3
"""Build a ZombieVerter-style parameter database (the JSON the VCU returns on SDO 0x5001.0) from param_prj.h,
for zcan-sim.

  make_sim_db.py PATH/TO/include/param_prj.h OUT.json

Parameters get their defaults; live values get plausible numbers for a parked car (see LIVE).
"""
import json
import re
import sys

LIVE = {"opmode": 0, "udc": 352.4, "udc2": 352.1, "idc": -0.4, "tmphs": 21, "tmpm": 19, "speed": 0,
        "BMS_Vmin": 3.912, "BMS_Vmax": 3.934, "BMS_Tmin": 14, "BMS_Tmax": 16, "SOC": 78, "uaux": 13.1,
        "version": 4, "tmpheater": 18, "chgtyp": 0, "lasterr": 0}

src = open(sys.argv[1]).read()
enums = {}
for m in re.finditer(r'#define (\w+)\s*\\?\s*((?:"[^"]*"\s*\\?\s*)+)', src):
    enums[m.group(1)] = re.sub(r'"\s*\\?\s*"', '', m.group(2)).strip().strip('"')
cats = dict(re.findall(r'#define (CAT_\w+)\s+"([^"]+)"', src))


def unit(u):
    u = u.strip()
    return u.strip('"') if u.startswith('"') else enums.get(u, u)


db = {}
i = 0
for m in re.finditer(r'PARAM_ENTRY\((CAT_\w+),\s*(\w+),\s*([^,]+?),\s*([^,]+),\s*([^,]+),\s*([^,]+),\s*(\d+)\)', src):
    c, n, u, mi, ma, de, pid = m.groups()
    db[n] = {"unit": unit(u), "id": int(pid), "value": float(de), "isparam": True, "minimum": float(mi),
             "maximum": float(ma), "default": float(de), "category": cats.get(c, c), "i": i}
    i += 1
for m in re.finditer(r'(?:VALUE|TESTP)_ENTRY\((\w+),\s*([^,]+?),\s*(\d+)\)', src):
    n, u, pid = m.groups()
    db[n] = {"unit": unit(u), "id": int(pid), "value": float(LIVE.get(n, 0)), "isparam": False}
    i += 1
db["serial"] = {"unit": "", "value": "5A1B2C3D", "isparam": False}
json.dump(db, open(sys.argv[2], "w"), indent=1, ensure_ascii=False)
print(f"{sys.argv[2]}: {i} entries")

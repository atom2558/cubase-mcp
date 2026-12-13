# usage: ifdec.py HANDLE_OF_BASE_OBJECT IFACE_OFFSET NSLOTS LABEL
# Decompiles every interface method, following thunks into the primary vtable.
import sys, re, json, subprocess
sys.path.insert(0, __import__("os").path.dirname(__import__("os").path.abspath(__file__)))
from insp import *
base=int(sys.argv[1],16); off=int(sys.argv[2]); n=int(sys.argv[3]); lab=sys.argv[4]
def q(addr,k=1): return [int(x,16) for x in I(action="read",address=hex(addr),size=8*k)["qwords"]]
cub_vt=I(action="vtable",handle=I(action="adopt",address=hex(base))["handle"],first=0,count=400)["slots"]
prim={s["slot"]:s.get("rva") for s in cub_vt}
ivt=I(action="vtable",handle=I(action="adopt",address=hex(base+off))["handle"],first=0,count=n)["slots"]
def dec(rva):
    a=0x100000000+int(rva,16)
    return subprocess.run(["r2","-q","-e","scr.color=0","-e","bin.relocs.apply=true","-c",f"af @ {a:#x}; pdg @ {a:#x}","cubase_arm64"],capture_output=True,text=True).stdout
for s in ivt[3:]:
    if s.get("image")!="Cubase 16": break
    code=dec(s["rva"])
    m=re.search(r"\(\*\*\(\*\(arg1 \+ -(0x[0-9a-f]+)\) \+ (0x[0-9a-f]+)\)\)\(\);", code)
    tgt=None
    if m and int(m.group(1),16)==off:
        slot=int(m.group(2),16)//8; tgt=prim.get(slot)
        code="  [thunk -> primary slot %d rva %s]\n"%(slot,tgt)+dec(tgt) if tgt else code
    print(f"===== {lab}.{s['slot']} rva {s['rva']}")
    lines=[l for l in code.splitlines() if l.strip() and not re.match(r"\s*(u?long|int|uint|char|bool|code|uchar|int64_t|uint64_t|ulong|float|double|short|ushort)\b[^=(]*;\s*$",l)]
    print("\n".join(lines[:45]))

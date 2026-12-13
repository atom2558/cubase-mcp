import subprocess, re, sys
binf = sys.argv[1]
def r2(cmds):
    return subprocess.run(["r2","-q","-e","scr.color=0","-c",";".join(cmds),binf],capture_output=True,text=True).stdout
ptrs = [int(x,16) for x in re.findall(r"0x[0-9a-f]{16}", r2(["pxq 0x248 @ 0x8404a8"]))]
out = r2([f"?e FNMARK {p:#x}; pd 600 @ {p:#x}" for p in ptrs if p])
found = {}
for blk in out.split("FNMARK")[1:]:
    regs = {}
    q = {}
    for line in blk.splitlines():
        if re.search(r"\bret\b", line): break
        m = re.search(r"adrp x(\d+), (0x[0-9a-f]+)", line)
        if m: regs[m.group(1)] = int(m.group(2),16); continue
        m = re.search(r"add x(\d+), x(\d+), (0x[0-9a-f]+)$", line.strip())
        if m and m.group(2) in regs: regs[m.group(1)] = regs[m.group(2)] + int(m.group(3),16); continue
        m = re.search(r"ldr q(\d+), \[x(\d+)\]", line)
        if m and m.group(2) in regs: q[m.group(1)] = regs[m.group(2)]; continue
        m = re.search(r"stur q(\d+), \[x(\d+), 8\]", line)
        if m and m.group(1) in q and m.group(2) in regs:
            found[regs[m.group(2)]] = q[m.group(1)]
srcs = sorted(set(found.values()))
hexes = r2([f"p8 16 @ {s:#x}" for s in srcs]).split()
for (dst, src) in sorted(found.items()):
    print(f"obj={dst:#x} tuid@{src:#x} {hexes[srcs.index(src)].upper()}")

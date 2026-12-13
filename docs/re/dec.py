# usage: dec.py label:rva ... -> decompile each function in cubase_arm64 (static = 0x100000000 + rva)
import sys, subprocess
cmds=[]
for a in sys.argv[1:]:
    lab,rva=a.split(":"); addr=0x100000000+int(rva,16)
    cmds.append(f"?e ===== {lab} {addr:#x}; af @ {addr:#x}; pdg @ {addr:#x}")
out=subprocess.run(["r2","-q","-e","scr.color=0","-e","bin.relocs.apply=true","-c",";".join(cmds),"cubase_arm64"],capture_output=True,text=True).stdout
print(out)

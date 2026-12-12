#!/usr/bin/env python3
# Test and verification fixture: compare GNU89 fault and call intervals with
# byte offsets derived directly from the FacIO source file.
import sys,pathlib
src=pathlib.Path(sys.argv[1]).read_bytes()
lines=pathlib.Path(sys.argv[2]).read_text().splitlines()
def bounds(part,start=0):
    i=src.index(part,start)
    return [i,i+len(part)]
fault=bounds(b'slots[index]')
seen=set()
for row in lines:
    tag,*xx=row.split(); r,b,y,*trace=map(int,xx)
    name=b'A' if r else b'B'
    before=src.index(b'procedure '+name)
    inner=src.index(b'C(',before)
    site=[inner,src.index(b';',inner)+1]
    exp=fault+[1 if r else 2]+bounds(name+b'();',src.index(b'if (route)'))+[0]+site
    if exp!=trace or y!=int(b'yield();' in src):raise ValueError((row,exp))
    seen.add((tag,r,b))
for tag in sys.argv[3:]:
    if not all((tag,r,b) in seen for r in (0,1) for b in (1,7,1000000)):
        raise ValueError(('missing route or budget',tag))
print(sys.argv[1],len(seen),'matched full fault and call spans')

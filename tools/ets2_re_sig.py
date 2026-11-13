import struct
d=open(r"D:\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\eurotrucks2.exe","rb").read()
def raw(va): return va-0x140000000-0x1000
def count(pat):
    n=0; st=0
    while True:
        p=d.find(pat,st)
        if p<0: break
        st=p+1; n+=1
    return n
for label,va,ln in (("0x140F579B0 (28B @+0x17)",0x140F579C7,28),("0x140F520A0 (48B)",0x140F520A0,48),("0x140F520A0 (64B)",0x140F520A0,64),("0x140F54140 (48B)",0x140F54140,48),("0x140F55760 (48B)",0x140F55760,48),("0x140F54650 (48B)",0x140F54650,48)):
    b=d[raw(va):raw(va)+ln]
    print("%-26s %s count=%d"%(label,b.hex(" "),count(b)))
def djb2(s):
    h=0
    for c in s.encode(): h=((h*31)+c)&0xFFFFFFFF
    return h
print("")
for nm in ("ui_map_u","world_map_hdl","world_map_hdl_u","adviser","map","gps","screen.map"):
    print("  djb2(%-16s) = 0x%08X"%(nm,djb2(nm)))

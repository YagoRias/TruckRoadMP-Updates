import struct
d=open(r"D:\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\eurotrucks2.exe","rb").read()
e=struct.unpack_from("<I",d,0x3C)[0]; coff=e+4
n=struct.unpack_from("<H",d,coff+2)[0]; osz=struct.unpack_from("<H",d,coff+16)[0]; opt=coff+20
BASE=struct.unpack_from("<Q",d,opt+24)[0]; so=opt+osz
SECS=[]
for i in range(n):
    o=so+i*40
    nm=d[o:o+8].rstrip(b"\x00").decode("ascii","replace")
    vs,va,rs,ra=struct.unpack_from("<IIII",d,o+8); SECS.append((nm,va,vs,ra,rs))
TEXT=[s for s in SECS if s[0]==".text"][0]
def raw(va): return TEXT[3]+(va-(BASE+TEXT[1]))
DISPS={0x138:"material/player icon handle",0x1A8:"view minX",0x1AC:"view ?",0x1B0:"view minZ",
       0x1C4:"view maxX",0x1C8:"view ?",0x1CC:"view maxZ",0x770:"view radius f32",
       0x7C8:"map state i32",0x888:"flags lo",0x88C:"flags hi",0x280:"placements data",0x288:"placements count",
       0x5E8:"render array A",0x5F0:"render array A data",0x5F8:"render array A count",
       0x630:"render array B",0x638:"render array B data",0x640:"render array B count",0xDD0:"ptr"}
def scan(lo,hi,label):
    print("=== %s  VA 0x%X..0x%X"%(label,lo,hi))
    a=raw(lo); b=raw(hi)
    for i in range(a,b-6):
        j=i
        if 0x40<=d[i]<=0x4F: j=i+1
        else: j=i
        op2=d[j]
        if op2 in (0x8B,0x89,0x8D,0xC7,0x05,0x3B,0x39,0x01,0x03,0x2B,0x29):
            modrm=d[j+1]
            if (modrm & 0xC0)==0x80:
                disp=struct.unpack_from("<i",d,j+2)[0] & 0xFFFFFFFF
                if disp in DISPS:
                    site=BASE+TEXT[1]+(i-TEXT[3])
                    print("   VA=0x%X  op%02X modrm=%02X disp=0x%X (%s)"%(site,op2,modrm,disp,DISPS[disp]))
scan(0x140F52BA0,0x140F52E00,"player.mat loader")
scan(0x140F54140,0x140F54400,"world->map uv")
scan(0x140F56300,0x140F56600,"placements draw loop")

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
def raw_of(va):
    rva=va-BASE
    for nm,v,vs,ra,rs in SECS:
        if v<=rva<v+max(vs,rs): return ra+(rva-v)
def va_of(raw):
    for nm,v,vs,ra,rs in SECS:
        if ra<=raw<ra+rs: return BASE+v+(raw-ra)
def count(pat):
    n=0;st=0
    while True:
        p=d.find(pat,st)
        if p<0: break
        st=p+1;n+=1
    return n
KEY={
 "world_to_map_uv":0x140F54140,
 "set_placement_by_index":0x140F579B0,
 "update_player_vehicles":0x140FB6660,
 "map_draw_func":0x140F55760,
 "map_icon_draw":0x140F54650,
 "map_icon_filter":0x140F5F480,
 "uv_from_pixels":0x140F540A0,
 "map_item_pos":0x140F520A0,
 "type_hash_init":0x1400A2EB0,
 "player_mat_loader":0x140F52CF1,
}
for name,va in KEY.items():
    r=raw_of(va)
    b16=d[r:r+16]; b32=d[r:r+32]
    print("%-24s VA=0x%X raw=0x%X" % (name, va, r))
    print("    16B %s count=%d"%(b16.hex(" "),count(b16)))
    print("    32B %s count=%d"%(b32.hex(" "),count(b32)))

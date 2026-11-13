import sys, struct
def parse_pe(data):
    e=struct.unpack_from("<I",data,0x3C)[0]; coff=e+4
    n=struct.unpack_from("<H",data,coff+2)[0]; osz=struct.unpack_from("<H",data,coff+16)[0]; opt=coff+20
    base=struct.unpack_from("<Q",data,opt+24)[0]; so=opt+osz; secs=[]
    for i in range(n):
        o=so+i*40; name=data[o:o+8].rstrip(b"\x00").decode("ascii","replace")
        vs,va,rs,ra=struct.unpack_from("<IIII",data,o+8)
        secs.append(dict(name=name,vaddr=va,vsize=vs,raddr=ra,rsize=rs))
    return base,secs
def raw2va(secs,base,raw):
    for s in secs:
        if s["raddr"]<=raw<s["raddr"]+s["rsize"]: return base+s["vaddr"]+(raw-s["raddr"])
    return None
path=sys.argv[1]
d=open(path,"rb").read(); base,secs=parse_pe(d)
PATS=[
 ("cheat_loader_0x1405C0EE0","1405C0EE0","40 55 57 41 54 41 56 41 57 48 8d 6c 24 c9 48 81 ec b0 00 00 00 48 8b 05 54 40 15 03 4c 8b f9 33"),
 ("def_to_vehicle_0x1405CABF0","1405CABF0","4c 89 4c 24 20 55 53 41 56 48 8d ac 24 d0 fd ff ff 48 81 ec 30 03 00 00 4c 8b f1 41 b9 01 00 00 00 48 8d 8d 68 02 00 00 45 33 c0 48 8b da e8 fd 9e b4 ff 48 83 bd 68 02"),
 ("vehicle_finalize_0x1405BC710","1405BC710","40 55 53 57 41 54 41 55 41 57 48 8d 6c 24 d1 48 81 ec d8 00 00 00 48 8b 3d 93 e1 ae 02 44 8b e2 4c 8b 3d 19 88 15 03 4c"),
 ("console_spawn_0x140403C70","140403C70","48 89 5c 24 08 57 48 83 ec 70 48 8b 05 37 13 31 03 48 8b fa 48 85 c0 0f 84 1e 02 00 00 48 8b 58"),
 ("spawn_vehicle_0x14124E260","14124E260","40 55 53 57 41 54 41 56 41 57 48 8d 6c 24 c0 48 81 ec 40 01 00 00 33 db 49 8b f8 48 83 7a 20 02 4c 8b"),
 ("spawn_attempt_0x14124FA50","14124FA50","48 89 74 24 10 48 89 7c 24 18 55 41 54 41 55 41 56 41 57 48 8d 6c 24 d9 48 81 ec e0 00 00 00 45 8b f1 45 8b e1 41 c1 ee"),
 ("create_traffic_vehicle_0x14124C2A0","14124C2A0","48 89 5c 24 10 4c 89 4c 24 20 4c 89 44 24 18 48 89 4c 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8d ac 24 d0 d8 ff ff b8"),
 ("place_in_world_0x14124FC70","14124FC70","44 89 4c 24 20 55 57 41 54 41 55 41 56 48 8b ec 48 83 ec 60 45 8b e1 4d 8b e8 4c 8b f2 48 8b f9"),
 ("despawn_vehicle_0x1412523A0","1412523A0","48 85 d2 0f 84 ea 01 00 00 55 57 48 83 ec 28 48 89 5c 24 40 48 8b fa 48 89 74 24 48 48 8b e9 4c"),
 ("apply_placement_0x141250490","141250490","48 89 54 24 10 55 56 57 41 54 41 55 48 8d ac 24 90 fc ff ff 48 81 ec 70 04 00 00 49 8b 80 10 02"),
 ("lookup_0x1412A71D0","1412A71D0","48 89 5c 24 08 44 88 4c 24 20 4c 89 44 24 18 48 89 54 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8d 6c 24 d9 48 81 ec d0"),
]
for nm,oldva,hs in PATS:
    pat=bytes.fromhex(hs.replace(" ",""))
    hits=[]; st=0
    while True:
        i=d.find(pat,st)
        if i<0: break
        hits.append(i); st=i+1
    vas=[]
    for h in hits:
        va=raw2va(secs,base,h)
        vas.append("0x%X"%va if va else "?")
    delta=""
    if len(hits)==1:
        va=raw2va(secs,base,hits[0])
        if va: delta="  delta=%+d"%(va-int(oldva,16))
    print("%-34s old=0x%-10s hits=%d %s%s"%(nm,oldva,len(hits),",".join(vas),delta))

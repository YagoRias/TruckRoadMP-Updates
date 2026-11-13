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
path=sys.argv[1]
d=open(path,"rb").read(); base,secs=parse_pe(d)
text=[s for s in secs if s["name"]==".text"][0]
buf=d[text["raddr"]:text["raddr"]+text["rsize"]]; va0=base+text["vaddr"]
targets=[int(x,16) for x in sys.argv[2:]]
for t in targets:
    hits=[]
    for i in range(len(buf)-5):
        if buf[i]==0xE8:
            rel=struct.unpack_from("<i",buf,i+1)[0]
            if va0+i+5+rel==t: hits.append(va0+i)
    print("callers of 0x%X: %s"%(t, ", ".join("0x%X"%h for h in hits[:12])))

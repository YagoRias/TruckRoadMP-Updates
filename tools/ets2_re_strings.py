import sys, struct, re
def parse_pe(data):
    e=struct.unpack_from("<I",data,0x3C)[0]; coff=e+4
    n=struct.unpack_from("<H",data,coff+2)[0]; osz=struct.unpack_from("<H",data,coff+16)[0]; opt=coff+20
    base=struct.unpack_from("<Q",data,opt+24)[0]; so=opt+osz; secs=[]
    for i in range(n):
        o=so+i*40; name=data[o:o+8].rstrip(b"\x00").decode("ascii","replace")
        vs,va,rs,ra=struct.unpack_from("<IIII",data,o+8)
        secs.append(dict(name=name,vaddr=va,vsize=vs,raddr=ra,rsize=rs))
    return base,secs
def va2raw(secs,base,va):
    rva=va-base
    for s in secs:
        if s["vaddr"]<=rva<s["vaddr"]+s["rsize"]: return s["raddr"]+(rva-s["vaddr"])
    return None
path=sys.argv[1]; pat=sys.argv[2]; minlen=int(sys.argv[3]) if len(sys.argv)>3 else 4
data=open(path,"rb").read(); base,secs=parse_pe(data)
rx=re.compile(pat.encode(), re.I)
for s in secs:
    if s["name"] not in (".rdata",".data"): continue
    seg=data[s["raddr"]:s["raddr"]+s["rsize"]]
    i=0
    while True:
        j=seg.find(b"\x00",i)
        if j<0: break
        t=seg[i:j]
        if len(t)>=minlen and rx.search(t):
            try: u=t.decode("ascii")
            except: i=j+1; continue
            va=base+s["vaddr"]+(i-s["raddr"])
            print("0x%X %-6s %r"%(va,s["name"],u))
        i=j+1

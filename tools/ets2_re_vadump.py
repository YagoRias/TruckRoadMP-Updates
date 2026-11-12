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
def va2raw(secs,base,va):
    rva=va-base
    for s in secs:
        if s["vaddr"]<=rva<s["vaddr"]+s["rsize"]: return s["raddr"]+(rva-s["vaddr"])
    return None
def sec_of(secs,base,va):
    rva=va-base
    for s in secs:
        if s["vaddr"]<=rva<s["vaddr"]+s["rsize"]: return s["name"]
    return "?"
path=sys.argv[1]; start=int(sys.argv[2],16); length=int(sys.argv[3],16)
data=open(path,"rb").read(); base,secs=parse_pe(data)
r=va2raw(secs,base,start)
def ann(q):
    rr=va2raw(secs,base,q)
    if rr is None: return ""
    seg=data[rr:rr+96]
    e=seg.find(b"\x00")
    if e<=0: return ""
    s=seg[:e]
    if all(32<=c<127 for c in s):
        return "  -> %r"%s.decode()
    return ""
for off in range(0,length,8):
    va=start+off; rr=va2raw(secs,base,va)
    if rr is None: print("0x%X  <unmapped>"%va); continue
    q=struct.unpack_from("<Q",data,rr)[0]
    i=struct.unpack_from("<i",data,rr)[0]
    print("0x%X raw=0x%X q=0x%016X i=%-12d%s"%(va,rr,q,i,ann(q)))

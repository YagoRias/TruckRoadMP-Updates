import sys, struct, json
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
def va2raw(secs,base,va):
    rva=va-base
    for s in secs:
        if s["vaddr"]<=rva<s["vaddr"]+s["rsize"]: return s["raddr"]+(rva-s["vaddr"])
    return None
cur=sys.argv[1]; old=sys.argv[2]
dcur=open(cur,"rb").read(); base,secs=parse_pe(dcur)
dold=open(old,"rb").read()
oldbase,oldsecs=parse_pe(dold)
# collect old .text functions of interest via provided list
targets=[int(x,16) for x in sys.argv[3:]]
for t in targets:
    r=va2raw(oldsecs,oldbase,t)
    if r is None: print("0x%X not in old .text"%t); continue
    pat=dold[r:r+40]
    hits=[]
    st=0
    while True:
        i=dcur.find(pat,st)
        if i<0: break
        hits.append(i); st=i+1
    out=[]
    for h in hits:
        va=raw2va(secs,base,h)
        sec=[s["name"] for s in secs if s["raddr"]<=h<s["raddr"]+s["rsize"]]
        out.append("VA=0x%X (%s)%s"%(va,sec[0] if sec else "?", " SAME" if va==t else " MOVED+%d"%(va-t if va else 0)))
    print("old VA 0x%X -> %d hit(s): %s"%(t,len(hits),"; ".join(out)))

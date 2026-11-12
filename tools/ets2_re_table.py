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
def va2raw(secs,base,va):
    rva=va-base
    for s in secs:
        if s["vaddr"]<=rva<s["vaddr"]+s["rsize"]: return s["raddr"]+(rva-s["vaddr"])
    return None
def cstr(data,va,secs,base):
    r=va2raw(secs,base,va)
    if r is None: return None
    e=data.find(b"\x00",r)
    return data[r:e].decode("utf-8","replace")
path=sys.argv[1]; target=int(sys.argv[2],16); stride=int(sys.argv[3],16) if len(sys.argv)>3 else 0xA8; noff=int(sys.argv[4],16) if len(sys.argv)>4 else 8
data=open(path,"rb").read(); base,secs=parse_pe(data)
pat=struct.pack("<Q",target); st=0
while True:
    p=data.find(pat,st)
    if p<0: break
    st=p+1
    va=raw2va(secs,base,p)
    print("PTR8 raw=0x%X VA=0x%s sec=%s"%(p,format(va,"X"),[s["name"] for s in secs if s["raddr"]<=p<s["raddr"]+s["rsize"]]))
    node=p-noff
    # print neighbours
    for k in range(-2,6):
        off=node+k*stride
        if off<0 or off+stride>len(data): continue
        nm=struct.unpack_from("<Q",data,off+noff)[0]
        print("   node%-2d raw=0x%X name=0x%X %r"%(k,off,nm,cstr(data,nm,secs,base)))

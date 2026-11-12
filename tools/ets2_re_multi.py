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
def raw2va(secs,base,raw):
    for s in secs:
        if s["raddr"]<=raw<s["raddr"]+s["rsize"]: return base+s["vaddr"]+(raw-s["raddr"])
path=sys.argv[1]; targets=[int(x,16) for x in sys.argv[2:]]
data=open(path,"rb").read(); base,secs=parse_pe(data)
text=next(s for s in secs if s["name"]==".text")
buf=data[text["raddr"]:text["raddr"]+text["rsize"]]; va0=base+text["vaddr"]
tset=set(targets); hits={t:[] for t in targets}
unp=struct.unpack_from
for i in range(len(buf)-4):
    d=unp("<i",buf,i)[0]
    if -0x2000000<d<0x2000000:
        t=va0+i+4+d
        if t in tset: hits[t].append(va0+i)
for t in targets:
    print("=== TARGET 0x%X (%d hits)"%(t,len(hits[t])))
    for site in hits[t][:40]:
        raw=va2raw(secs,base,site)
        pre=data[raw-8:raw+8].hex(" ")
        print("   site VA=0x%X raw=0x%X  bytes[-8..+8]=%s"%(site,raw,pre))

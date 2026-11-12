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
path=sys.argv[1]; start=int(sys.argv[2],16); length=int(sys.argv[3],16)
data=open(path,"rb").read(); base,secs=parse_pe(data)
r=va2raw(secs,base,start)
chunk=data[r:r+length]
# print as lines of printable strings with addresses
i=0
while i<len(chunk):
    j=chunk.find(b"\x00",i)
    if j<0: j=len(chunk)
    s=chunk[i:j]
    if len(s)>=2:
        try:
            t=s.decode("ascii")
            print("0x%X raw=0x%X  %r"%(start+i, va2raw(secs,base,start+i), t))
        except: pass
    i=j+1

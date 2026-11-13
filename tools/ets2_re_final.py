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
buf=d[TEXT[3]:TEXT[3]+TEXT[4]]; tva=BASE+TEXT[1]
def rip_refs(tgt):
    res=[]
    for i in range(len(buf)-8):
        j=i
        op=buf[i]
        if 0x40<=op<=0x4F: j=i+1
        else: j=i
        if buf[j] in (0x8D,0x8B) and (buf[j+1]&0xC7)==0x05:
            disp=struct.unpack_from("<i",buf,j+2)[0]
            site=tva+i
            if site+(j+6-i)+disp==tgt: res.append((site,buf[j]))
    return res
def func_start(va):
    r=TEXT[3]+(va-tva)
    i=r
    while i>TEXT[3]:
        if d[i]==0xCC and d[i-1]==0xCC and d[i-2]==0xCC:
            j=i+1
            while j<len(d) and d[j]==0xCC: j+=1
            return tva+(j-TEXT[3])
        i-=1
for t in (0x1423B3420,):
    print("refs to 0x%X:"%t)
    for site,op in rip_refs(t): print("   site VA=0x%X op=%02X"%(site,op))
for va in (0x140F52CF1, 0x140F563AE, 0x140F54140, 0x140F579B0, 0x140FB6660, 0x140F55760, 0x140F54650):
    print("func_start(0x%X) = 0x%X"%(va, func_start(va)))

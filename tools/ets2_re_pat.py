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
def va_of(raw):
    for nm,v,vs,ra,rs in SECS:
        if ra<=raw<ra+rs: return BASE+v+(raw-ra)
def find(pat,label,limit=40):
    print("--- %s"%label)
    st=TEXT[3]; end=TEXT[3]+TEXT[4]; c=0
    while True:
        p=d.find(pat,st,end)
        if p<0: break
        st=p+1
        print("   VA=0x%X raw=0x%X"%(va_of(p),p)); c+=1
        if c>=limit: break
    print("   total shown=%d"%c)
find(b"\x48\x8b\x87\x80\x02\x00\x00","mov rax,[rdi+0x280]")
find(b"\x48\x3b\x87\x88\x02\x00\x00","cmp rax,[rdi+0x288]")
find(b"\x48\x8b\x9f\x80\x02\x00\x00","mov rbx,[rdi+0x280]")
find(b"\x48\x83\xc3\x48","add rbx,0x48")
find(b"\x48\x81\xc1\x78\x02\x00\x00","add rcx,0x278")
find(b"\x4c\x8b\x8d\x24\x01\x00\x00","mov r13,[rbp+0x124]")
find(b"\x48\x8d\x8b\x58\x05\x00\x00","lea rcx,[rbx+0x558]")
# vtable check at VA 0x1423B3420
r=0x1423B3420-0x140000E00
print("--- vtable @0x1423B3420 raw=0x%X"%r)
for i in range(0,0x40,8):
    q=struct.unpack_from("<Q",d,r+i)[0]
    print("   +0x%02X = 0x%X"%(i,q))

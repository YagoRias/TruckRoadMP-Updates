import struct
d=open(r"D:\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\eurotrucks2.exe","rb").read()
raw0=0x400; va0=0x140001000; size=0x1DF0C00
buf=d[raw0:raw0+size]
def cstr(va):
    r=va-0x140000000-0x1000
    if r<0 or r>len(d): return None
    e=d.find(b"\x00",r,r+60)
    if e<0: return None
    try: s=d[r:e].decode("ascii")
    except: return None
    return s if s and all(32<=ord(c)<127 for c in s) else None
hits=[]
for i in range(len(buf)-10):
    if buf[i]==0x89 and buf[i+1]==0x05:  # mov %eax, disp32(%rip)
        disp=struct.unpack_from("<i",buf,i+2)[0]
        tgt=va0+i+6+disp
        if 0x1436CB380 <= tgt <= 0x1436CB4C0:
            hits.append((va0+i,tgt))
    if buf[i]==0x48 and buf[i+1]==0x89 and buf[i+2]==0x05:
        disp=struct.unpack_from("<i",buf,i+3)[0]
        tgt=va0+i+7+disp
        if 0x1436CB380 <= tgt <= 0x1436CB4C0:
            hits.append((va0+i,tgt))
for site,tgt in hits:
    # find nearest preceding LEA rip
    best=None
    for k in range(site, max(0,site-0x60), -1):
        r=raw0+(k-va0)
        if d[r]==0x48 and d[r+1]==0x8d and (d[r+2]&0xC7)==0x05:
            disp=struct.unpack_from("<i",d,r+3)[0]
            best=(k, k+7+disp); break
    nm=cstr(best[1]) if best else None
    print("store at VA=0x%X -> global 0x%X  (name string @0x%X = %r)"%(site,tgt,best[1] if best else 0, nm))

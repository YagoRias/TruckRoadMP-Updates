import sys, struct
EXE = r"D:\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\eurotrucks2.exe"
d = open(EXE,"rb").read()
e = struct.unpack_from("<I", d, 0x3C)[0]
coff = e+4
n = struct.unpack_from("<H", d, coff+2)[0]
osz = struct.unpack_from("<H", d, coff+16)[0]
opt = coff+20
BASE = struct.unpack_from("<Q", d, opt+24)[0]
so = opt+osz
SECS=[]
for i in range(n):
    o = so+i*40
    nm = d[o:o+8].rstrip(b"\x00").decode("ascii","replace")
    vs,va,rs,ra = struct.unpack_from("<IIII", d, o+8)
    SECS.append((nm,va,vs,ra,rs))
def va_of(raw):
    for nm,v,vs,ra,rs in SECS:
        if ra <= raw < ra+rs: return BASE+v+(raw-ra)
    return None
def raw_of(va):
    rva = va-BASE
    for nm,v,vs,ra,rs in SECS:
        if v <= rva < v+max(vs,rs): return ra+(rva-v)
    return None
def cstr_at_raw(raw):
    e2 = d.find(b"\x00", raw, raw+200)
    try: return d[raw:e2].decode("ascii")
    except: return None
def find_str(s):
    out=[]; st=0; b=s.encode()+b"\x00"
    while True:
        p=d.find(b,st)
        if p<0: break
        st=p+1; out.append(p)
    return out
def rip_refs(tgt):
    res=[]
    for nm,v,vs,ra,rs in SECS:
        if nm != ".text": continue
        buf=d[ra:ra+rs]; tva=BASE+v
        for i in range(len(buf)-8):
            j=i
            op=buf[i]
            if 0x40<=op<=0x4F: j=i+1
            else: j=i
            op2=buf[j]
            if op2 in (0x8D,0x8B) and (buf[j+1]&0xC7)==0x05:
                disp=struct.unpack_from("<i",buf,j+2)[0]
                site=tva+i
                if site+(j+6-i)+disp==tgt:
                    res.append(site)
    return sorted(set(res))
targets = sys.argv[1:]
if targets:
    for s in targets:
        print("=== %r"%s)
        for raw in find_str(s):
            va=va_of(raw)
            print("   raw=0x%X VA=0x%X"%(raw,va))
            for site in rip_refs(va):
                print("      RIPref site VA=0x%X"%site)

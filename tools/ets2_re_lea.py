import sys, struct

EXE = r"D:\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\eurotrucks2.exe"
d = open(EXE,"rb").read()
SECS = [(".text",0x1000,0x400,0x1DF0C00),(".rdata",0x1DF2000,0x1DF1000,0x948800),(".data",0x273B000,0x2739800,0x95AE00)]
BASE = 0x140000000

def raw_of(va):
    rva = va - BASE
    for n,v,r,s in SECS:
        if v <= rva < v+max(s, 0) and (n==".text" or True):
            pass
    return None

def va_of(raw):
    for n,v,r,s in SECS:
        if r <= raw < r+s:
            return BASE+v+(raw-r)
    return None

def sec_of(raw):
    for n,v,r,s in SECS:
        if r <= raw < r+s: return n
    return "?"

def cstr(raw):
    if raw is None or raw<0 or raw>=len(d): return None
    e=d.find(b"\x00", raw, raw+300)
    if e<0: e=raw+300
    b=d[raw:e]
    try: t=b.decode('ascii')
    except: return None
    if not t or any(ord(c)<32 or ord(c)>126 for c in t): return None
    return t

def scan(start_va, end_va):
    a=raw_of2(start_va); b=raw_of2(end_va)
    out=[]
    i=a
    while i < b-7:
        op=d[i]
        # REX prefix
        j=i
        if 0x40<=op<=0x4F:
            j=i+1
        else:
            j=i
        op2=d[j]
        if op2==0x8D or op2==0x8B:  # lea / mov
            modrm=d[j+1]
            if (modrm & 0xC7)==0x05:
                disp=struct.unpack_from("<i",d,j+2)[0]
                site=va_of(i)
                tgt=site+(j+6-i)+disp
                s=cstr(va_raw(tgt))
                out.append((site, tgt, s, "lea" if op2==0x8D else "mov"))
        i+=1
    return out

def va_raw(va):
    rva=va-BASE
    for n,v,r,s in SECS:
        if v<=rva<v+s: return r+(rva-v)
    return None

def raw_of2(va):
    return va_raw(va)

start=int(sys.argv[1],16); end=int(sys.argv[2],16)
for site,tgt,s,kind in scan(start,end):
    if s is None:
        print("%s VA=0x%X -> 0x%X (no str)" % (kind,site,tgt))
    else:
        print("%s VA=0x%X -> 0x%X  %r" % (kind,site,tgt,s))

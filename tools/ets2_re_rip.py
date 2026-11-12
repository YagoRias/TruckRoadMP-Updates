import sys, struct

def parse_pe(data):
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    coff = e_lfanew + 4
    num_sections = struct.unpack_from("<H", data, coff + 2)[0]
    opt_size = struct.unpack_from("<H", data, coff + 16)[0]
    opt = coff + 20
    image_base = struct.unpack_from("<Q", data, opt + 24)[0]
    sec_off = opt + opt_size
    secs = []
    for i in range(num_sections):
        o = sec_off + i*40
        name = data[o:o+8].rstrip(b"\x00").decode("ascii","replace")
        vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", data, o+8)
        secs.append((name, vaddr, vsize, raddr, rsize))
    return image_base, secs

path = sys.argv[1]
targets = [int(a,16) for a in sys.argv[2:] if not a.startswith("--")]
ctx = 32
if "--ctx" in sys.argv: ctx = int(sys.argv[sys.argv.index("--ctx")+1])
data = open(path,"rb").read()
ib, secs = parse_pe(data)
text = [s for s in secs if s[0]==".text"][0]
raw0, size = text[3], text[4]
va0 = ib + text[1]
buf = data[raw0:raw0+size]
print("text raw=0x%X va=0x%X size=0x%X" % (raw0, va0, size))
for tgt in targets:
    print("\n#### target VA=0x%X" % tgt)
    n=0
    for i in range(len(buf)-4):
        d = struct.unpack_from("<i", buf, i)[0]
        if -0x2000000 < d < 0x2000000 and va0+i+4+d == tgt:
            site = va0+i
            n+=1
            lo=max(raw0, raw0+i-ctx); hi=min(raw0+size, raw0+i+ctx+4)
            print("[RIP] site VA=0x%X raw=0x%X  bytes=%s" % (site, raw0+i, data[raw0+i-4:raw0+i+8].hex(" ")))
            print("     ctx=%s" % data[lo:hi].hex(" "))
    print("  total rip refs: %d" % n)
    # absolute qword pointers
    pat = struct.pack("<Q", tgt)
    st=0; c=0
    while True:
        p = data.find(pat, st)
        if p<0: break
        st=p+1; c+=1
        pva=None
        for s in secs:
            if s[3] <= p < s[3]+s[4]:
                pva = ib + s[1] + (p - s[3]); break
        print("[PTR8] raw=0x%X VA=0x%s" % (p, ("%X"%pva) if pva else "?"))
    print("  total ptr8: %d" % c)

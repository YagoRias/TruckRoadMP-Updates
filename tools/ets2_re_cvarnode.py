"""ETS2 cvar dugumu ve ilgili .rdata icerigini doker.

Kullanim:
  python ets2_re_cvarnode.py <eurotrucks2.exe> <cvar_adi> [cvar_adi ...]
"""
import sys, struct
from ets2_re_cmds import parse_pe, raw2va, va2raw, cstr


def main():
    path = sys.argv[1]
    wanted = set(sys.argv[2:])
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    anchor = 0x2DB7CB0
    stride = 0x30
    for k in range(-4000, 4001):
        off = anchor + k * stride
        if off < 0 or off + stride > len(data):
            continue
        nm_va = struct.unpack_from("<Q", data, off + 0x10)[0]
        if nm_va < 0x140000000 or nm_va > 0x150000000:
            continue
        nm = cstr(data, nm_va, secs, base)
        if not nm or nm not in wanted:
            continue
        f = struct.unpack_from("<QQQQi", data, off)
        print("=== %s ===" % nm)
        print("  node raw=0x%X va=0x%X" % (off, raw2va(secs, base, off) or 0))
        print("  f0=0x%X f1=0x%X name_va=0x%X f3=0x%X i4=%d" % (f[0], f[1], f[2], f[3], f[4]))
        # node'un tam 0x30 baytini hex olarak doker
        raw = data[off:off + 0x30]
        print("  bytes: " + " ".join("%02X" % b for b in raw))
        # isim stringinin tam hali
        r = va2raw(secs, base, f[2])
        if r is not None:
            e = data.find(b"\x00", r)
            print("  name_raw: " + repr(data[r:e]))
        # f3 (f3 = .rdata'da bir yapinin adresi olabilir) icerigi
        r3 = va2raw(secs, base, f[3])
        if r3 is not None and 0 <= r3 < len(data):
            blob = data[r3:r3 + 0x40]
            print("  f3_raw=0x%X: %s" % (r3, " ".join("%02X" % b for b in blob)))
            # f3 bir fonksiyon adresi mi? .rdata icinde 8 baytlik adres olarak oku
            for i in (0x00, 0x08, 0x10, 0x18, 0x20):
                ptr = struct.unpack_from("<Q", blob, i)[0]
                if 0x140000000 < ptr < 0x144000000:
                    pr = va2raw(secs, base, ptr)
                    s = cstr(data, ptr, secs, base) if pr is not None else None
                    print("     +0x%02X -> 0x%X %s" % (i, ptr, ("'%s'" % s) if s else "(kod/veri)"))
        print()


if __name__ == "__main__":
    main()

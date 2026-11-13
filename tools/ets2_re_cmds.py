"""ETS2/ATS konsol komut tablosunu (node stride 0x30, isim ptr +0x10) listeler.

Kullanim:
  python ets2_re_cmds.py <eurotrucks2.exe> [filtre]
"""
import sys, struct


def parse_pe(data):
    e = struct.unpack_from("<I", data, 0x3C)[0]
    coff = e + 4
    n = struct.unpack_from("<H", data, coff + 2)[0]
    osz = struct.unpack_from("<H", data, coff + 16)[0]
    opt = coff + 20
    base = struct.unpack_from("<Q", data, opt + 24)[0]
    so = opt + osz
    secs = []
    for i in range(n):
        o = so + i * 40
        name = data[o:o + 8].rstrip(b"\x00").decode("ascii", "replace")
        vs, va, rs, ra = struct.unpack_from("<IIII", data, o + 8)
        secs.append(dict(name=name, vaddr=va, vsize=vs, raddr=ra, rsize=rs))
    return base, secs


def raw2va(secs, base, raw):
    for s in secs:
        if s["raddr"] <= raw < s["raddr"] + s["rsize"]:
            return base + s["vaddr"] + (raw - s["raddr"])
    return None


def va2raw(secs, base, va):
    rva = va - base
    for s in secs:
        if s["vaddr"] <= rva < s["vaddr"] + s["rsize"]:
            return s["raddr"] + (rva - s["vaddr"])
    return None


def cstr(data, va, secs, base):
    r = va2raw(secs, base, va)
    if r is None or r >= len(data):
        return None
    e = data.find(b"\x00", r)
    if e < 0 or e - r > 120:
        return None
    try:
        s = data[r:e].decode("ascii")
    except UnicodeDecodeError:
        return None
    if not s or any(ord(c) < 32 for c in s):
        return None
    return s


def main():
    path = sys.argv[1]
    filt = sys.argv[2].lower() if len(sys.argv) > 2 else ""
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    # Bilinen referans dugumu: "g_set_weather" node raw 0x2DB7CB0 (stride 0x30)
    anchor = 0x2DB7CB0
    stride = 0x30
    results = {}
    for k in range(-4000, 4001):
        off = anchor + k * stride
        if off < 0 or off + stride > len(data):
            continue
        nm_va = struct.unpack_from("<Q", data, off + 0x10)[0]
        if nm_va < 0x140000000 or nm_va > 0x150000000:
            continue
        nm = cstr(data, nm_va, secs, base)
        if not nm:
            continue
        if len(nm) < 2 or not (nm[0].isalpha() or nm[0] == "_"):
            continue
        handler = struct.unpack_from("<Q", data, off + 0x18)[0]
        queue = struct.unpack_from("<i", data, off + 0x20)[0]
        fields = struct.unpack_from("<QQQQi", data, off)
        results.setdefault(nm, (handler, queue, off, fields))

    print("Toplam komut: %d" % len(results))
    for nm in sorted(results):
        if filt and filt not in nm.lower():
            continue
        handler, queue, off, fields = results[nm]
        print("  %-44s handler=0x%X queue=%d raw=0x%X f0=0x%X f1=0x%X f2=0x%X f3=0x%X"
              % (nm, handler, queue, off, fields[0], fields[1], fields[2], fields[3]))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""SCS'in kendi sinif ad tablosundaki bir girdinin cevresini dumper.

MSVC RTTI yok, ama SCS sinif adlarini .rdata'da bir tabloda tutuyor.
Bu tablonun bir kaydinda vtable isaretcisi varsa, fizik aktör sinifinin
vtable'ini dogrudan buluruz.

    python tools/ets2_re_nametable.py <exe> <ad deseni>
"""
import struct
import sys

IMAGE_BASE = 0x140000000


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


def main():
    path = sys.argv[1]
    needle = sys.argv[2].encode()
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    for s in secs:
        if s["name"] != ".rdata":
            continue
        buf = data[s["raddr"]:s["raddr"] + s["rsize"]]
        j = 0
        while True:
            i = buf.find(needle, j)
            if i < 0:
                break
            j = i + 1
            va = base + s["vaddr"] + i
            print("\n=== %r at VA 0x%X ===" % (needle.decode(), va))
            start = max(0, i - 0x40)
            end = min(len(buf), i + len(needle) + 0x40)
            for off in range(start, end, 8):
                ptr = struct.unpack_from("<Q", buf, off)[0]
                here = base + s["vaddr"] + off
                mark = "  <<< isim" if off == i else ""
                # .text araligi: 0x140001000 .. 0x141E01C00
                kind = ""
                if 0x140001000 <= ptr <= 0x142000000:
                    kind = "code?"
                elif 0x142000000 <= ptr < 0x144000000:
                    kind = "data?"
                print("  0x%X: 0x%016X %s%s" % (here, ptr, kind, mark))
    return 0


if __name__ == "__main__":
    sys.exit(main())

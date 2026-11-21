#!/usr/bin/env python3
"""Bir adresin ait oldugu fonksiyonun BASLANGICINI bulur.

Yontem: .text icinde geriye dogru giderek en son "int3" (0xCC) dolgu
blokunu bulur; ondan sonraki hizalı adres fonksiyonun baslangicidir.
Ayrıca fonksiyonun icindeki tum cagri hedeflerini listeler.

    python tools/ets2_re_funcstart.py <exe> <va> [va ...]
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
    data = open(path, "rb").read()
    base, secs = parse_pe(data)
    text = next(s for s in secs if s["name"] == ".text")
    buf = data[text["raddr"]:text["raddr"] + text["rsize"]]
    va0 = base + text["vaddr"]

    for arg in sys.argv[2:]:
        va = int(arg, 16)
        off = va - va0
        # geriye dogru: kesintisiz 0xCC dolgunun basini bul
        i = off
        while i > 0 and buf[i - 1] == 0xCC:
            i -= 1
        start = va0 + i
        print("\n=== 0x%X -> fonksiyon baslangici ~0x%X ===" % (va, start))
        # cagri hedefleri
        calls = []
        j = i
        limit = min(len(buf), off + 0x400)
        while j < limit:
            if buf[j] == 0xE8:
                rel = struct.unpack_from("<i", buf, j + 1)[0]
                calls.append((va0 + j, va0 + j + 5 + rel))
            j += 1
        for at, tgt in calls:
            print("   0x%X  call 0x%X" % (at, tgt))
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""PE .pdata (x64 unwind) tablosundan fonksiyon sinirlarini bulur.

    python tools/ets2_re_pdata.py <exe> <va> [va ...]

Her VA icin: fonksiyonun baslangic/ bitis RVA'sini ve o fonksiyonun
cagirdigi tum adresleri listeler. Ayrica "hangi fonksiyon X'i cagirir"
sorusunu da cevaplar.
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
    pdata = next((s for s in secs if s["name"] == ".pdata"), None)
    text = next(s for s in secs if s["name"] == ".text")
    if not pdata:
        print(".pdata yok")
        return 1

    n = pdata["rsize"] // 12
    entries = []
    raw = pdata["raddr"]
    for i in range(n):
        beg, end, unwind = struct.unpack_from("<III", data, raw + i * 12)
        entries.append((base + beg, base + end, unwind))

    textbuf = data[text["raddr"]:text["raddr"] + text["rsize"]]
    va0 = base + text["vaddr"]

    for arg in sys.argv[2:]:
        va = int(arg, 16)
        hit = None
        for beg, end, unwind in entries:
            if beg <= va < end:
                hit = (beg, end)
                break
        if not hit:
            print("\n0x%X: .pdata'da kapsanan bir fonksiyon yok" % va)
            continue
        beg, end = hit
        print("\n=== 0x%X  fonksiyon 0x%X..0x%X (0x%X bayt) ===" %
              (va, beg, end, end - beg))
        i = beg - va0
        j = i
        while j < end - va0 - 5:
            if textbuf[j] == 0xE8:
                rel = struct.unpack_from("<i", textbuf, j + 1)[0]
                print("   0x%X  call 0x%X" % (va0 + j, va0 + j + 5 + rel))
            j += 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Hedefli kod taramasi: bir 4 baytık ofset deseninin .text icindeki tum
kullanimini (onceki ve sonraki talimatla birlikte) listeler.

    python tools/ets2_re_scan.py <exe> <offset_hex> [offset_hex ...]

Ornek (aktörün fizik gövde işaretçisi):
    python tools/ets2_re_scan.py eurotrucks2.exe 1E6A0

Ayrıca "call" hedeflerini de raporlar: verilen bir VA'yı hedefleyen
tum E8 cagrilarini listeler.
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

    if len(sys.argv) > 2 and sys.argv[2].startswith("call:"):
        targets = [int(x, 16) for x in sys.argv[2].split(":")[1].split(",")]
        for t in targets:
            hits = []
            for i in range(len(buf) - 5):
                if buf[i] == 0xE8:
                    rel = struct.unpack_from("<i", buf, i + 1)[0]
                    if va0 + i + 5 + rel == t:
                        hits.append(va0 + i)
            print("callers of 0x%X: %s" % (t, ", ".join("0x%X" % h for h in hits)))
        return 0

    for arg in sys.argv[2:]:
        off = int(arg, 16)
        needle = struct.pack("<I", off)
        print("\n=== offset 0x%X ===" % off)
        j = 0
        count = 0
        while True:
            i = buf.find(needle, j)
            if i < 0:
                break
            j = i + 1
            count += 1
            ctx = buf[max(0, i - 4):i + 8]
            print("  VA 0x%X   bytes %s" % (va0 + i, ctx.hex(" ")))
        print("  toplam: %d" % count)
    return 0


if __name__ == "__main__":
    sys.exit(main())

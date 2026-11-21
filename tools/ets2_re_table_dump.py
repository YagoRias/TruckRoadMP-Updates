#!/usr/bin/env python3
"""Bir .rdata tablosunu doker: her 8 baytlik girdiyi RVA olarak yorumlar
ve kod adresine mi veri adresine mi baktigini belirtir.

    python tools/ets2_re_table_dump.py <exe> <va> <count>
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


def read_cstr(data, secs, base, va):
    for s in secs:
        if s["vaddr"] <= va - base < s["vaddr"] + s["vsize"]:
            r = s["raddr"] + (va - base - s["vaddr"])
            e = data.find(b"\x00", r)
            if e < 0 or e - r > 200:
                return None
            return data[r:e].decode("latin1")
    return None


def main():
    path = sys.argv[1]
    va = int(sys.argv[2], 16)
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 16
    data = open(path, "rb").read()
    base, secs = parse_pe(data)
    text = next(s for s in secs if s["name"] == ".text")
    text_lo = base + text["vaddr"]
    text_hi = text_lo + text["vsize"]

    for i in range(count):
        at = va + i * 8
        raw = None
        for s in secs:
            if s["vaddr"] <= at - base < s["vaddr"] + s["vsize"]:
                raw = s["raddr"] + (at - base - s["vaddr"])
                break
        if raw is None:
            print("0x%X: <okunamadi>" % at)
            continue
        val = struct.unpack_from("<Q", data, raw)[0]
        note = ""
        if text_lo <= val < text_hi:
            note = "KOD  -> VA 0x%X" % (base + val)
        elif 0 < val < 0x10000000:
            cand = base + val
            st = read_cstr(data, secs, base, cand)
            note = "RVA? -> VA 0x%X" % cand
            if st and st.isprintable() and len(st) > 2:
                note += "  %r" % st[:60]
        print("0x%X: 0x%016X  %s" % (at, val, note))
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Romatik vtable adayi bulur: birbirine yakin (en fazla 1 bosluk) mutlak
kod adreslerinden olusan dizileri toplar ve hedef VA araliginda giris
içerenleri raporlar.

    python tools/ets2_re_vtables.py <exe> [rva_lo] [rva_hi]
"""
import struct
import sys

IMAGE_BASE = 0x140000000
TEXT_LO = 0x1000
TEXT_HI = 0x1E01C00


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
    lo = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x5D0000
    hi = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x5E0000
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    total_code = 0
    for s in secs:
        if s["name"] != ".rdata":
            continue
        buf = data[s["raddr"]:s["raddr"] + s["rsize"]]
        total_code = sum(1 for i in range(0, len(buf) - 8, 8)
                         if TEXT_LO <= struct.unpack_from("<Q", buf, i)[0] < TEXT_HI)
    print(".rdata'daki kod isaretcisi sayisi: %d" % total_code)

    # 8 baytlik adimla tum konumlari tara, kod olmayanlari da not et
    rdata = next(s for s in secs if s["name"] == ".rdata")
    buf = data[rdata["raddr"]:rdata["raddr"] + rdata["rsize"]]
    n = len(buf) // 8
    vals = struct.unpack_from("<%dQ" % n, buf, 0)
    iscode = [TEXT_LO <= v < TEXT_HI for v in vals]

    groups = []
    i = 0
    while i < n:
        if not iscode[i]:
            i += 1
            continue
        j = i
        last = i
        while j < n:
            if iscode[j]:
                last = j
            elif j - last > 1:
                break
            j += 1
        if last - i >= 3:
            groups.append((i, last))
        i = last + 1
    print("aday grup: %d" % len(groups))

    shown = 0
    for a, b in groups:
        hits = [(k, vals[k]) for k in range(a, b + 1) if lo <= vals[k] < hi]
        if not hits:
            continue
        shown += 1
        print("\n--- grup 0x%X..0x%X (%d giris) ---" %
              (base + rdata["vaddr"] + a * 8, base + rdata["vaddr"] + b * 8, b - a + 1))
        for k, v in hits:
            print("   slot %d (0x%X) -> 0x%X" % (k - a, base + rdata["vaddr"] + k * 8, base + v))
        if shown > 25:
            print("\n... daha fazla var")
            break
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Bir global degiskene (mov rcx/rax, [rip+disp]) erisen tum kodu tarar ve
kullanilan alan ofsetlerini (world state -> hangi ofsetler okunuyor) cikarir.

    python tools/ets2_re_worldmap.py <exe> <global_va>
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
    target = int(sys.argv[2], 16)
    data = open(path, "rb").read()
    base, secs = parse_pe(data)
    text = next(s for s in secs if s["name"] == ".text")
    buf = data[text["raddr"]:text["raddr"] + text["rsize"]]
    va0 = base + text["vaddr"]

    # REX.W + 8B + modrm(mod=00, rm=101) = mov reg, [rip+disp32]
    hits = []
    for i in range(len(buf) - 7):
        if buf[i] in (0x48, 0x4C) and buf[i + 1] == 0x8B and (buf[i + 2] & 0xC7) == 0x05:
            disp = struct.unpack_from("<i", buf, i + 3)[0]
            at = va0 + i
            if at + 7 + disp == target:
                hits.append((at, buf[i + 2] & 0x07, buf[i + 3 + 4]))
    print("global 0x%X icin %d referans" % (target, len(hits)))

    # Ofsetleri topla: global + ofset okuyan kodu bul
    offsets = {}
    for at, reg, _ in hits:
        # sonraki 12 bayt icinde [reg+disp] veya [reg+disp] okumasi ara
        for k in range(at - va0, min(at - va0 + 14, len(buf) - 7)):
            if buf[k] in (0x48, 0x4C) and buf[k + 1] == 0x8B:
                modrm = buf[k + 2]
                if (modrm & 0xC7) == 0x40 or (modrm & 0xC7) == 0x80 or (modrm & 0xC7) == 0x00:
                    d = struct.unpack_from("<i", buf, k + 3)[0]
                    if 0 <= d < 0x20000:
                        offsets.setdefault(d, []).append(va0 + k)
                        break
    print("\n=== alan ofsetleri (global + ofset) ===")
    for off in sorted(offsets):
        print("  +0x%04X   (%d kullanim, ilk: 0x%X)" % (off, len(offsets[off]), offsets[off][0]))
    return 0


if __name__ == "__main__":
    sys.exit(main())

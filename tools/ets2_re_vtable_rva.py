#!/usr/bin/env python3
"""32-bit RVA girdilerinden olusan SCS sanal-metot tablolarini doker.

    python tools/ets2_re_vtable_rva.py <exe> <va> <count>

Her u32 girdi icin:
  * kod adresine mi (RVA 0x1000..0x1E01C00) bakiyor
  * baska bir tablo girdisine mi bakiyor (tablo ici ofset)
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
    va = int(sys.argv[2], 16)
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 64
    data = open(path, "rb").read()
    base, secs = parse_pe(data)
    rdata = next(s for s in secs if s["name"] == ".rdata")

    def read_cstr(at_va):
        for s in secs:
            if s["vaddr"] <= at_va - base < s["vaddr"] + s["vsize"]:
                r = s["raddr"] + (at_va - base - s["vaddr"])
                e = data.find(b"\x00", r)
                if e < 0 or e - r > 120:
                    return None
                return data[r:e].decode("latin1")
        return None

    for i in range(count):
        at = va + i * 4
        off = rdata["raddr"] + (at - base - rdata["vaddr"])
        val = struct.unpack_from("<I", data, off)[0]
        note = ""
        if TEXT_LO <= val < TEXT_HI:
            note = "KOD  VA 0x%X" % (base + val)
        elif at - 0x10000 < val < at + 0x10000 and val != 0:
            note = "tablo ici ofset? (VA 0x%X)" % (base + val)
        else:
            s = read_cstr(base + val) if val else None
            if s and s.isprintable() and len(s) > 2:
                note = "metin? %r" % s[:50]
        print("+0x%04X  0x%08X  %s" % (i * 4, val, note))
    return 0


if __name__ == "__main__":
    sys.exit(main())

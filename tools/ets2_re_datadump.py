#!/usr/bin/env python3
"""
.data / .rdata bolgesini qword + string olarak okunakli dumper.

Kullanim:
    python ets2_re_datadump.py <binary.exe> <start_raw_hex> <length_hex>
"""
import sys
import struct

IMAGE_BASE = 0x140000000


def parse_pe(data):
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    coff = e_lfanew + 4
    num_sections = struct.unpack_from("<H", data, coff + 2)[0]
    opt_size = struct.unpack_from("<H", data, coff + 16)[0]
    opt = coff + 20
    image_base = struct.unpack_from("<Q", data, opt + 24)[0]
    sec_off = opt + opt_size
    sections = []
    for i in range(num_sections):
        o = sec_off + i * 40
        name = data[o:o + 8].rstrip(b"\x00").decode("ascii", "replace")
        vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", data, o + 8)
        sections.append(dict(name=name, vaddr=vaddr, vsize=vsize, raddr=raddr, rsize=rsize))
    return image_base, sections


def main():
    path = sys.argv[1]
    start = int(sys.argv[2], 16)
    length = int(sys.argv[3], 16)
    with open(path, "rb") as f:
        data = f.read()
    image_base, sections = parse_pe(data)

    def sec_for_raw(raw):
        for s in sections:
            if s["raddr"] <= raw < s["raddr"] + s["rsize"]:
                return s
        return None

    def read_cstr(raw):
        if raw is None or raw < 0 or raw + 8 > len(data):
            return None
        end = data.find(b"\x00", raw, raw + 200)
        if end < 0:
            return None
        s = data[raw:end]
        if not s or len(s) > 120:
            return None
        try:
            t = s.decode("ascii")
        except UnicodeDecodeError:
            return None
        if all(32 <= ord(c) < 127 for c in t):
            return t
        return None

    for raw in range(start, min(start + length, len(data)), 8):
        q = struct.unpack_from("<Q", data, raw)[0]
        s = sec_for_raw(raw)
        sec = s["name"] if s else "?"
        rva = (s["vaddr"] + (raw - s["raddr"])) if s else 0
        note = ""
        if IMAGE_BASE <= q < IMAGE_BASE + 0x4000000:
            tgt_raw = None
            for ss in sections:
                if ss["vaddr"] <= (q - IMAGE_BASE) < ss["vaddr"] + ss["rsize"]:
                    tgt_raw = ss["raddr"] + (q - IMAGE_BASE) - ss["vaddr"]
                    break
            st = read_cstr(tgt_raw) if tgt_raw is not None else None
            note = "-> 0x%X" % q
            if st:
                note += " \"%s\"" % st
        elif q and q < 0x100000000:
            note = "0x%X" % q
        print("raw 0x%06X (VA 0x%X) %-7s q=0x%016X %s" % (raw, image_base + rva, sec, q, note))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""
Genel xref tarayici: bir hedef VA'ya (veya RVA'ya) isaret eden tum referanslari bulur.

  (a) 8 baytlik mutlak isaretci (tum dosya)
  (b) .text icinde RIP-relative 4 baytlik disp referanslari (herhangi bir opcode)
  (c) 4 baytlik RVA referanslari (ilk 20)

Kullanim:
    python ets2_re_xref.py <binary.exe> <target_va_hex> [--ctx N] [--deep]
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


def raw_of(sections, image_base, va):
    rva = va - image_base
    for s in sections:
        if s["vaddr"] <= rva < s["vaddr"] + s["rsize"]:
            return s["raddr"] + (rva - s["vaddr"])
    return 0


def sec_name(sections, image_base, raw):
    for s in sections:
        if s["raddr"] <= raw < s["raddr"] + s["rsize"]:
            return s["name"]
    return "?"


def rip_refs(data, sections, image_base, tgt):
    text = next(s for s in sections if s["name"] == ".text")
    raw0, size = text["raddr"], text["rsize"]
    va0 = image_base + text["vaddr"]
    buf = data[raw0:raw0 + size]
    out = []
    unpack = struct.unpack_from
    for i in range(len(buf) - 4):
        disp = unpack("<i", buf, i)[0]
        if -0x1000000 < disp < 0x1000000 and va0 + i + 4 + disp == tgt:
            out.append(raw0 + i)
    return out


def dump(data, raw, ctx):
    lo = max(0, raw - ctx)
    hi = min(len(data), raw + ctx)
    chunk = data[lo:hi]
    hexs = chunk.hex(" ")
    print("      ctx[%d..%d]: %s" % (lo, hi, hexs))


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 1
    path = args[0]
    ctx = 48
    deep = False
    targets = []
    i = 1
    while i < len(args):
        if args[i] == "--ctx":
            ctx = int(args[i + 1]); i += 2
        elif args[i] == "--deep":
            deep = True; i += 1
        else:
            targets.append(int(args[i], 16)); i += 1

    with open(path, "rb") as f:
        data = f.read()
    image_base, sections = parse_pe(data)
    print("binary=%s size=%d base=0x%X" % (path, len(data), image_base))

    for tgt in targets:
        print("\n############ TARGET VA=0x%X ############" % tgt)
        pat = struct.pack("<Q", tgt)
        st = 0
        while True:
            p = data.find(pat, st)
            if p < 0:
                break
            st = p + 1
            print("[PTR8] raw=0x%X (%s)" % (p, sec_name(sections, image_base, p)))
            if deep:
                pva = image_base + (p - sections[0]["raddr"]) if False else None
                for s in sections:
                    if s["raddr"] <= p < s["raddr"] + s["rsize"]:
                        pva = image_base + s["vaddr"] + (p - s["raddr"])
                        break
                for site in rip_refs(data, sections, image_base, pva):
                    print("   [RIP->ptr] raw=0x%X" % site)
                    dump(data, site, ctx)
        for site in rip_refs(data, sections, image_base, tgt):
            print("[RIP] raw=0x%X" % site)
            dump(data, site, ctx)
        rva_pat = struct.pack("<I", (tgt - image_base) & 0xFFFFFFFF)
        st = 0
        cnt = 0
        while cnt < 10:
            p = data.find(rva_pat, st)
            if p < 0:
                break
            st = p + 1
            cnt += 1
            print("[RVA32] raw=0x%X (%s)" % (p, sec_name(sections, image_base, p)))
    return 0


if __name__ == "__main__":
    sys.exit(main())

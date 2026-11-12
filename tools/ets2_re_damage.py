#!/usr/bin/env python3
"""
ETS2/ATS binary RE yardimcisi.

Amaç: oyunun ic bellekteki hasar (wear) degerlerinin tutuldugu offset'leri bulmak.
Yontem: .rdata icindeki alan adi string'lerine (orn. "engine_wear") .text bolumundeki
RIP-relative LEA referanslarini (xref) bulup, cevresindeki offset immediatelerini raporlar.

Kullanim:
    python ets2_re_damage.py <binary.exe> <string1> [string2 ...]
"""
import sys
import struct

IMAGE_BASE = 0x140000000


def parse_pe(data):
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[e_lfanew:e_lfanew + 4] == b"PE\x00\x00", "not a PE file"
    coff = e_lfanew + 4
    num_sections = struct.unpack_from("<H", data, coff + 2)[0]
    opt_size = struct.unpack_from("<H", data, coff + 16)[0]
    opt = coff + 20
    magic = struct.unpack_from("<H", data, opt)[0]
    assert magic == 0x20B, "expected PE32+"
    image_base = struct.unpack_from("<Q", data, opt + 24)[0]
    sec_off = opt + opt_size
    sections = []
    for i in range(num_sections):
        o = sec_off + i * 40
        name = data[o:o + 8].rstrip(b"\x00").decode("ascii", "replace")
        vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", data, o + 8)
        sections.append(dict(name=name, vaddr=vaddr, vsize=vsize, raddr=raddr, rsize=rsize))
    return image_base, sections


def section_for(sections, va):
    for s in sections:
        if s["vaddr"] <= va < s["vaddr"] + max(s["vsize"], s["rsize"]):
            return s
    return None


def va_to_raw(sections, va):
    s = section_for(sections, va)
    if not s:
        return None
    return s["raddr"] + (va - s["vaddr"])


def raw_to_va(sections, raw, image_base=0):
    for s in sections:
        if s["raddr"] <= raw < s["raddr"] + s["rsize"]:
            return image_base + s["vaddr"] + (raw - s["raddr"])
    return None


def find_string(data, needle):
    hits = []
    pat = needle.encode("ascii") + b"\x00"
    start = 0
    while True:
        i = data.find(pat, start)
        if i < 0:
            break
        hits.append(i)
        start = i + 1
    return hits


def find_lea_xrefs(text_data, text_va, target_va):
    """RIP-relative LEA/MOV referanslarini bul -> [(site_va, kind)]"""
    out = []
    n = len(text_data)
    for i in range(n - 7):
        op = text_data[i]
        if op in (0x8D, 0x8B):  # lea / mov reg, [rip+disp]
            modrm = text_data[i + 1]
            if (modrm & 0xC7) == 0x05:
                disp = struct.unpack_from("<i", text_data, i + 2)[0]
                site = text_va + i
                tgt = site + 4 + disp
                if tgt == target_va:
                    out.append((site, "lea/mov rip-rel"))
        elif 0x40 <= op <= 0x4F:
            op2 = text_data[i + 1]
            if op2 in (0x8D, 0x8B):
                modrm = text_data[i + 2]
                if (modrm & 0xC7) == 0x05:
                    disp = struct.unpack_from("<i", text_data, i + 3)[0]
                    site = text_va + i
                    tgt = site + 7 + disp
                    if tgt == target_va:
                        out.append((site, "lea/mov rip-rel (rex)"))
    return out


def nearby_disps(data, site_raw, radius=64):
    """xref cevresindeki 'lea reg,[reg+disp32]' ve 'mov [reg+disp32],...' offset'lerini topla"""
    res = []
    start = max(0, site_raw - radius)
    end = min(len(data) - 8, site_raw + radius)
    for i in range(start, end):
        b = data[i]
        if b == 0x48 and data[i + 1] == 0x8D and (data[i + 2] & 0xC0) == 0x80:
            disp = struct.unpack_from("<i", data, i + 3)[0]
            res.append(("lea reg,[reg+0x%X]" % (disp & 0xFFFFFFFF), i))
        elif b == 0x48 and data[i + 1] == 0x89 and (data[i + 2] & 0xC0) == 0x80:
            disp = struct.unpack_from("<i", data, i + 3)[0]
            res.append(("mov [reg+0x%X],reg" % (disp & 0xFFFFFFFF), i))
        elif b == 0x0F and data[i + 1] == 0x11 and (data[i + 2] & 0xC0) == 0x80:
            disp = struct.unpack_from("<i", data, i + 3)[0]
            res.append(("movss [reg+0x%X],xmm" % (disp & 0xFFFFFFFF), i))
    return res


def find_pointer_refs(data, target_va):
    """dosya genelinde 8 baytlik mutlak isaretci referanslarini bul"""
    pat = struct.pack("<Q", target_va)
    out = []
    start = 0
    while True:
        i = data.find(pat, start)
        if i < 0:
            break
        out.append(i)
        start = i + 1
    return out


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    path = sys.argv[1]
    needles = sys.argv[2:]
    with open(path, "rb") as f:
        data = f.read()
    image_base, sections = parse_pe(data)
    print("binary: %s  size=%d  image_base=0x%X" % (path, len(data), image_base))
    for s in sections:
        if s["name"] in (".text", ".rdata", ".data"):
            print("  section %-8s VA=0x%X raw=0x%X rsize=0x%X" % (s["name"], s["vaddr"], s["raddr"], s["rsize"]))

    text = next(s for s in sections if s["name"] == ".text")
    text_data = data[text["raddr"]:text["raddr"] + text["rsize"]]
    text_va = image_base + text["vaddr"]

    for needle in needles:
        hits = find_string(data, needle)
        print("\n=== '%s' : %d hit ===" % (needle, len(hits)))
        for raw in hits:
            va = raw_to_va(sections, raw, image_base)
            sec = section_for(sections, va - image_base)
            print("  string raw=0x%X VA=0x%X (%s)" % (raw, va, sec["name"] if sec else "?"))
            xrefs = find_lea_xrefs(text_data, text_va, va)
            for site, kind in xrefs[:12]:
                site_raw = va_to_raw(sections, site)
                print("    XREF VA=0x%X raw=0x%X (%s)" % (site, site_raw, kind))
                ctx = data[max(0, site_raw - 48):site_raw + 48]
                print("      ctx: %s" % ctx.hex(" "))
                for desc, off in nearby_disps(data, site_raw):
                    print("        %-24s @raw 0x%X" % (desc, off))
            # pointer tablosu referanslari
            ptrs = find_pointer_refs(data, va)
            for p in ptrs:
                pva = raw_to_va(sections, p, image_base)
                psec = section_for(sections, pva - image_base)
                print("    PTR in %s raw=0x%X VA=0x%X" % (psec["name"] if psec else "?", p, pva))
                for site, kind in find_lea_xrefs(text_data, text_va, pva)[:12]:
                    site_raw = va_to_raw(sections, site)
                    print("      XREF(ptr) VA=0x%X raw=0x%X" % (site, site_raw))
                    ctx = data[max(0, site_raw - 64):site_raw + 64]
                    print("        ctx: %s" % ctx.hex(" "))
                    for desc, off in nearby_disps(data, site_raw):
                        print("          %-24s @raw 0x%X" % (desc, off))
                # pointer tablosunun kendisine xref (mov reg, imm64)
                for i in range(len(text_data) - 10):
                    if text_data[i] in (0x48, 0x4C) and text_data[i + 1] in (0xB8, 0xB9, 0xBA, 0xBB, 0xBC, 0xBD, 0xBE, 0xBF):
                        imm = struct.unpack_from("<Q", text_data, i + 2)[0]
                        if imm == pva:
                            site = text_va + i
                            site_raw = va_to_raw(sections, site)
                            print("      XREF(imm64) VA=0x%X raw=0x%X" % (site, site_raw))
                            ctx = data[max(0, site_raw - 64):site_raw + 64]
                            print("        ctx: %s" % ctx.hex(" "))
    return 0


if __name__ == "__main__":
    sys.exit(main())

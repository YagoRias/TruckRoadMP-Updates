#!/usr/bin/env python3
"""
Belirli bir offset grubuna (orn. node attribute offset'leri) dokunan float komutlarini bulur
ve fonksiyon bazinda kumeler.

Enkode edilen sekiller (SS/SSE):
  F3 0F 10 /r   movss xmm, m32      (yukleme)
  F3 0F 11 /r   movss m32, xmm      (yazma)
  0F 10 /r      movsd xmm, m64
  0F 11 /r      movsd m64, xmm
  F3 0F 58 /r   addss
  F3 0F 5E /r   divss
  F3 0F 5C /r   mulss
  0F 2E /r      ucomiss/ucomisd
  F3 0F 2A /r   cvtsi2ss

Kullanim:
    python ets2_re_find_off.py <binary.exe> 1A4,1A8,1AC [--window 512] [--min 3]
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
    args = sys.argv[1:]
    window = 512
    minhits = 3
    offs = []
    i = 1
    while i < len(args):
        if args[i] == "--window":
            window = int(args[i + 1]); i += 2
        elif args[i] == "--min":
            minhits = int(args[i + 1]); i += 2
        else:
            offs = [int(x, 16) for x in args[i].split(",")]; i += 1

    path = args[0]
    with open(path, "rb") as f:
        data = f.read()
    image_base, sections = parse_pe(data)
    text = next(s for s in sections if s["name"] == ".text")
    raw0, size = text["raddr"], text["rsize"]
    va0 = image_base + text["vaddr"]
    buf = data[raw0:raw0 + size]
    offset_set = set(offs)

    # opcode prefix -> (opcode len, extra prefix bytes)
    prefixes = [
        (b"\xF3\x0F\x10", "movss-load"),
        (b"\xF3\x0F\x11", "movss-store"),
        (b"\x0F\x10", "movsd-load"),
        (b"\x0F\x11", "movsd-store"),
        (b"\xF3\x0F\x58", "addss"),
        (b"\xF3\x0F\x5C", "mulss"),
        (b"\xF3\x0F\x5E", "divss"),
        (b"\xF3\x0F\x2A", "cvtsi2ss"),
        (b"\x0F\x2E", "ucomiss"),
    ]

    hits = []
    n = len(buf)
    for plen, name in prefixes:
        p = bytes(plen)
        j = 0
        while True:
            i = buf.find(p, j)
            if i < 0:
                break
            j = i + 1
            modrm_pos = i + len(p)
            if modrm_pos >= n:
                continue
            # REX prefix (opsiyonel) -> taban kayit secimi
            rex = 0
            base_pos = modrm_pos
            if i >= 1 and 0x40 <= buf[i - 1] <= 0x4F:
                rex = buf[i - 1]
                base_pos = modrm_pos - 1
            modrm = buf[modrm_pos]
            mod = (modrm >> 6) & 3
            rm = modrm & 7
            if mod != 2 or rm == 4:
                continue
            # rm==5: REX.B yoksa rbp (yigin) -> yoksay
            if rm == 5 and not (rex & 0x01):
                continue
            disp_pos = modrm_pos + 1
            if disp_pos + 4 > n:
                continue
            disp = struct.unpack_from("<i", buf, disp_pos)[0] & 0xFFFFFFFF
            if disp in offset_set:
                reg = ["rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi"][rm]
                if rex & 0x01:
                    reg = ["r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"][rm]
                hits.append((raw0 + i, disp, "%s [r%s+0x%X]" % (name, reg, disp), i))
    hits.sort()
    print("toplam eslesme: %d" % len(hits))

    # kumeleme: pencere icinde >= minhits farkli offset
    clusters = []
    cur = []
    for h in hits:
        if cur and h[0] - cur[-1][0] > window:
            clusters.append(cur)
            cur = []
        cur.append(h)
    if cur:
        clusters.append(cur)

    print("\n=== kume basina ===")
    for c in clusters:
        distinct = sorted(set(x[1] for x in c))
        if len(distinct) < minhits:
            continue
        print("\nKLUME raw 0x%X..0x%X (VA 0x%X) farkli offset: %s" % (
            c[0][0], c[-1][0], image_base + c[0][0] - raw0 + text["vaddr"],
            ", ".join("0x%X" % d for d in distinct)))
        for raw, disp, name, _ in c:
            print("   raw=0x%06X off=0x%-6X %s" % (raw, disp, name))
    return 0


if __name__ == "__main__":
    sys.exit(main())

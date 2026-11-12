#!/usr/bin/env python3
"""
Tek gecişli arama: .rdata icindeki aday stringleri bulur ve .text icindeki
RIP-relative referanslarini (dogru indeks ve genis disp filtresi ile) raporlar.

Kullanim:
    python ets2_re_xref2.py <binary.exe> <string1> [string2 ...]
"""
import struct
import sys

IMG = 0x140000000
TEXT_VA = 0x1000
TEXT_RAW = 0x400
TEXT_SIZE = 0x1DF0C00
RDATA_VA = 0x1DF2000
RDATA_RAW = 0x1DF1000
RDATA_SIZE = 0x948800


def main():
    path = sys.argv[1]
    needles = sys.argv[2:]
    with open(path, "rb") as f:
        data = f.read()

    targets = {}
    for needle in needles:
        pat = needle.encode("ascii") + b"\x00"
        start = RDATA_RAW
        while True:
            i = data.find(pat, start)
            if i < 0 or i >= RDATA_RAW + RDATA_SIZE:
                break
            start = i + 1
            va = IMG + RDATA_VA + (i - RDATA_RAW)
            targets.setdefault(va, needle)

    print("bulunan stringler: %d" % len(targets))
    for va, n in sorted(targets.items()):
        print("  %-28s VA=0x%X" % (n[:28], va))

    buf = data[TEXT_RAW:TEXT_RAW + TEXT_SIZE]
    va0 = IMG + TEXT_VA
    un = struct.unpack_from
    hits = {}
    for i in range(len(buf) - 4):
        disp = un("<i", buf, i)[0]
        if -0x70000000 < disp < 0x70000000:
            t = (va0 + i + 4 + disp) & 0xFFFFFFFFFFFFFFFF
            if t in targets:
                hits.setdefault(targets[t], []).append(va0 + i)

    print("\n--- xref ---")
    for name, lst in sorted(hits.items()):
        print("%-28s %s" % (name[:28], ", ".join("0x%X" % x for x in lst[:12])))


if __name__ == "__main__":
    main()

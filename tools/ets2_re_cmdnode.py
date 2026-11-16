"""Konsol komut d\u011f\u00fcm\u00fcn\u00fcn ger\u00e7ek yerle\u015fini \u00e7\u0131karir.

ETS2/ATS retail build'inde konsol komutlari bir **bagli liste** olarak durur:
  - liste basi: bir global (head pointer)
  - dugum: +0x00 sonraki dugum, +0x10 isim (const char*), +0x18 handler,
           +0x24 kuyruk/tip, +0x28 bayt bayrak
Bu arac:
  1) verilen bir VA'nin bir **isaretci olarak** .data icinde nerede durdugunu bulur
     (yani o isaretciyi tutan dugumu disari cikarir),
  2) bulunan dugumun etrafindaki baytlari yazar (hex + ASCII),
  3) istege bagli olarak bir adresin ham icerigini yazar.

Kullanim:
  python tools/ets2_re_cmdnode.py <exe> find <va> [...]      # isaretci konumunu bul
  python tools/ets2_re_cmdnode.py <exe> dump <va> [len]     # adresin ham icerigi
  python tools/ets2_re_cmdnode.py <exe> around <va> [len]   # isaretci + cevresi
"""
from __future__ import annotations

import sys
import struct

import pefile


def load(path: str):
    pe = pefile.PE(path, fast_load=True)
    regions = []
    for section in pe.sections:
        name = section.Name.rstrip(b"\x00").decode("ascii", "replace")
        va = pe.OPTIONAL_HEADER.ImageBase + section.VirtualAddress
        regions.append((name, va, section.SizeOfRawData, section.PointerToRawData,
                        section.Misc_VirtualSize))
    image_base = pe.OPTIONAL_HEADER.ImageBase
    return pe, regions, image_base


def region_of(regions, va):
    for name, start, raw_size, raw_ptr, vsize in regions:
        if start <= va < start + max(raw_size, vsize):
            return name, start, raw_ptr
    return None


def read_at(pe, regions, va, length):
    reg = region_of(regions, va)
    if reg is None:
        return None
    name, start, raw_ptr = reg
    offset = raw_ptr + (va - start)
    data = pe.__data__[offset:offset + length]
    return data if len(data) == length else None


def hexdump(data, base_va):
    lines = []
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        hexpart = " ".join(f"{b:02X}" for b in chunk)
        text = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        lines.append(f"  {base_va + i:016X}  {hexpart:<47}  |{text}|")
    return "\n".join(lines)


def find_pointer(pe, regions, target_va):
    """Hedef VA'yi tutan 8 baytlik isaretciyi tum bolumlerde ara."""
    needle = struct.pack("<Q", target_va)
    hits = []
    for name, start, raw_size, raw_ptr, vsize in regions:
        blob = pe.__data__[raw_ptr:raw_ptr + raw_size]
        pos = 0
        while True:
            idx = blob.find(needle, pos)
            if idx < 0:
                break
            hits.append((name, start + idx))
            pos = idx + 1
    return hits


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 1
    path = argv[1]
    cmd = argv[2]
    pe, regions, image_base = load(path)

    if cmd == "find":
        for raw in argv[3:]:
            va = int(raw, 0)
            hits = find_pointer(pe, regions, va)
            if not hits:
                print(f"0x{va:X}: isaretci bulunamadi")
                continue
            print(f"0x{va:X} adresini tutan isaretciler:")
            for name, hit in hits:
                print(f"   {name}  VA 0x{hit:X}   (dugum = isaretci - 0x{0:02X})")
        return 0

    if cmd == "dump":
        va = int(argv[3], 0)
        length = int(argv[4], 0) if len(argv) > 4 else 0x60
        data = read_at(pe, regions, va, length)
        if data is None:
            print(f"0x{va:X}: okunamadi")
            return 1
        print(f"0x{va:X} ({length} bayt):")
        print(hexdump(data, va))
        return 0

    if cmd == "str":
        # Bir metnin (NUL ile sonlanan) VA adresini bul.
        needle = argv[3].encode("ascii") + b"\x00"
        found = []
        for name, start, raw_size, raw_ptr, vsize in regions:
            blob = pe.__data__[raw_ptr:raw_ptr + raw_size]
            pos = 0
            while True:
                idx = blob.find(needle, pos)
                if idx < 0:
                    break
                found.append((name, start + idx))
                pos = idx + 1
        if not found:
            print(f"'{argv[3]}' bulunamadi")
            return 1
        for name, va in found:
            print(f"0x{va:X}  ({name})")
        return 0

    if cmd == "around":
        va = int(argv[3], 0)
        length = int(argv[4], 0) if len(argv) > 4 else 0x60
        hits = find_pointer(pe, regions, va)
        if not hits:
            print(f"0x{va:X}: isaretci bulunamadi")
            return 1
        for name, hit in hits:
            start = hit - 0x20
            data = read_at(pe, regions, start, length + 0x40)
            if data is None:
                continue
            print(f"=== isaretci 0x{hit:X} ({name}) ===")
            print(hexdump(data, start))
        return 0

    print(__doc__)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))

"""ETS2/ATS 'cheat' alt komut tablosunu listeler.

Tablo: .data icinde stride 0xA8, isim ptr +0x08, handler +0xA0.
Basi bulmak icin bilinen bir alt komutun ("load_truck") adresi kullanilir.

Kullanim:
  python ets2_re_cheats.py <binary.exe> [filtre]
"""
import sys, struct
from ets2_re_cmds import parse_pe, raw2va, va2raw, cstr


def find_string(data, secs, base, needle):
    pat = needle.encode("ascii") + b"\x00"
    out = []
    st = 0
    while True:
        i = data.find(pat, st)
        if i < 0:
            break
        st = i + 1
        va = raw2va(secs, base, i)
        if va:
            out.append(va)
    return out


def main():
    path = sys.argv[1]
    filt = sys.argv[2].lower() if len(sys.argv) > 2 else ""
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    anchor_names = ["load_truck", "load_trailer", "export_truck"]
    node = None
    for nm in anchor_names:
        for va in find_string(data, secs, base, nm):
            pat = struct.pack("<Q", va)
            st = 0
            while True:
                p = data.find(pat, st)
                if p < 0:
                    break
                st = p + 1
                if (p - 8) % 4 == 0:
                    node = p - 8
                    break
            if node is not None:
                break
        if node is not None:
            break

    if node is None:
        print("cheat tablosu bulunamadi")
        return

    print("cheat tablosu anchor raw=0x%X" % node)
    found = {}
    for k in range(-60, 60):
        off = node + k * 0xA8
        if off < 0 or off + 0xA8 > len(data):
            continue
        nm_va = struct.unpack_from("<Q", data, off + 0x08)[0]
        if nm_va < 0x140000000 or nm_va > 0x150000000:
            continue
        nm = cstr(data, nm_va, secs, base)
        if not nm or len(nm) > 40 or not (nm[0].isalpha() or nm[0] == "_"):
            continue
        handler = struct.unpack_from("<Q", data, off + 0xA0)[0]
        found[nm] = handler

    print("Toplam cheat: %d" % len(found))
    for nm in sorted(found):
        if filt and filt not in nm.lower():
            continue
        print("  cheat %-28s handler=0x%X" % (nm, found[nm]))


if __name__ == "__main__":
    main()

"""ETS2/ATS konsol komut tablosunu listeler (node stride 0x30, isim ptr +0x10).

Kullanim:
  python ets2_re_consolectable.py <binary.exe> [filtre]
"""
import sys, struct
from ets2_re_cmds import parse_pe, raw2va, va2raw, cstr


def main():
    path = sys.argv[1]
    filt = sys.argv[2].lower() if len(sys.argv) > 2 else ""
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    # "g_set_weather" adresinin pointer'ini bul -> dugum raw adresi
    pat = b"g_set_weather\x00"
    i = data.find(pat)
    if i < 0:
        print("g_set_weather bulunamadi")
        return
    name_va = raw2va(secs, base, i)
    p8 = struct.pack("<Q", name_va)
    node = None
    st = 0
    while True:
        p = data.find(p8, st)
        if p < 0:
            break
        st = p + 1
        node = p - 0x10
        break
    if node is None:
        print("komut tablosu bulunamadi")
        return

    print("komut tablosu anchor raw=0x%X" % node)
    found = {}
    for k in range(-2000, 2000):
        off = node + k * 0x30
        if off < 0 or off + 0x30 > len(data):
            continue
        nm_va = struct.unpack_from("<Q", data, off + 0x10)[0]
        if nm_va < 0x140000000 or nm_va > 0x150000000:
            continue
        nm = cstr(data, nm_va, secs, base)
        if not nm or len(nm) > 48 or not (nm[0].isalpha() or nm[0] == "_"):
            continue
        handler = struct.unpack_from("<Q", data, off + 0x18)[0]
        found[nm] = handler

    print("Toplam komut: %d" % len(found))
    for nm in sorted(found):
        if filt and filt not in nm.lower():
            continue
        print("  %-40s handler=0x%X" % (nm, found[nm]))


if __name__ == "__main__":
    main()

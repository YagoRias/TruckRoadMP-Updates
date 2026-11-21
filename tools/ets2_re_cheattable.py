"""ETS2/ATS: cheat ALT komut tablosunu (stride 0xA8) doker.

Oyunun "cheat" handler'i (0x1405B3460) bir alt komut dagiticisine atlar
(0x1405B3070). O dagitici, holder'daki argv[1]'i tablonun her girisinin
+0x08'deki ismiyle karsilastirir; eslesme yoksa "Unknown cheat '%s'" yazip
-3 doner.

Bu arac, statik kayit blogunu (0x1405B2400..) stride 0xA8 ile gezip isimleri
ve handler'lari listeler.

Kullanim:
  python ets2_re_cheattable.py <binary.exe> [baslangic_va] [adet]
"""
import sys

from ets2_re_cmds import parse_pe, va2raw, cstr


def main():
    path = sys.argv[1]
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    start = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x1405B2400
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 40

    stride = 0xA8
    print("tablo baslangici: 0x%X  stride: 0x%X" % (start, stride))
    for i in range(count):
        va = start + i * stride
        raw = va2raw(secs, base, va)
        if raw is None or raw + stride > len(data):
            break
        name_va = int.from_bytes(data[raw + 0x08:raw + 0x10], "little")
        handler = int.from_bytes(data[raw + 0xA0:raw + 0xA8], "little")
        if name_va == 0 and handler == 0:
            continue
        name = cstr(data, name_va, secs, base) if name_va else None
        print("  [%2d] va=0x%X  name=0x%X (%-24s)  handler=0x%X"
              % (i, va, name_va, repr(name) if name else "?", handler))


if __name__ == "__main__":
    main()

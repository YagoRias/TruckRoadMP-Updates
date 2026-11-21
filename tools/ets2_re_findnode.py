"""ETS2/ATS: bir komut/cvar DUĞUMUNU isminden bulur ve ham alanlarini doker.

Oyunun "game data token" tablosunda her kayit 0x30 adimlidir:

    +0x00  tip (0 = konsol komutu: sonraki dugum / tip etiketi)
    +0x08  (kullanilmiyor)
    +0x10  const char* isim
    +0x18  tip tanimi / handler
    +0x20  queue id
    +0x24  hash (dispatcher bunu karsilastirir)
    +0x28  bayt

Kullanim:
  python ets2_re_findnode.py <binary.exe> <isim> [isim2 ...]
"""
import sys
import struct

from ets2_re_cmds import parse_pe, va2raw, raw2va, cstr


def find_string(data, base, secs, needle):
    """Metnin tum VA adreslerini dondurur."""
    out = []
    pos = 0
    raw = needle.encode()
    while True:
        i = data.find(raw, pos)
        if i < 0:
            break
        # Tam eslesme (sonunda NUL olmali)
        if i + len(raw) < len(data) and data[i + len(raw)] == 0:
            va = raw2va(secs, base, i)
            if va:
                out.append(va)
        pos = i + 1
    return out


def main():
    path = sys.argv[1]
    names = sys.argv[2:]
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    for name in names:
        vas = find_string(data, base, secs, name)
        print("=== %s ===  (metin adresleri: %s)" % (name, ", ".join("0x%X" % v for v in vas)))
        for sva in vas:
            pat = struct.pack("<Q", sva)
            pos = 0
            while True:
                i = data.find(pat, pos)
                if i < 0:
                    break
                pos = i + 1
                rec_va = raw2va(secs, base, i)
                if rec_va is None:
                    continue
                rec_raw = va2raw(secs, base, rec_va - 0x10)
                if rec_raw is None:
                    continue
                f0, f1, f2, handler = struct.unpack_from("<QQQQ", data, rec_raw)
                queue, hash_value, flag = struct.unpack_from("<iIB", data, rec_raw + 0x20)
                print("   node va=0x%X  +0x00=0x%X  +0x08=0x%X  +0x10=0x%X  +0x18=0x%X  +0x20=%d  +0x24=%d  +0x28=%d"
                      % (rec_va, f0, f1, f2, handler, queue, hash_value, flag))
    return 0


if __name__ == "__main__":
    sys.exit(main())

"""ETS2/ATS 'cheat' alt komut tablosunu listeler.

Tablo yapisi: stride 0xA8, +0x08 = 0x98 baytlik INLINE isim (char dizisi),
+0xA0 = handler pointer. Bu yuzden isimler icin pointer aramak ise yaramaz.

Kullanim:
  python ets2_re_cheats2.py <binary.exe> [filtre]
"""
import sys, struct
from ets2_re_cmds import parse_pe, raw2va, va2raw


def main():
    path = sys.argv[1]
    filt = sys.argv[2].lower() if len(sys.argv) > 2 else ""
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    data_sec = [s for s in secs if s["name"] == ".data"][0]
    d_start = data_sec["raddr"]
    d_end = d_start + data_sec["rsize"]
    d_va0 = base + data_sec["vaddr"]

    found = {}
    # Tüm inline isimleri tara: 0x98 baytlik alanda NUL ile biten yazı.
    off = d_start
    while off < d_end:
        i = data.find(b"\x00", off)
        if i < 0 or i >= d_end:
            break
        # 0x98 baytlik alanın başlangıcını bulmak geriye doğru NUL'a kadar git
        j = i
        while j > off and data[j - 1] != 0:
            j -= 1
        name = data[j:i]
        if 3 <= len(name) <= 40 and all(32 <= c < 127 for c in name):
            field_start = j
            # Ad alanı 0x98 bayt olmalı: alanın başlangıcı % 8 hizalı ve
            # adın hemen ardında handler pointer var mı diye bakıyoruz.
            for cand in (field_start,):
                node = cand - 0x08
                if node < d_start or node + 0xA8 > d_end:
                    continue
                handler = struct.unpack_from("<Q", data, node + 0xA0)[0]
                if 0x140000000 < handler < 0x144000000:
                    found[name.decode("ascii")] = (handler, node, d_va0 + (node - d_start))
        off = i + 1

    print("Toplam cheat alt komutu: %d" % len(found))
    for nm in sorted(found):
        if filt and filt not in nm.lower():
            continue
        handler, node, va = found[nm]
        print("  cheat %-26s handler=0x%X node_raw=0x%X" % (nm, handler, node))


if __name__ == "__main__":
    main()

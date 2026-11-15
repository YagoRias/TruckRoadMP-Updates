"""SCS arşiv (.scs) dosya tablosunu okur.

Modern ETS2 / ATS arşivleri SCS'nin kendi konteyner formatını kullanir:
    "SCS#" + u32 version + "CITY" + ... + zlib(dosya tablosu) + zlib(veri)
Dosya tablosu, arsivdeki dosya yollarini (def/....sii vb.) listeler. Bu, oyunun
verisini AÇMAK icin gerekli olan sey: hangi tanimlar yerelde var?

Kullanim:
  python tools/scs_index.py <arsiv.scs> [filtre]
"""
import sys
import zlib


def read_file_table(path):
    """Arsivin dosya tablosunu (yol listesi) dondurur."""
    with open(path, "rb") as f:
        data = f.read(8 * 1024 * 1024)   # sadece basligi ve tabloyu oku
    if data[:4] != b"SCS#":
        raise SystemExit("SCS konteyneri degil: " + path)

    best = []
    for i in range(8, len(data) - 2):
        if data[i] != 0x78 or data[i + 1] not in (0x01, 0x5E, 0x9C, 0xDA):
            continue
        try:
            out = zlib.decompressobj().decompress(data[i:])
        except Exception:
            continue
        if len(out) < 32:
            continue
        names = parse_table(out)
        # Gercek tablo: isimler tam olarak tuketiyor ve hepsi tanim dosyasi.
        if not names or len(names) < 2:
            continue
        if not all(n.endswith((".sii", ".sui", ".pmd", ".pmc", ".tobj", ".png", ".ogg")) for n in names):
            continue
        if len(names) > len(best):
            best = names
        if len(best) > 50:
            break
    if not best:
        raise SystemExit("dosya tablosu bulunamadi: " + path)
    return best


def parse_table(raw):
    """Tabloyu dosya yollarina cevirir.

    Yapi:  u32 dosya_sayisi | sayi kadar u8 isim_uzunlugu | isimler birlestirilmis
    """
    import struct
    count = struct.unpack_from("<I", raw, 0)[0]
    if count == 0 or count > 200000:
        return []
    lengths = list(raw[4:4 + count])
    pos = 4 + count
    names = []
    for length in lengths:
        if length <= 0 or pos + length > len(raw):
            break
        names.append(raw[pos:pos + length].decode("utf-8", "replace"))
        pos += length
    return names


def main():
    path = sys.argv[1]
    filt = sys.argv[2].lower() if len(sys.argv) > 2 else ""
    names = read_file_table(path)
    print("toplam dosya: %d" % len(names))
    shown = 0
    for name in names:
        if filt and filt not in name.lower():
            continue
        print("  " + name)
        shown += 1
        if shown > 400:
            print("  ...")
            break


if __name__ == "__main__":
    main()

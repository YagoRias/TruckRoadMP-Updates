"""SCS arsivindeki tum dosya yollarini cikarir (def/... klasor agaci).

Kullanim:
  python tools/scs_paths.py <arsiv.scs> [filtre] > cikti.txt

SCS konteynerinin yapisi:
    "SCS#" + u32 surum + "CITY" + ... + zlib(dosya tablosu agaci)
Tabloda her dugum: u32 cocuk_sayisi | cocuk_sayisi kadar u8 isim_uzunlugu |
isimler birlestirilmis. Klasor adlari "/" ile baslar.
"""
import sys
import struct
import zlib


def collect_nodes(data):
    """Cozulen tum dugumleri (ad listesi) dondurur."""
    nodes = []
    for i in range(8, len(data) - 2):
        if data[i] != 0x78 or data[i + 1] not in (0x01, 0x5E, 0x9C, 0xDA):
            continue
        try:
            out = zlib.decompressobj().decompress(data[i:])
        except Exception:
            continue
        if len(out) < 8:
            continue
        count = struct.unpack_from("<I", out, 0)[0]
        if count == 0 or count > 100000:
            continue
        lengths = list(out[4:4 + count])
        if any(l == 0 for l in lengths):
            continue
        pos = 4 + count
        names = []
        ok = True
        for length in lengths:
            if pos + length > len(out):
                ok = False
                break
            names.append(out[pos:pos + length].decode("utf-8", "replace"))
            pos += length
        if not ok or pos != len(out):
            continue
        nodes.append((i, names))
    return nodes


def main():
    path = sys.argv[1]
    filt = sys.argv[2].lower() if len(sys.argv) > 2 else ""
    with open(path, "rb") as f:
        data = f.read(16 * 1024 * 1024)
    if data[:4] != b"SCS#":
        raise SystemExit("SCS konteyneri degil")

    nodes = collect_nodes(data)
    # Butun isimleri birlestir (yol oneki olmayanlar genelde dosya adlari).
    seen = set()
    out = []
    for _, names in nodes:
        for name in names:
            if name in seen:
                continue
            seen.add(name)
            if filt and filt not in name.lower():
                continue
            out.append(name)
    print("# %s  (%d dosya)" % (path, len(seen)))
    for name in out:
        print(name)


if __name__ == "__main__":
    main()

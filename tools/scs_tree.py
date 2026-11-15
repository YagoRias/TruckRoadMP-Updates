"""SCS arsivinin TAM yol agacini cikarir.

SCS konteyneri:
    "SCS#" + u32 surum + "CITY" + ... + zlib(dosya tablosu agaci) + zlib(veri)

Tablonun yapisi (dugum basina):
    u32 cocuk_sayisi
    cocuk_sayisi kadar u8 isim_uzunlugu
    isimler birlestirilmis
    "/" ile baslayan her isim bir ALT KLASORDUR ve onun duğumu hemen
    ardindan gelir (alt dugumler de ayni yapi).

Kullanim:
  python tools/scs_tree.py <arsiv.scs> [filtre]
"""
import sys
import struct
import zlib


def find_table_stream(data):
    """En buyuk tablo akisinin (offset, icerik) ciftini dondurur.

    Bir arsivde birden fazla dizin listesi vardir (her klasorun listesi ayri
    bir akista). Kok dugumu en buyuk olanidir - o yuzden en cok yol ureten
    akis secilir.
    """
    best = None
    best_count = 0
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
        if count == 0 or count > 200000:
            continue
        try:
            node, used = parse_node(out, 0)
        except Exception:
            continue
        if used != len(out):
            continue
        paths = []
        walk(node, "", paths)
        if len(paths) > best_count:
            best_count = len(paths)
            best = (i, out)
    if best is None:
        raise SystemExit("tablo akisi bulunamadi")
    return best


def parse_node(raw, pos):
    """(adlar, cocuklar), yeni_konum dondurur."""
    count = struct.unpack_from("<I", raw, pos)[0]
    pos += 4
    lengths = list(raw[pos:pos + count])
    pos += count
    names = []
    for length in lengths:
        if pos + length > len(raw):
            raise ValueError("ad kirpildi")
        names.append(raw[pos:pos + length].decode("utf-8", "replace"))
        pos += length

    children = {}
    for name in names:
        if not name.startswith("/"):
            continue
        child, pos = parse_node(raw, pos)
        children[name[1:]] = child
    return (names, children), pos


def walk(node, prefix, out):
    names, children = node
    for name in names:
        if name.startswith("/"):
            continue
        out.append(prefix + name)
    for folder, child in children.items():
        walk(child, prefix + "/" + folder + "/", out)


def main():
    path = sys.argv[1]
    filt = sys.argv[2].lower() if len(sys.argv) > 2 else ""
    with open(path, "rb") as f:
        data = f.read(24 * 1024 * 1024)
    if data[:4] != b"SCS#":
        raise SystemExit("SCS konteyneri degil")

    _, raw = find_table_stream(data)
    root, used = parse_node(raw, 0)
    paths = []
    walk(root, "", paths)

    print("# %s  (%d yol, tablo %d bayt)" % (path, len(paths), used))
    for p in paths:
        if filt and filt not in p.lower():
            continue
        print(p)


if __name__ == "__main__":
    main()

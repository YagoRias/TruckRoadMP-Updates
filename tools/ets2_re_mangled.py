"""ETS2/ATS: .rdata/.data icindeki MSVC mangled isimleri anahtar kelimelere gore
listeler.

Motorun sinif/method adlari bazi yerlerde assert mesajlarinin yaninda mangled
sekilde durur. Bu, aranan API'nin kapisini acar.

Kullanim:
  python ets2_re_mangled.py <binary.exe> [anahtar_kelime ...]
"""
import sys
import struct

from ets2_re_cmds import parse_pe, va2raw, raw2va


def main():
    path = sys.argv[1]
    keywords = [k.lower() for k in sys.argv[2:]]
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    hits = []
    # Mangled isimler '?' ile baslar ve 'prism@@' ile biter.
    for s in secs:
        if s["name"] not in (".rdata", ".data"):
            continue
        raw = s["raddr"]
        size = s["rsize"]
        buf = data[raw:raw + size]
        pos = 0
        while True:
            i = buf.find(b"?", pos)
            if i < 0:
                break
            pos = i + 1
            # Sonuna kadar oku (NUL'a kadar).
            end = buf.find(b"\x00", i)
            if end < 0:
                break
            if end - i > 400:
                continue
            try:
                text = buf[i:end].decode("ascii")
            except UnicodeDecodeError:
                continue
            # Motorun kendi siniflari "prism" ad alaninda.
            if "@prism@@" not in text:
                continue
            low = text.lower()
            if keywords and not any(k in low for k in keywords):
                continue
            va = base + s["vaddr"] + i
            hits.append((va, text))

    print("%d mangled isim bulundu" % len(hits))
    for va, text in hits:
        print("  0x%X  %s" % (va, text))
    return 0


if __name__ == "__main__":
    sys.exit(main())

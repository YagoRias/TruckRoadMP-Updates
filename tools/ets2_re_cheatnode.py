"""ETS2/ATS: "cheat" komutunun TABLOLARINI ve handler imzasini arar.

Kullanim:
  python ets2_re_cheatnode.py <binary.exe>

Cikti:
  * "cheat" adinin gosterildigi tum 0x30-stride tablolar (ve her birinin
    komut sayisi, "cheat" dugumu ve handler adresi)
  * handler fonksiyonunun prologu (cagirma konvansiyonu icin)
"""
import sys, struct
from ets2_re_cmds import parse_pe, raw2va, va2raw, cstr


def find_all(data, needle):
    out = []
    pos = 0
    while True:
        i = data.find(needle, pos)
        if i < 0:
            break
        out.append(i)
        pos = i + 1
    return out


def dump_node(data, base, secs, off):
    """Bir 0x30-stride dugumu okur."""
    type_id = struct.unpack_from("<I", data, off + 0x00)[0]
    name_va = struct.unpack_from("<Q", data, off + 0x10)[0]
    handler = struct.unpack_from("<Q", data, off + 0x18)[0]
    queue = struct.unpack_from("<I", data, off + 0x20)[0]
    name = ""
    if 0x140000000 <= name_va <= 0x150000000:
        name = cstr(data, name_va, secs, base)
    return type_id, name, handler, queue


def main():
    path = sys.argv[1]
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    print("binary: %s  (%d bayt)" % (path, len(data)))
    print("image base = 0x%X" % base)

    # 1) "cheat" adinin tum kopyalari
    hits = find_all(data, b"cheat\x00")
    print("\n'cheat' dizgeleri:")
    for h in hits:
        print("  raw=0x%X  va=0x%X" % (h, raw2va(secs, base, h)))

    # 2) "cheat" adresine isaret eden 8 baytlik pointer'lar
    print("\n'cheat' isaret eden pointer'lar (node adaylari):")
    for h in hits:
        va = raw2va(secs, base, h)
        pat = struct.pack("<Q", va)
        for p in find_all(data, pat):
            node = p - 0x10
            if node < 0:
                continue
            type_id, name, handler, queue = dump_node(data, base, secs, node)
            print("  raw=0x%X  node=raw-0x10 (raw=0x%X)  type=0x%X  name=[%s]  handler=0x%X  queue=%d"
                  % (p, node, type_id, name, handler, queue))

            # Tablonun komsu dugumleri: ayni adres tablosunda "cheat" var mi?
            names = []
            for k in range(-6, 7):
                off = node + k * 0x30
                if off < 0 or off + 0x30 > len(data):
                    continue
                _, nm, hd, q = dump_node(data, base, secs, off)
                names.append((k, nm, hd, q))
            print("      komsular:")
            for k, nm, hd, q in names:
                mark = "  <<<" if nm == "cheat" else ""
                print("        %+3d  %-34s handler=0x%X queue=%d%s" % (k, nm or "-", hd, q, mark))

            # 2) handler prologu
            if handler and 0x140000000 <= handler <= 0x150000000:
                hoff = va2raw(secs, base, handler)
                if 0 <= hoff < len(data):
                    pro = data[hoff:hoff + 48]
                    print("      handler prologu (raw=0x%X):" % hoff)
                    print("        " + " ".join("%02X" % b for b in pro))


if __name__ == "__main__":
    main()

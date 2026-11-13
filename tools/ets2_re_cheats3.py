"""ETS2/ATS 'cheat' alt komut tablosunu .data icinden listeler.

Tablo: stride 0xA8, +0x08 = std::string (MSVC SSO: 16 bayt inline veri +
size + capacity), +0xA0 = handler pointer.
Adlar std::string olarak KOPYALANDIGI icin .rdata'ya pointer yoktur; bu
yuzden isim .data icinde inline olarak aranir.

Kullanim:
  python ets2_re_cheats3.py <binary.exe> [filtre]
"""
import sys, struct, re
from ets2_re_cmds import parse_pe, raw2va, va2raw

STRIDE = 0xA8
NAME_OFF = 0x08
HANDLER_OFF = 0xA0


def read_name(data, off):
    """std::string (MSVC): +0 data[16], +0x10 size, +0x18 capacity."""
    size = struct.unpack_from("<Q", data, off + 0x10)[0]
    if not (0 < size < 64):
        return None
    buf = data[off:off + 16]
    chars = buf[:size]
    try:
        s = chars.decode("ascii")
    except UnicodeDecodeError:
        return None
    if not all(32 <= ord(c) < 127 for c in s):
        return None
    return s


def main():
    path = sys.argv[1]
    filt = sys.argv[2].lower() if len(sys.argv) > 2 else ""
    data = open(path, "rb").read()
    base, secs = parse_pe(data)
    data_sec = [s for s in secs if s["name"] == ".data"][0]
    d0 = data_sec["raddr"]
    d1 = d0 + data_sec["rsize"]

    # "export_truck" gibi bilinen bir ad ile tabloyu bul
    anchor = data.find(b"export_truck\x00", d0, d1)
    if anchor < 0:
        print("anchor bulunamadi")
        return
    entry = anchor - NAME_OFF
    handler = struct.unpack_from("<Q", data, entry + HANDLER_OFF)[0]
    print("anchor entry raw=0x%X handler=0x%X" % (entry, handler))

    found = {}
    # Tablo iki yone de 0xA8 adimla taranir.
    for k in range(-80, 80):
        off = entry + k * STRIDE
        if off < d0 or off + STRIDE > d1:
            continue
        nm = read_name(data, off + NAME_OFF)
        if not nm:
            continue
        h = struct.unpack_from("<Q", data, off + HANDLER_OFF)[0]
        if not (0x140000000 < h < 0x144000000):
            continue
        found[nm] = (h, off, base + data_sec["vaddr"] + (off - d0))

    print("Toplam cheat alt komutu: %d" % len(found))
    for nm in sorted(found):
        if filt and filt not in nm.lower():
            continue
        h, off, va = found[nm]
        print("  cheat %-24s handler=0x%X  entry_raw=0x%X  entry_va=0x%X" % (nm, h, off, va))


if __name__ == "__main__":
    main()

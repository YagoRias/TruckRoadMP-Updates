"""ETS2/ATS: verilen bir ADRESE (ornegin bir .data globali) RIP-relative
referans veren kodu bulur.

Capstone ile butun .text'i cozmek yerine ham bayt taramasi yapilir: .text
icinde veri adalari oldugu icin capstone dongusu bazen yarida kesilir.

Kullanim:
  python ets2_re_findaddr.py <binary.exe> <adres_hex> [adres_hex2 ...]
"""
import sys
import struct

from ets2_re_cmds import parse_pe

# RIP-relative adres alan 32 bit disp ile kodlanmis opcodes
RIP_OPCODES = (0x8B, 0x89, 0x8D, 0xC7, 0x03, 0x39, 0x3B, 0x01, 0x29, 0x31, 0x09)


def main():
    path = sys.argv[1]
    targets = set(int(a, 16) for a in sys.argv[2:])
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    for s in secs:
        if s["name"] != ".text":
            continue
        buf = data[s["raddr"]:s["raddr"] + s["rsize"]]
        base_va = base + s["vaddr"]
        n = len(buf)
        for i in range(n - 6):
            j = i
            if 0x40 <= buf[j] <= 0x4F:
                j += 1
            if j + 6 > n:
                continue
            op = buf[j]
            if op not in RIP_OPCODES:
                continue
            modrm = buf[j + 1]
            if (modrm & 0xC7) != 0x05:      # mod == 00, rm == 101 (RIP-relative)
                continue
            disp = struct.unpack_from("<i", buf, j + 2)[0]
            ins_len = (j - i) + 2 + 4
            target = base_va + i + ins_len + disp
            if target in targets:
                rex = buf[i] if (0x40 <= buf[i] <= 0x4F) else 0
                print("0x%X  op=%02X rex=%02X modrm=%02X  -> 0x%X" % (base_va + i, op, rex, modrm, target))
    return 0


if __name__ == "__main__":
    sys.exit(main())

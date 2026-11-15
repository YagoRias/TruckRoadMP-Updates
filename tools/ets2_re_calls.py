"""Bir VA araligindaki cagri (E8) ve RIP-adreslerini listeler.

    python tools/ets2_re_calls.py <exe> <start_va_hex> <end_va_hex>

Her cagri icin hedef adresi ve cagrinin kendisine olan geri ofseti yazilir
(geri ofset, cagiran fonksiyonun icinde "bu cagri nerede" sorusunu cevaplar).
"""
import struct
import sys


def load(path):
    data = open(path, "rb").read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    optsz = struct.unpack_from("<H", data, pe + 20)[0]
    magic = struct.unpack_from("<H", data, pe + 24)[0]
    base = (struct.unpack_from("<Q", data, pe + 24 + 24)[0] if magic == 0x20B
            else struct.unpack_from("<I", data, pe + 24 + 28)[0])
    secs = []
    off = pe + 24 + optsz
    for i in range(nsec):
        s = data[off + i * 40:off + i * 40 + 40]
        vsz, va, rsz, rp = struct.unpack_from("<IIII", s, 8)
        ch = struct.unpack_from("<I", s, 36)[0]
        secs.append((s[0:8].rstrip(b"\x00").decode("latin1"), va, vsz, rp, rsz,
                     bool(ch & 0x20000000)))
    return data, base, secs


def main():
    path = sys.argv[1]
    start = int(sys.argv[2], 16)
    end = int(sys.argv[3], 16)
    data, base, secs = load(path)

    def raw2va(r):
        for _n, sva, _vsz, rp, rsz, _ex in secs:
            if rp <= r < rp + rsz:
                return base + sva + (r - rp)
        return None

    def va2raw(va):
        for _n, sva, vsz, rp, rsz, _ex in secs:
            if sva <= va - base < sva + max(vsz, rsz):
                return rp + (va - base - sva)
        return None

    raw = va2raw(start)
    code = data[raw:raw + (end - start)]
    for i in range(len(code) - 5):
        va_i = start + i
        if code[i] == 0xE8:
            disp = struct.unpack_from("<i", code, i + 1)[0]
            print("  0x%X  call 0x%X" % (va_i, va_i + 5 + disp))
        elif code[i] == 0xE9:
            disp = struct.unpack_from("<i", code, i + 1)[0]
            print("  0x%X  jmp  0x%X" % (va_i, va_i + 5 + disp))
        elif code[i] in (0x48, 0x4C) and i + 6 < len(code) and code[i + 1] in (0x8D, 0x8B):
            modrm = code[i + 2]
            if (modrm & 0xC7) == 0x05:
                disp = struct.unpack_from("<i", code, i + 3)[0]
                print("  0x%X  lea/mov rip -> 0x%X" % (va_i, va_i + 7 + disp))
    return 0


if __name__ == "__main__":
    sys.exit(main())

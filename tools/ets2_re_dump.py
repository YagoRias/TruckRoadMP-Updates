"""ETS2/ATS: bir fonksiyonun kodunu ve cagri yollarini dokundurur.

Kullanim:
  python ets2_re_dump.py <binary.exe> <VA_hex> [bayt_sayisi]
"""
import sys, struct
from ets2_re_cmds import parse_pe, raw2va, va2raw


def main():
    path = sys.argv[1]
    va = int(sys.argv[2], 16)
    length = int(sys.argv[3]) if len(sys.argv) > 3 else 160

    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    raw = va2raw(secs, base, va)
    if raw is None or raw < 0 or raw + length > len(data):
        print("VA 0x%X dosyada bulunamadi" % va)
        return

    code = data[raw:raw + length]
    print("VA 0x%X  raw=0x%X  (%d bayt)" % (va, raw, length))
    for off in range(0, len(code), 16):
        chunk = code[off:off + 16]
        hexs = " ".join("%02X" % b for b in chunk)
        print("  +%04X  %s" % (off, hexs))

    # "E8 <rel32>" cagrilarini ve "lea reg,[rip+disp]" adreslerini isaretle.
    print("\n--- cagri (E8) ve RIP-adresleri ---")
    for i in range(len(code) - 5):
        if code[i] == 0xE8:
            disp = struct.unpack_from("<i", code, i + 1)[0]
            target = va + i + 5 + disp
            print("  +%04X  call 0x%X" % (i, target))
        if code[i] == 0x48 and i + 6 < len(code) and code[i+1] in (0x8D, 0x8B):
            modrm = code[i+2]
            if (modrm & 0xC7) == 0x05:          # [rip+disp32]
                disp = struct.unpack_from("<i", code, i + 3)[0]
                target = va + i + 7 + disp
                print("  +%04X  lea/mov rip+ -> 0x%X" % (i, target))
        if code[i] == 0x8B and i + 5 < len(code) and (code[i+1] & 0xC7) == 0x05:
            disp = struct.unpack_from("<i", code, i + 2)[0]
            target = va + i + 6 + disp
            print("  +%04X  mov reg, [rip+0x%X] -> 0x%X" % (i, disp & 0xFFFFFFFF, target))


if __name__ == "__main__":
    main()

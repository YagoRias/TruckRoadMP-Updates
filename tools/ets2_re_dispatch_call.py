"""ETS2/ATS: konsol dispatcher'inin bir komut handler'ini NASIL cagirdigini gosterir.

Kullanim:
  python ets2_re_dispatch_call.py <binary.exe>
"""
import sys, struct
from ets2_re_cmds import parse_pe, raw2va, va2raw


def main():
    path = sys.argv[1]
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    # Konsol dispatcher imzasi (RE notlari): RVA 0x1E7F80
    pat = bytes.fromhex("48894C2408" "55415441" "55488D" "AC2400F4FFFF")
    hits = []
    pos = 0
    while True:
        i = data.find(pat, pos)
        if i < 0:
            break
        hits.append(i)
        pos = i + 1
    print("dispatcher imzasi: %d eslesme" % len(hits))
    for h in hits:
        va = raw2va(secs, base, h)
        print("  raw=0x%X  va=0x%X" % (h, va))
        # 1400 bayt ileriyi dok
        code = data[h:h + 1400]
        print("  --- kod (1400 bayt) ---")
        for off in range(0, len(code), 16):
            chunk = code[off:off + 16]
            hexs = " ".join("%02X" % b for b in chunk)
            print("   +%04X  %s" % (off, hexs))
            # "call [reg+18h]" aramasi
            for i in range(len(chunk) - 3):
                if chunk[i] == 0xFF and (chunk[i + 1] & 0x38) == 0x10:
                    mod = (chunk[i + 1] >> 6) & 3
                    rm = chunk[i + 1] & 7
                    disp = chunk[i + 2]
                    names = {0: "rax", 1: "rcx", 2: "rdx", 3: "rbx", 4: "rsp", 5: "rbp", 6: "rsi", 7: "rdi"}
                    if mod == 1 and disp == 0x18:
                        print("        >>> call [%s+0x18]  (handler cagrisi, off=+%d)" % (names.get(rm, "?"), off + i))


if __name__ == "__main__":
    main()

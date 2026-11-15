"""ETS2/ATS: belirli bir fonksiyonun TUM cagri yerlerini bulur.

Kullanim:
  python ets2_re_findcalls.py <binary.exe> <VA_hex> [VA_hex ...]
"""
import sys, struct
from ets2_re_cmds import parse_pe, va2raw


def main():
    path = sys.argv[1]
    targets = set()
    for arg in sys.argv[2:]:
        targets.add(int(arg, 16))

    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    text = None
    for s in secs:
        if s["name"] == ".text":
            text = s
            break
    if not text:
        print(".text bulunamadi")
        return

    start = base + text["vaddr"]
    size = text["vsize"]
    raw = va2raw(secs, base, base + text["vaddr"])
    if raw is None:
        print(".text okunamadi")
        return
    blob = data[raw:raw + size]

    hits = 0
    for i in range(len(blob) - 5):
        if blob[i] != 0xE8:
            continue
        disp = struct.unpack_from("<i", blob, i + 1)[0]
        t = start + i + 5 + disp
        if t in targets:
            hits += 1
            before = blob[max(0, i - 28):i]
            setup = " ".join("%02X" % b for b in before)
            print("cagri 0x%X -> 0x%X\n   onceki baytlar: %s" % (start + i, t, setup))
    if hits == 0:
        print("bulunamadi")


if __name__ == "__main__":
    main()

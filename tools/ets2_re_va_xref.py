"""Verilen VA'ya RIP-relative referans veren tum .text noktalarini bulur.

Kullanim:
  python ets2_re_va_xref.py <binary.exe> <VA1> [VA2 ...]
"""
import sys, struct, subprocess, os
from ets2_re_cmds import parse_pe

OBJDUMP = r"C:\Users\demir\AppData\Local\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.MSVCRT.LLVM_Microsoft.Winget.Source_8wekyb3d8bbwe\mingw64\bin\llvm-objdump.exe"


def main():
    path = sys.argv[1]
    targets = set(int(x, 16) for x in sys.argv[2:])
    data = open(path, "rb").read()
    base, secs = parse_pe(data)
    text = [s for s in secs if s["name"] == ".text"][0]

    hits = {}
    buf = data[text["raddr"]:text["raddr"] + text["rsize"]]
    va0 = base + text["vaddr"]
    un = struct.unpack_from
    for i in range(len(buf) - 4):
        disp = un("<i", buf, i)[0]
        if not (-0x70000000 < disp < 0x70000000):
            continue
        t = (va0 + i + 4 + disp) & 0xFFFFFFFFFFFFFFFF
        if t in targets:
            hits.setdefault(t, []).append(va0 + i)

    for t in sorted(targets):
        lst = sorted(set(hits.get(t, [])))
        # dogrudan cagri (E8 rel32) siteleri
        calls = []
        for i in range(len(buf) - 5):
            if buf[i] != 0xE8:
                continue
            disp = un("<i", buf, i + 1)[0]
            if (va0 + i + 5 + disp) & 0xFFFFFFFFFFFFFFFF in targets:
                calls.append(va0 + i)
        if calls:
            lst = sorted(set(lst + calls))
        print("=== hedef 0x%X : %d referans (%d call) ===" % (t, len(lst), len(calls)))
        for x in lst[:40]:
            print("   xref @ 0x%X   bytes=%s" % (x, " ".join("%02X" % b for b in buf[x - va0 - 3:x - va0 + 4])))
        print()

    if hits and os.path.exists(OBJDUMP):
        allsites = sorted(set(v for lst in hits.values() for v in lst))
        # her referansin etrafinda 40 bayt disassembly
        for x in allsites[:20]:
            start = max(va0, x - 32)
            end = x + 24
            print("--- 0x%X civari ---" % x)
            out = subprocess.run([OBJDUMP, "-d", "--start-address=0x%X" % start, "--stop-address=0x%X" % end, path],
                                 capture_output=True, text=True).stdout
            for line in out.splitlines():
                if ":" in line and line.strip().startswith("14"):
                    print("   " + line.strip())


if __name__ == "__main__":
    main()

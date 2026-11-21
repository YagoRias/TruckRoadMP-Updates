"""ETS2/ATS: .rdata/.data icindeki bir metni bulur ve ona RIP-relative
referans veren kodu listeler.

Kullanim:
  python ets2_re_findstr.py <binary.exe> <metin> [arama_va]
"""
import sys
import struct

from capstone import Cs, CS_ARCH_X86, CS_MODE_64
from capstone.x86 import X86_OP_MEM, X86_REG_RIP

from ets2_re_cmds import parse_pe, va2raw, raw2va


def main():
    path = sys.argv[1]
    needle = sys.argv[2].encode()
    data = open(path, "rb").read()
    base, secs = parse_pe(data)

    # 1) metnin kendisini bul
    hits = []
    pos = 0
    while True:
        i = data.find(needle, pos)
        if i < 0:
            break
        va = raw2va(secs, base, i)
        if va:
            hits.append((i, va))
        pos = i + 1
    print("'%s' icin %d aday:" % (needle.decode(), len(hits)))
    for raw, va in hits:
        print("   raw=0x%X va=0x%X" % (raw, va))

    if not hits:
        return 1

    targets = {va for _, va in hits}

    # 2) .text icinde bu adreslere RIP-relative referans veren kod
    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = True
    found = []
    for s in secs:
        if s["name"] != ".text":
            continue
        raw = s["raddr"]
        size = s["rsize"]
        code = data[raw:raw + size]
        base_va = base + s["vaddr"]
        for ins in md.disasm(code, base_va):
            for op in ins.operands:
                if op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP:
                    tgt = ins.address + ins.size + op.mem.disp
                    if tgt in targets:
                        found.append((ins.address, ins.mnemonic, ins.op_str, tgt))
    print("\n%d referans:" % len(found))
    for addr, mn, ops, tgt in found:
        print("   0x%X  %s %s   -> 0x%X" % (addr, mn, ops, tgt))
    return 0


if __name__ == "__main__":
    sys.exit(main())

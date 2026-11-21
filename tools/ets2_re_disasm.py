"""ETS2/ATS: capstone ile VA araligini coz, RIP-relative referanslari cozumle.

Kullanim:
  python ets2_re_disasm.py <binary.exe> <va_hex> [length] [--strings]

Ornek:
  python ets2_re_disasm.py eurotrucks2.exe 0x1401E7FC0 0x400 --strings
"""
import sys
import struct

from capstone import Cs, CS_ARCH_X86, CS_MODE_64
from capstone.x86 import X86_OP_MEM, X86_OP_IMM, X86_REG_RIP

from ets2_re_cmds import parse_pe, va2raw, cstr


class Image:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        self.base, self.secs = parse_pe(self.data)

    def read(self, va, size):
        raw = va2raw(self.secs, self.base, va)
        if raw is None:
            return None
        if raw + size > len(self.data):
            return None
        return self.data[raw:raw + size]

    def cstr(self, va):
        return cstr(self.data, va, self.secs, self.base)


def rel_target(ins, img):
    """RIP-relative bir operandin gercek adresini dondurur."""
    for op in ins.operands:
        if op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP:
            return ins.address + ins.size + op.mem.disp
    return None


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    show_strings = "--strings" in sys.argv
    if len(args) < 2:
        print(__doc__)
        return 1

    img = Image(args[0])
    va = int(args[1], 16)
    length = int(args[2], 16) if len(args) > 2 else 0x200

    code = img.read(va, length)
    if code is None:
        print("VA 0x%X okunamadi" % va)
        return 1

    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = True

    for ins in md.disasm(code, va):
        extra = ""
        target = rel_target(ins, img)
        if target is not None:
            # .rdata / .data icindeki bir adrese mi bakiyor?
            s = img.cstr(target)
            if s and len(s) < 80:
                extra = '  ; "%s"' % s
            else:
                extra = "  ; -> 0x%X" % target
        for op in ins.operands:
            if op.type == X86_OP_IMM:
                imm = op.imm
                if 0x140000000 <= imm < 0x150000000:
                    s = img.cstr(imm)
                    if s and len(s) < 80:
                        extra += '  ; imm "%s"' % s
                    else:
                        extra += "  ; imm 0x%X" % imm
        print("%016X  %-28s %-40s%s" % (ins.address, ins.bytes.hex(" "),
                                        "%s %s" % (ins.mnemonic, ins.op_str), extra))
    return 0


if __name__ == "__main__":
    sys.exit(main())

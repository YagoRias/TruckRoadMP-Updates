"""RTTI ile bir sinifin vtable'ini bulur (x64 MSVC).

    python tools/rtti_vtable.py <exe> <mangled_type_name>

Zincir:
    .?AV<sinif>@<ns>@@            -> TypeDescriptor.spelling (offset 0x10)
    TypeDescriptor                -> CompleteObjectLocator.pTypeDescriptor (offset 0x0C)
    CompleteObjectLocator         -> vtable (vtable[-1] = COL adresi)

Sonra vtable'in her slotu icin: adres bir "assert stub" mi (stub imzasi) yoksa
gercek bir implementasyon mu, yazdirilir.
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


def raw2va(secs, base, r):
    for _n, sva, _vsz, rp, rsz, _ex in secs:
        if rp <= r < rp + rsz:
            return base + sva + (r - rp)
    return None


def va2raw(secs, base, va):
    for _n, sva, vsz, rp, rsz, _ex in secs:
        if sva <= va - base < sva + max(vsz, rsz):
            return rp + (va - base - sva)
    return None


def find_refs(secs, base, target, limit=64):
    """target adresine RIP-relative referans veren yerler (displacement pozisyonu)."""
    hits = []
    for _n, sva, _vsz, rp, rsz, ex in secs:
        if not ex:
            continue
        for i in range(rp, rp + rsz - 4):
            disp = struct.unpack_from("<i", data, i)[0]
            if disp == 0 or abs(disp) > 0x7ffffff0:
                continue
            if raw2va(secs, base, i) + 4 + disp == target:
                hits.append(i)
                if len(hits) >= limit:
                    return hits
    return hits


def is_stub(data, secs, base, va):
    """Bir fonksiyon adresi 'assert stub' mi?"""
    r = va2raw(secs, base, va)
    if r is None or r + 16 > len(data):
        return None
    # stub: mov edx,imm32 | lea r8,[rip+x] | lea rcx,[rip+y] | call rel32
    b = data[r:r + 32]
    if b[0] == 0xBA and b[5] == 0x4C and b[6] == 0x8D and b[7] == 0x05:
        # mov edx + lea r8 -> check the lea rcx + call
        if b[12] == 0x48 and b[13] == 0x8D and b[14] == 0x0D and b[15] == 0xE8:
            return True
        if b[12] == 0x4C and b[13] == 0x8D and (b[14] & 7) == 5 and b[15] == 0xE8:
            return True
    return False


def main():
    path = sys.argv[1]
    type_name = sys.argv[2]
    global data
    data, base, secs = load(path)

    needle = None
    for form in (".?AV" + type_name + "@@", "AV" + type_name + "@@", type_name + "@@"):
        idx = data.find(form.encode())
        if idx >= 0:
            needle = form
            break
    if idx < 0:
        print("tip tanimlayicisi bulunamadi:", type_name)
        return 1
    print("tip dizesi: %r" % needle)
    str_va = raw2va(secs, base, idx)
    print("tip adresi VA 0x%X" % str_va)

    # TypeDescriptor.spelling offset 0x10 -> TypeDescriptor = str_va - 0x10
    td_va = str_va - 0x10
    print("TypeDescriptor 0x%X" % td_va)

    # x64 RTTI'de COL.pTypeDescriptor bir 32-bit RVA'dir - RIP referansi degil.
    td_rva = td_va - base
    refs = []
    for _n, sva, _vsz, rp, rsz, ex in secs:
        if ex:
            continue
        i = rp
        while True:
            i = data.find(struct.pack("<I", td_rva), i)
            if i < 0 or i >= rp + rsz:
                break
            refs.append(i)
            i += 1
    print("TypeDescriptor RVA'sina (0x%X) referans: %d" % (td_rva, len(refs)))

    cols = []
    for r in refs:
        va = raw2va(secs, base, r)
        if va is None:
            continue
        # COL.pTypeDescriptor offset 0x0C -> COL = va - 0x0C
        col_va = va - 0x0C
        cols.append(col_va)
        print("   COL 0x%X" % col_va)

    for col_va in cols[:4]:
        # vtable[-1] = COL
        raw = va2raw(secs, base, col_va - 8)
        if raw is None:
            continue
        vtable = struct.unpack_from("<Q", data, raw)[0]
        print("=== COL 0x%X -> vtable 0x%X" % (col_va, vtable))
        raw = va2raw(secs, base, vtable)
        if raw is None:
            print("   vtable okunamadi")
            continue
        for i in range(40):
            fn = struct.unpack_from("<Q", data, raw + i * 8)[0]
            if fn == 0:
                break
            if not (base <= fn < base + 0x4000000):
                break
            st = is_stub(data, secs, base, fn)
            print("   slot %2d: 0x%X  %s" % (i, fn, "ASSERT-STUB" if st else "GERCEK"))
    return 0


if __name__ == "__main__":
    sys.exit(main())

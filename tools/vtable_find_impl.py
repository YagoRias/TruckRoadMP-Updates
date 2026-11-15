"""Vtable slot analizi: bir stub'un TURETILMIS sinif implementasyonunu bulur.

Mantik:
  * Bilinen bir stub adresi (orn. physics_soft_actor_bullet_t::_set_placement)
    .rdata'daki bir vtable'de bulunur.
  * Vtable'in baslangici, geriye dogru ilk "kod olmayan" gostergeden sonraki
    yerdir (onceki gosterge COL'dur).
  * Slot indeksi k = (stub_slot_va - vtable_start) / 8.
  * Sonra butun .rdata taranir: ayni indekste GERCEK (stub olmayan) bir
    implementasyon tutan vtable'lar aranir - iste bunlar turetilmis sinifin
    sanal fonksiyon uygulamalaridir.

Kullanim:
  python tools/vtable_find_impl.py <exe> <stub_va_hex>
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
    stub_va = int(sys.argv[2], 16)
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

    def is_code(v):
        return base <= v < base + 0x4000000

    def is_stub(v):
        r = va2raw(v)
        if r is None or r + 16 > len(data):
            return False
        b = data[r:r + 20]
        return (b[0] == 0xBA and b[5] in (0x4C, 0x48) and b[6] == 0x8D
                and (b[7] & 7) == 5 and b[12] in (0x48, 0x4C)
                and b[13] == 0x8D and b[15] == 0xE8)

    # 1) stub'in .rdata'daki yeri
    pat = struct.pack("<Q", stub_va)
    slot_va = None
    for _n, sva, _vsz, rp, rsz, ex in secs:
        if ex:
            continue
        i = data.find(pat, rp)
        if 0 <= i < rp + rsz:
            slot_va = base + sva + (i - rp)
            break
    if not slot_va:
        print("stub bir vtable girdisi degil")
        return 1
    print("stub 0x%X -> vtable slotu 0x%X" % (stub_va, slot_va))

    # 2) vtable'in baslangici (geriye dogru ilk kod olmayan gosterge)
    raw_slot = va2raw(slot_va)
    p = raw_slot
    vtable_start = None
    while p > raw_slot - 0x1000:
        p -= 8
        q = struct.unpack_from("<Q", data, p)[0]
        if not is_code(q):
            vtable_start = raw2va(p + 8)
            break
    if vtable_start is None:
        print("vtable basligi bulunamadi")
        return 1
    k = (slot_va - vtable_start) // 8
    print("vtable basligi 0x%X, slot indeksi k=%d" % (vtable_start, k))

    # 3) butun .rdata'yi tara
    print("--- ayni indekste gercek uygulama olan vtable'lar ---")
    found = 0
    for _n, sva, _vsz, rp, rsz, ex in secs:
        if ex:
            continue
        limit = rp + rsz
        i = rp
        while i < limit - 16:
            q = struct.unpack_from("<Q", data, i)[0]
            if not is_code(q):
                i += 8
                continue
            prev = struct.unpack_from("<Q", data, i - 8)[0]
            if is_code(prev) or not (base <= prev < base + 0x8000000):
                i += 8
                continue
            cand = i + 8 + k * 8
            if cand + 8 > limit:
                i += 8
                continue
            fn = struct.unpack_from("<Q", data, cand)[0]
            if is_code(fn) and not is_stub(fn):
                vt_va = raw2va(i)
                print("   vtable 0x%X  slot %d -> 0x%X  (GERCEK)" % (vt_va, k, fn))
                found += 1
                if found > 40:
                    print("   ... kesildi")
                    return 0
            i += 8
    if not found:
        print("   bulunamadi")
    return 0


if __name__ == "__main__":
    sys.exit(main())

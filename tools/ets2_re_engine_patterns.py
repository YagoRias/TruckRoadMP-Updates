#!/usr/bin/env python3
"""
ETS2/ATS motor API imzalarini (pattern) otomatik olarak uretir.

Yontem:
 1. .rdata icinde MSVC mangled isimleri bulunur (orn.
    ?on_player_moved@mp_world_controller_t@prism@@...).
 2. Bu isimlere .text icindeki RIP-relative referanslar bulunur.
 3. Referansin oldugu LEA komutundan 30 bayt alinir ve RIP-relative
    displacement'ler maskelenerek (??) bir IDA pattern uretilir.
 4. Pattern'in butun binary icinde TEKIL eslesip eslesmedigi dogrulanir.

Bu arac oyun guncellemelerinden sonra pattern'leri hizla yeniden
uretmek icin kullanilir (engine_probe.cpp icindeki desenler guncellenir).

Kullanim:
    python ets2_re_engine_patterns.py <binary.exe> [ikinci-binary.exe ...]
"""
import re
import struct
import sys

IMG = 0x140000000

# (etiket, mangled isim)
# SADECE stabil kısim kullanılır ("?isim@sınıf@prism@@"): imzanın kuyruğu
# ( parametre tipleri ) oyun güncellemelerinde değişebiliyor.
TARGETS = [
    ("mp_world_controller_t::on_player_moved",
     b"?on_player_moved@mp_world_controller_t@prism@@"),
    ("mp_server_t::check_create_group",
     b"?check_create_group@mp_server_t@prism@@"),
    ("mp_client_t::get_next_object_id",
     b"?get_next_object_id@mp_client_t@prism@@"),
    ("mp_object_t::on_recreate_requested",
     b"?on_recreate_requested@mp_object_t@prism@@"),
    ("remote_vehicle_base_u::finalize_vehicle",
     b"?finalize_vehicle@remote_vehicle_base_u@prism@@"),
    ("physics_soft_actor_bullet_t::_set_placement",
     b"?_set_placement@physics_soft_actor_bullet_t@prism@@"),
]


def parse_pe(data):
    e = struct.unpack_from("<I", data, 0x3C)[0]
    coff = e + 4
    nsec = struct.unpack_from("<H", data, coff + 2)[0]
    optsz = struct.unpack_from("<H", data, coff + 16)[0]
    sec_off = coff + 20 + optsz
    secs = []
    for i in range(nsec):
        o = sec_off + i * 40
        name = data[o:o + 8].rstrip(b"\x00").decode("ascii", "replace")
        vs, va, rs, ra = struct.unpack_from("<IIII", data, o + 8)
        secs.append((name, va, vs, ra, rs))
    return secs


def find_string(data, secs, needle):
    for name, va, vs, ra, rs in secs:
        if name not in (".rdata", ".data"):
            continue
        blob = data[ra:ra + rs]
        i = blob.find(needle)
        if i >= 0:
            return IMG + va + i
    return None


def rip_xrefs(data, secs, targets):
    """Tek gecis: .text icindeki her 4 baytlik displacement icin hedefi kontrol eder."""
    text = next((s for s in secs if s[0] == ".text"), None)
    if not text:
        return {}
    _, va, vs, ra, rs = text
    buf = data[ra:ra + rs]
    base = IMG + va
    out = {}
    un = struct.unpack_from
    for i in range(len(buf) - 4):
        disp = un("<i", buf, i)[0]
        if -0x70000000 < disp < 0x70000000:
            t = (base + i + 4 + disp) & 0xFFFFFFFFFFFFFFFF
            if t in targets:
                out.setdefault(t, []).append(base + i)
    return out


def mask_chunk(chunk):
    """RIP-relative displacement'leri maskeler (??)."""
    pat = []
    i = 0
    while i < len(chunk):
        b = chunk[i]
        if b in (0x48, 0x4C) and i + 2 < len(chunk) and chunk[i + 1] == 0x8D and \
           chunk[i + 2] in (0x05, 0x0D, 0x15, 0x1D, 0x25, 0x2D, 0x35, 0x3D):
            pat += [b, chunk[i + 1], chunk[i + 2], 0x3F, 0x3F, 0x3F, 0x3F]
            i += 7
            continue
        pat.append(b)
        i += 1
    return bytes(pat)


def build_patterns(data, site_va, secs):
    """Referans noktasindan birden fazla pattern adayi uretir.

    Adaylar: komutun baslangicina gore 1-5 bayt geriden (7 baytlik LEA formu
    en yaygin) ve referansin kendisinden itibaren (opcodesiz) baslayanlar.
    """
    site_rva = site_va - IMG
    for name, va, vs, ra, rs in secs:
        if va <= site_rva < va + vs:
            raw = ra + (site_rva - va)
            break
    else:
        return []

    out = []
    for back in (3, 2, 4, 1, 5, 0):
        k = raw - back
        if k < 0:
            continue
        out.append(mask_chunk(bytearray(data[k:k + 30])))
    # Tekillestirme icin: ayni adayi tekrar eklemeyelim.
    unique = []
    for p in out:
        if p and p not in unique:
            unique.append(p)
    return unique


def count_matches(data, pb):
    c = 0
    n = len(data)
    L = len(pb)
    for k in range(n - L + 1):
        ok = True
        for j in range(L):
            if pb[j] != 0x3F and data[k + j] != pb[j]:
                ok = False
                break
        if ok:
            c += 1
            if c > 1:
                break
    return c


def fmt(pb):
    return " ".join("%02X" % b if b != 0x3F else "??" for b in pb)


def run(path):
    data = open(path, "rb").read()
    secs = parse_pe(data)
    print("=" * 78)
    print("%s (%d bytes)" % (path, len(data)))
    print("=" * 78)

    found = {}
    for label, needle in TARGETS:
        va = find_string(data, secs, needle)
        if va is None:
            print("  [MISS ] %-42s mangled adi bulunamadi" % label)
            continue
        found[va] = label

    xrefs = rip_xrefs(data, secs, set(found.keys()))
    results = []
    for va, label in found.items():
        sites = xrefs.get(va, [])
        if not sites:
            print("  [MISS ] %-42s referans yok" % label)
            continue
        # Birden fazla referans varsa hepsini dene: tekil eslesen ilk pattern kullanilir.
        best = None
        for site in sites:
            for pb in build_patterns(data, site, secs):
                cnt = count_matches(data, pb)
                if cnt == 1:
                    best = (pb, site)
                    break
                if best is None:
                    best = (pb, site)
            if best and count_matches(data, best[0]) == 1:
                break
        if best is None:
            print("  [MISS ] %-42s pattern uretilemedi" % label)
            continue
        pb, site = best
        cnt = count_matches(data, pb)
        if cnt != 1:
            print("  [FAIL ] %-42s %d eslesme (tekil olmali)" % (label, cnt))
            continue
        print("  [ OK ] %-42s %s" % (label, fmt(pb)))
        results.append((label, fmt(pb)))

    print("\n--- C++ icin kullanilacak desen listesi ---")
    print("const char* kEnginePatterns[] = {")
    for label, pattern in results:
        print('    "%s",' % pattern)
    print("};")
    return results


def main():
    paths = sys.argv[1:]
    if not paths:
        print(__doc__)
        return 1
    all_results = []
    for p in paths:
        all_results.append((p, run(p)))
    return 0


if __name__ == "__main__":
    sys.exit(main())

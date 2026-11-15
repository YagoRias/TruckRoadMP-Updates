"""SCS HashFS v2 arsiv okuyucu (Python).

Modern ETS2 / ATS arsivleri "HashFS" v2 formatindadir:

    0x00  char[4]  "SCS#"
    0x04  u16      surum (2)
    0x06  u16      salt (0)
    0x08  char[4]  "CITY"  -> CityHash64
    0x0C  u32      entry_count
    0x10  u32      entry_table_size     (sikistirilmis)
    0x14  u32      meta_word_count
    0x18  u32      meta_table_size      (sikistirilmis)
    0x1C  u64      entry_table_offset
    0x24  u64      meta_table_offset
    0x2C  u64      security_offset

Arsiv yollari SAKLANMAZ. Her girdi, yolunun CityHash64 degeriyle anahtarlanir.
Dizin girdisinin icerigi, cocuklarinin ISIMLERINI listeler; boylece agac
CityHash64 ile yeniden kurulur. Bu, eksik olan "kok zinciri"nin cozumudur.

Kullanim:
    python tools/scs_hashfs.py list  <arsiv.scs> [filtre]
    python tools/scs_hashfs.py info  <arsiv.scs>
    python tools/scs_hashfs.py cat   <arsiv.scs> <yol>
    python tools/scs_hashfs.py x     <arsiv.scs> <yol> <hedef_dosya>
"""
import os
import struct
import sys
import zlib

# ── CityHash64 (Google CityHash 2011, SCS "CITY" varyanti) ────────────────────
K0 = 0xC3A5C85C97CB3127
K1 = 0xB492B66FBE98F273
K2 = 0x9AE16A3B2F90404F
K3 = 0xC949D7C7509E6557
K_MUL = 0x9DDFEA08EB382D69
MASK = 0xFFFFFFFFFFFFFFFF


def _rot(v, s):
    if s == 0:
        return v & MASK
    return ((v >> s) | (v << (64 - s))) & MASK


def _shift_mix(v):
    return (v ^ (v >> 47)) & MASK


def _fetch64(b, i):
    return struct.unpack_from("<Q", b, i)[0]


def _fetch32(b, i):
    return struct.unpack_from("<I", b, i)[0]


def _hash128to64(low, high):
    a = ((low ^ high) * K_MUL) & MASK
    a ^= a >> 47
    b = ((high ^ a) * K_MUL) & MASK
    b ^= b >> 47
    return (b * K_MUL) & MASK


def _hash_len16(u, v):
    return _hash128to64(u, v)


def _hash_len0to16(s):
    n = len(s)
    if n > 8:
        a = _fetch64(s, 0)
        b = _fetch64(s, n - 8)
        return _hash_len16(a, _rot((b + n) & MASK, n)) ^ b
    if n >= 4:
        a = _fetch32(s, 0)
        return _hash_len16((n + (a << 3)) & MASK, _fetch32(s, n - 4))
    if n > 0:
        a = s[0]
        b = s[n >> 1]
        c = s[n - 1]
        y = (a + (b << 8)) & MASK
        z = (n + (c << 2)) & MASK
        return _shift_mix(((y * K2) & MASK) ^ ((z * K3) & MASK)) * K2 & MASK
    return K2


def _hash_len17to32(s):
    n = len(s)
    a = (_fetch64(s, 0) * K1) & MASK
    b = _fetch64(s, 8)
    c = (_fetch64(s, n - 8) * K2) & MASK
    d = (_fetch64(s, n - 16) * K0) & MASK
    return _hash_len16(
        (_rot((a - b) & MASK, 43) + _rot(c, 30) + d) & MASK,
        (a + _rot(b ^ K3, 20) - c + n) & MASK,
    )


def _weak_hash_raw(w, x, y, z, a, b):
    a = (a + w) & MASK
    b = _rot((b + a + z) & MASK, 21)
    c = a
    a = (a + x) & MASK
    a = (a + y) & MASK
    b = (b + _rot(a, 44)) & MASK
    return ((a + z) & MASK, (b + c) & MASK)


def _weak_hash(s, off, a, b):
    return _weak_hash_raw(_fetch64(s, off), _fetch64(s, off + 8),
                          _fetch64(s, off + 16), _fetch64(s, off + 24), a, b)


def _hash_len33to64(s):
    n = len(s)
    z = _fetch64(s, 24)
    a = (_fetch64(s, 0) + ((n + _fetch64(s, n - 16)) & MASK) * K0) & MASK
    b = _rot((a + z) & MASK, 52)
    c = _rot(a, 37)
    a = (a + _fetch64(s, 8)) & MASK
    c = (c + _rot(a, 7)) & MASK
    a = (a + _fetch64(s, 16)) & MASK
    vf = (a + z) & MASK
    vs = (b + _rot(a, 31) + c) & MASK

    a = (_fetch64(s, 16) + _fetch64(s, n - 32)) & MASK
    z = _fetch64(s, n - 8)
    b = _rot((a + z) & MASK, 52)
    c = _rot(a, 37)
    a = (a + _fetch64(s, n - 24)) & MASK
    c = (c + _rot(a, 7)) & MASK
    a = (a + _fetch64(s, n - 16)) & MASK
    wf = (a + z) & MASK
    ws = (b + _rot(a, 31) + c) & MASK

    t = (((vf + ws) & MASK) * K2 + ((wf + vs) & MASK) * K0) & MASK
    r = _shift_mix(t)
    r = ((r * K0) & MASK) + vs
    r = r & MASK
    return (_shift_mix(r) * K2) & MASK


def cityhash64(data):
    """SCS'in kullandigi CityHash64 (bos dize -> k2)."""
    if isinstance(data, str):
        data = data.encode("utf-8")
    n = len(data)
    if n <= 16:
        return _hash_len0to16(data)
    if n <= 32:
        return _hash_len17to32(data)
    if n <= 64:
        return _hash_len33to64(data)

    off = 0
    x = _fetch64(data, n - 40)
    y = (_fetch64(data, n - 16) + _fetch64(data, n - 56)) & MASK
    z = _hash_len16((_fetch64(data, n - 48) + n) & MASK, _fetch64(data, n - 24))
    v = _weak_hash(data, n - 64, n, z)
    w = _weak_hash(data, n - 32, (y + K1) & MASK, x)
    x = ((x * K1) & MASK) + _fetch64(data, 0)
    x &= MASK

    remaining = (n - 1) & ~63
    while True:
        x = _rot((x + y + v[0] + _fetch64(data, off + 8)) & MASK, 37)
        x = (x * K1) & MASK
        y = _rot((y + v[1] + _fetch64(data, off + 48)) & MASK, 42)
        y = (y * K1) & MASK
        x ^= w[1]
        y = (y + v[0] + _fetch64(data, off + 40)) & MASK
        z = _rot((z + w[0]) & MASK, 33)
        z = (z * K1) & MASK
        v = _weak_hash(data, off, (v[1] * K1) & MASK, (x + w[0]) & MASK)
        w = _weak_hash(data, off + 32, (z + w[1]) & MASK, (y + _fetch64(data, off + 16)) & MASK)
        z, x = x, z
        off += 64
        remaining -= 64
        if remaining == 0:
            break

    h = (_hash_len16(v[0], w[0]) + (((y ^ (y >> 47)) * K1) & MASK) + z) & MASK
    return _hash_len16(h, (_hash_len16(v[1], w[1]) + x) & MASK)


# ── Okuyucu ──────────────────────────────────────────────────────────────────

DEFAULT_ROOTS = [
    "", "asset", "automat", "contentbrowser", "custom", "def", "dlc", "effect",
    "font", "locale", "map", "material", "matrix", "model", "model2",
    "offline_radio", "prefab", "prefab2", "preview_config", "replay",
    "road_template", "sound", "system", "truck", "ui", "umatlib", "unit",
    "vehicle", "video", "world", "sky",
    "autoexec.cfg", "autoexec_ds.cfg", "manifest.sii", "version.txt",
    "mod_workshop_package.sii", "mod_description.txt", "mod_icon.jpg",
    "locale.sii",
]

KNOWN_FILES = [
    "def/online_data.sii",
    "def/mod_manager_data.sii",
    "def/online_economy_data.sii",
]

COMPRESSION_NONE = 0x00
COMPRESSION_ZLIB = 0x10
COMPRESSION_GDEFLATE = 0x30


class HashFsV2:
    def __init__(self, path):
        self.path = path
        self.f = open(path, "rb")
        self.size = os.path.getsize(path)
        self.header = self._read_header()
        self.entries = {}          # hash -> entry
        self.names = {}            # hash -> yol
        self._read_entries()

    def _read_header(self):
        head = self.f.read(0x34)
        if len(head) < 0x34:
            raise ValueError("cok kisa dosya")
        if head[0:4] != b"SCS#":
            raise ValueError("SCS# konteyneri degil")
        version, salt = struct.unpack_from("<HH", head, 4)
        if version != 2:
            raise ValueError("HashFS v%d desteklenmiyor" % version)
        if head[8:12] != b"CITY":
            raise ValueError("hash yontemi CITY degil")
        h = {}
        h["version"] = version
        h["salt"] = salt
        (h["entry_count"], h["entry_table_size"], h["meta_word_count"],
         h["meta_table_size"]) = struct.unpack_from("<IIII", head, 0x0C)
        (h["entry_table_offset"], h["meta_table_offset"],
         h["security_offset"]) = struct.unpack_from("<QQQ", head, 0x1C)
        return h

    def _read_at(self, offset, size):
        self.f.seek(offset)
        return self.f.read(size)

    def _read_index(self, offset, comp_size, expected):
        raw = self._read_at(offset, comp_size)
        data = zlib.decompress(raw)
        if len(data) != expected:
            raise ValueError("indeks boyutu beklenenden farkli: %d != %d"
                             % (len(data), expected))
        return data

    def _read_entries(self):
        h = self.header
        index1 = self._read_index(h["entry_table_offset"], h["entry_table_size"],
                                  h["entry_count"] * 0x10)
        index2 = self._read_index(h["meta_table_offset"], h["meta_table_size"],
                                  h["meta_word_count"] * 4)

        for j in range(h["entry_count"]):
            at = j * 0x10
            hash_ = struct.unpack_from("<Q", index1, at)[0]
            meta_index = struct.unpack_from("<I", index1, at + 8)[0]
            part_count = struct.unpack_from("<H", index1, at + 12)[0]
            flags1 = struct.unpack_from("<H", index1, at + 14)[0]

            parts = []
            data_header = None
            for k in range(part_count):
                d = (meta_index + k) * 4
                if d + 4 > len(index2):
                    break
                off_low = struct.unpack_from("<H", index2, d)[0]
                off_high = index2[d + 2]
                kind = index2[d + 3]
                word_offset = off_low | (off_high << 16)
                if kind & 0x80:
                    hsize = 16
                elif kind == 1:
                    hsize = 8
                elif kind == 2:
                    hsize = 4
                else:
                    hsize = 0
                start = word_offset * 4
                header = index2[start:start + hsize]
                if kind & 0x80 and len(header) == 16:
                    data_header = header
                parts.append((kind, word_offset, header))

            offset = zsize = usize = 0
            compression = COMPRESSION_NONE
            if data_header is not None:
                zsize = struct.unpack_from("<H", data_header, 0)[0] | (data_header[2] << 16)
                flags2 = data_header[3]
                usize = struct.unpack_from("<H", data_header, 4)[0] | (data_header[6] << 16)
                block_offset = struct.unpack_from("<I", data_header, 12)[0]
                offset = block_offset * 0x10
                compression = flags2 & 0xF0

            self.entries[hash_] = {
                "hash": hash_,
                "flags1": flags1,
                "is_dir": bool(flags1 & 1),
                "parts": parts,
                "offset": offset,
                "zsize": zsize,
                "usize": usize,
                "compression": compression,
                "name": None,
            }

    def read_entry(self, hash_):
        e = self.entries.get(hash_)
        if e is None:
            raise KeyError(hash_)
        if e["zsize"] == 0:
            return b""
        raw = self._read_at(e["offset"], e["zsize"])
        comp = e["compression"]
        if comp == COMPRESSION_NONE:
            data = raw
        elif comp == COMPRESSION_ZLIB:
            data = zlib.decompress(raw)
        elif comp == COMPRESSION_GDEFLATE:
            raise ValueError("GDeflate desteklenmiyor (dokular haric)")
        else:
            raise ValueError("bilinmeyen sikistirma: %02x" % comp)
        return data

    def read_path(self, path):
        return self.read_entry(cityhash64(path))

    @staticmethod
    def parse_listing(data):
        count = struct.unpack_from("<I", data, 0)[0]
        if 4 + count > len(data):
            raise ValueError("bozuk dizin listesi")
        sizes = data[4:4 + count]
        off = 4 + count
        subdirs = []
        files = []
        for n in sizes:
            item = data[off:off + n]
            off += n
            if item[:1] == b"/":
                subdirs.append(item[1:].decode("utf-8", "replace"))
            else:
                files.append(item.decode("utf-8", "replace"))
        return subdirs, files

    def build_tree(self):
        """Kok zincirini kurar: dizin girdilerinin listeleri + CityHash64 eslesmesi."""
        roots = list(DEFAULT_ROOTS)
        stem = os.path.splitext(os.path.basename(self.path))[0]
        for cand in (stem, stem.rsplit("_", 1)[-1]):
            if cand and cand not in roots:
                roots.append(cand)

        seen = set()
        queue = []
        files = []
        dirs = []

        def enqueue(path):
            h = cityhash64(path)
            if h in seen:
                return
            e = self.entries.get(h)
            if e is not None and e["is_dir"]:
                seen.add(h)
                e["name"] = path
                queue.append(path)

        for r in roots:
            enqueue(r)

        i = 0
        while i < len(queue):
            dpath = queue[i]
            i += 1
            dirs.append(dpath)
            try:
                data = self.read_entry(cityhash64(dpath))
            except Exception:
                continue
            try:
                subdirs, dfiles = self.parse_listing(data)
            except Exception:
                continue
            prefix = "" if not dpath else dpath + "/"
            for sd in subdirs:
                enqueue(prefix + sd)
            for f in dfiles:
                fpath = prefix + f
                files.append(fpath)
                e = self.entries.get(cityhash64(fpath))
                if e is not None:
                    e["name"] = fpath

        for kf in KNOWN_FILES:
            e = self.entries.get(cityhash64(kf))
            if e is not None and e["name"] is None:
                e["name"] = kf
                files.append(kf)

        return dirs, files

    def close(self):
        try:
            self.f.close()
        except Exception:
            pass


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    cmd = sys.argv[1]
    path = sys.argv[2]

    if cmd == "info":
        a = HashFsV2(path)
        h = a.header
        print("arsiv     : %s" % path)
        print("boyut     : %d bayt" % a.size)
        print("girdi     : %d" % h["entry_count"])
        print("indeks1   : ofs=%d sikis=%d" % (h["entry_table_offset"], h["entry_table_size"]))
        print("indeks2   : ofs=%d sikis=%d kelime=%d"
              % (h["meta_table_offset"], h["meta_table_size"], h["meta_word_count"]))
        a.close()
        return 0

    a = HashFsV2(path)

    if cmd == "list":
        dirs, files = a.build_tree()
        filt = sys.argv[3].lower() if len(sys.argv) > 3 else ""
        print("# %s  (%d dizin, %d dosya)" % (path, len(dirs), len(files)))
        for f in files:
            if filt and filt not in f.lower():
                continue
            print(f)
        a.close()
        return 0

    if cmd == "cat":
        data = a.read_path(sys.argv[3])
        sys.stdout.buffer.write(data)
        a.close()
        return 0

    if cmd == "x":
        data = a.read_path(sys.argv[3])
        with open(sys.argv[4], "wb") as out:
            out.write(data)
        print("%d bayt -> %s" % (len(data), sys.argv[4]))
        a.close()
        return 0

    print("bilinmeyen komut: %s" % cmd)
    return 1


if __name__ == "__main__":
    sys.exit(main())

"""Read-only HashFS v2 (SCS#\\x02) archive reader for Euro Truck Simulator 2.

Verified against ETS 2 v1.62 archives (`def.scs`, `base_map.scs`,
`base_share.scs`, `base.scs`) and `eurotrucks2.exe` CityHash64 v1.0.3.
"""

from __future__ import annotations

import os
import struct
import zlib
from dataclasses import dataclass
from typing import Dict, Iterator, List, Optional, Tuple


_M64 = 0xFFFFFFFFFFFFFFFF
_K0 = 0xC3A5C85C97CB3127
_K1 = 0xB492B66FBE98F273
_K2 = 0x9AE16A3B2F90404F
_K3 = 0xC949D7C7509E6557
_KMUL = 0x9DDFEA08EB382D69


def _u64(x: int) -> int:
    return x & _M64


def _rotr(val: int, shift: int) -> int:
    return ((val >> shift) | (val << (64 - shift))) & _M64


def _shift_mix(val: int) -> int:
    return val ^ (val >> 47)


def _fetch64(s: bytes, off: int) -> int:
    return int.from_bytes(s[off : off + 8], "little")


def _fetch32(s: bytes, off: int) -> int:
    return int.from_bytes(s[off : off + 4], "little")


def _hash_len16(u: int, v: int) -> int:
    a = _u64((u ^ v) * _KMUL)
    a ^= a >> 47
    b = _u64((v ^ a) * _KMUL)
    b ^= b >> 47
    return _u64(b * _KMUL)


def _hash_len_0_to_16(s: bytes) -> int:
    n = len(s)
    if n > 8:
        a = _fetch64(s, 0)
        b = _fetch64(s, n - 8)
        return _hash_len16(a, _rotr(_u64(b + n), n)) ^ b
    if n >= 4:
        a = _fetch32(s, 0)
        return _hash_len16(_u64(n + (a << 3)), _fetch32(s, n - 4))
    if n > 0:
        a = s[0]
        b = s[n >> 1]
        c = s[n - 1]
        y = a + (b << 8)
        z = n + (c << 2)
        return _u64(_shift_mix(_u64(y * _K2) ^ _u64(z * _K3)) * _K2)
    return _K2


def _hash_len_17_to_32(s: bytes) -> int:
    n = len(s)
    a = _u64(_fetch64(s, 0) * _K1)
    b = _fetch64(s, 8)
    c = _u64(_fetch64(s, n - 8) * _K2)
    d = _u64(_fetch64(s, n - 16) * _K0)
    return _hash_len16(
        _u64(_rotr(_u64(a - b), 43) + _rotr(c, 30) + d),
        _u64(_rotr(_u64(b ^ _K3), 20) + a + n - c),
    )


def _hash_len_33_to_64(s: bytes) -> int:
    n = len(s)
    z = _fetch64(s, 24)
    a = _u64(_fetch64(s, 0) + _u64((n + _fetch64(s, n - 16)) * _K0))
    b = _rotr(_u64(a + z), 52)
    c = _rotr(a, 37)
    a = _u64(a + _fetch64(s, 8))
    c = _u64(c + _rotr(a, 7))
    a = _u64(a + _fetch64(s, 16))
    vf = _u64(a + z)
    vs = _u64(b + _rotr(a, 31) + c)
    a = _u64(_fetch64(s, 16) + _fetch64(s, n - 32))
    z = _fetch64(s, n - 8)
    b = _rotr(_u64(a + z), 52)
    c = _rotr(a, 37)
    a = _u64(a + _fetch64(s, n - 24))
    c = _u64(c + _rotr(a, 7))
    a = _u64(a + _fetch64(s, n - 16))
    wf = _u64(a + z)
    ws = _u64(b + _rotr(a, 31) + c)
    r = _shift_mix(_u64(_u64((wf + vs) * _K0) + _u64((ws + vf) * _K2)))
    return _u64(_shift_mix(_u64(r * _K0 + vs)) * _K2)


def _weak_hash_len32_with_seeds(
    w: int, x: int, y: int, z: int, a: int, b: int
) -> Tuple[int, int]:
    a = _u64(a + w)
    b = _rotr(_u64(b + a + z), 21)
    c = a
    a = _u64(a + x)
    a = _u64(a + y)
    b = _u64(b + _rotr(a, 44))
    return _u64(a + z), _u64(b + c)


def _weak_hash_len32_at(s: bytes, off: int, a: int, b: int) -> Tuple[int, int]:
    return _weak_hash_len32_with_seeds(
        _fetch64(s, off),
        _fetch64(s, off + 8),
        _fetch64(s, off + 16),
        _fetch64(s, off + 24),
        a,
        b,
    )


def cityhash64_scs(data: bytes) -> int:
    """CityHash64 (Google CityHash v1.0.3) matching eurotrucks2.exe."""
    n = len(data)
    if n <= 16:
        return _hash_len_0_to_16(data)
    if n <= 32:
        return _hash_len_17_to_32(data)
    if n <= 64:
        return _hash_len_33_to_64(data)
    x = _fetch64(data, n - 40)
    y = _u64(_fetch64(data, n - 16) + _fetch64(data, n - 56))
    z = _hash_len16(_u64(_fetch64(data, n - 48) + n), _fetch64(data, n - 24))
    v = _weak_hash_len32_at(data, n - 64, n, z)
    w = _weak_hash_len32_at(data, n - 32, _u64(y + _K1), x)
    x = _u64(x * _K1 + _fetch64(data, 0))
    off = 0
    rem = (n - 1) & ~63
    while rem > 0:
        x = _u64(_rotr(_u64(x + y + v[0] + _fetch64(data, off + 8)), 37) * _K1)
        y = _u64(_rotr(_u64(y + v[1] + _fetch64(data, off + 48)), 42) * _K1)
        x ^= w[1]
        y = _u64(y + v[0] + _fetch64(data, off + 40))
        z = _u64(_rotr(_u64(z + w[0]), 33) * _K1)
        v = _weak_hash_len32_at(data, off, _u64(v[1] * _K1), _u64(x + w[0]))
        w = _weak_hash_len32_at(
            data, off + 32, _u64(z + w[1]), _u64(y + _fetch64(data, off + 16))
        )
        z, x = x, z
        off += 64
        rem -= 64
    return _hash_len16(
        _u64(_hash_len16(v[0], w[0]) + _u64(_shift_mix(y) * _K1) + z),
        _u64(_hash_len16(v[1], w[1]) + x),
    )


def hash_path(path: str) -> int:
    """Hash a virtual SCS path (without leading slash, forward slashes)."""
    norm = path.lstrip("/").replace("\\", "/")
    return cityhash64_scs(norm.encode("utf-8"))


@dataclass(frozen=True)
class HashFSHeader:
    magic: bytes
    version: int
    salt: int
    hash_method: bytes
    entry_count: int
    entry_table_compressed_size: int
    metadata_count: int
    metadata_table_compressed_size: int
    entry_table_offset: int
    metadata_table_offset: int
    header_size_or_flags: int


@dataclass(frozen=True)
class HashFSEntry:
    path_hash: int
    meta_index: int
    meta_count: int
    flags: int


class HashFSv2Archive:
    """Read-only HashFS v2 (SCS#\\x02) archive reader."""

    def __init__(self, path: str) -> None:
        self.path = path
        self._fp = open(path, "rb")
        hdr_bytes = self._fp.read(0x30)
        if len(hdr_bytes) < 0x30:
            raise ValueError(f"{path}: file too short for HashFS v2 header")
        (
            magic,
            version,
            salt,
            hash_method,
            entry_count,
            entry_comp_sz,
            meta_count,
            meta_comp_sz,
            entry_off,
            meta_off,
            unk,
        ) = struct.unpack("<4sHH4sIIIIQQI", hdr_bytes)
        if magic != b"SCS#":
            raise ValueError(f"{path}: invalid magic {magic!r}")
        if version != 2:
            raise ValueError(f"{path}: expected HashFS v2, got v{version}")
        if hash_method != b"CITY":
            raise ValueError(f"{path}: unsupported hash method {hash_method!r}")
        if salt != 0:
            raise ValueError(f"{path}: non-zero salt {salt} unsupported")

        self.header = HashFSHeader(
            magic=magic,
            version=version,
            salt=salt,
            hash_method=hash_method,
            entry_count=entry_count,
            entry_table_compressed_size=entry_comp_sz,
            metadata_count=meta_count,
            metadata_table_compressed_size=meta_comp_sz,
            entry_table_offset=entry_off,
            metadata_table_offset=meta_off,
            header_size_or_flags=unk,
        )

        self._fp.seek(entry_off)
        entry_raw = zlib.decompress(self._fp.read(entry_comp_sz))
        if len(entry_raw) != entry_count * 16:
            raise ValueError(
                f"{path}: entry table size mismatch {len(entry_raw)} != {entry_count * 16}"
            )

        self._fp.seek(meta_off)
        meta_raw = zlib.decompress(self._fp.read(meta_comp_sz))
        if len(meta_raw) != meta_count * 4:
            raise ValueError(
                f"{path}: metadata table size mismatch {len(meta_raw)} != {meta_count * 4}"
            )

        self.meta: Tuple[int, ...] = struct.unpack(f"<{meta_count}I", meta_raw)
        self.entries: Dict[int, HashFSEntry] = {}
        for i in range(entry_count):
            h, midx, mcnt, flags = struct.unpack_from("<QIHH", entry_raw, i * 16)
            self.entries[h] = HashFSEntry(h, midx, mcnt, flags)

        self._tree_cache: Optional[Dict[str, List[str]]] = None

    def close(self) -> None:
        if not self._fp.closed:
            self._fp.close()

    def __enter__(self) -> "HashFSv2Archive":
        return self

    def __exit__(self, *args: object) -> None:
        self.close()

    def _get_descriptors(self, entry: HashFSEntry) -> List[Tuple[int, int]]:
        return [
            (
                (self.meta[entry.meta_index + k] >> 24) & 0xFF,
                self.meta[entry.meta_index + k] & 0x00FFFFFF,
            )
            for k in range(entry.meta_count)
        ]

    def _read_payload_block(self, pidx: int) -> Tuple[bytes, int, int]:
        m1, m2, m3, m4 = self.meta[pidx : pidx + 4]
        comp_flag = (m1 >> 28) & 0xF
        comp_size = m1 & 0x0FFFFFFF
        uncomp_size = m2 & 0x0FFFFFFF
        offset = m4 * 16
        self._fp.seek(offset)
        raw = self._fp.read(comp_size)
        if len(raw) != comp_size:
            raise EOFError(
                f"{self.path}: truncated read at {offset:#x}: {len(raw)} != {comp_size}"
            )
        if comp_flag == 0:
            return raw, comp_flag, m3
        if comp_flag == 1:
            data = zlib.decompress(raw)
            if len(data) != uncomp_size:
                raise ValueError(
                    f"{self.path}: zlib size mismatch {len(data)} != {uncomp_size}"
                )
            return data, comp_flag, m3
        # comp_flag == 3 is used by 0x84 texture mipmap container blocks.
        return raw, comp_flag, m3

    def has_path(self, path: str) -> bool:
        return hash_path(path) in self.entries

    def get_entry(self, path: str) -> Optional[HashFSEntry]:
        return self.entries.get(hash_path(path))

    def is_dir(self, path: str) -> bool:
        e = self.get_entry(path)
        return bool(e is not None and (e.flags & 0x01))

    def list_dir(self, path: str = "") -> List[str]:
        """List direct child entries (subdirs prefixed with '/', files plain)."""
        norm = path.lstrip("/").rstrip("/").replace("\\", "/")
        entry = self.get_entry(norm)
        if entry is None:
            raise FileNotFoundError(f"{self.path}: directory not found: {path!r}")
        if not (entry.flags & 0x01):
            raise NotADirectoryError(f"{self.path}: not a directory: {path!r}")
        descs = self._get_descriptors(entry)
        pidx = next((p for t, p in descs if t == 0x81), None)
        if pidx is None:
            raise ValueError(f"{self.path}: directory missing 0x81 descriptor: {path!r}")
        dec, comp_flag, _ = self._read_payload_block(pidx)
        if comp_flag not in (0, 1):
            raise ValueError(f"{self.path}: unsupported dir compression flag {comp_flag}")
        cnt = struct.unpack_from("<I", dec, 0)[0]
        lens = dec[4 : 4 + cnt]
        pos = 4 + cnt
        names: List[str] = []
        for l in lens:
            names.append(dec[pos : pos + l].decode("utf-8"))
            pos += l
        if pos != len(dec):
            raise ValueError(f"{self.path}: dir block parse mismatch {pos} != {len(dec)}")
        return names

    def walk(self, root: str = "") -> Iterator[Tuple[str, List[str], List[str]]]:
        """Yield (dir_path, subdir_names, file_names) recursively."""
        start = root.lstrip("/").rstrip("/").replace("\\", "/")
        queue = [start]
        visited = set()
        while queue:
            cur = queue.pop(0)
            if cur in visited:
                continue
            visited.add(cur)
            children = self.list_dir(cur)
            dirs = [c[1:] for c in children if c.startswith("/")]
            files = [c for c in children if not c.startswith("/")]
            yield cur, dirs, files
            for d in dirs:
                queue.append(f"{cur}/{d}" if cur else d)

    def list_all_files(self, prefix: str = "") -> List[str]:
        out: List[str] = []
        for cur, _, files in self.walk(prefix):
            for fn in files:
                out.append(f"{cur}/{fn}" if cur else fn)
        return out

    def read_file(self, path: str) -> bytes:
        """Read and decompress a standard file (0x80 descriptor)."""
        norm = path.lstrip("/").replace("\\", "/")
        entry = self.get_entry(norm)
        if entry is None:
            raise FileNotFoundError(f"{self.path}: file not found: {path!r}")
        if entry.flags & 0x01:
            raise IsADirectoryError(f"{self.path}: path is a directory: {path!r}")
        descs = self._get_descriptors(entry)
        pidx = next((p for t, p in descs if t == 0x80), None)
        if pidx is None:
            types = [hex(t) for t, _ in descs]
            raise ValueError(
                f"{self.path}: {path!r} has no 0x80 payload (types={types}; "
                f"use read_texture_container for 0x84 .tobj assets)"
            )
        data, comp_flag, _ = self._read_payload_block(pidx)
        if comp_flag not in (0, 1):
            raise ValueError(
                f"{self.path}: unsupported compression flag {comp_flag} on {path!r}"
            )
        return data

    def read_entry_info(self, path: str) -> Dict[str, object]:
        """Return raw descriptor metadata for debugging/inspection."""
        norm = path.lstrip("/").replace("\\", "/")
        entry = self.get_entry(norm)
        if entry is None:
            raise FileNotFoundError(f"{self.path}: path not found: {path!r}")
        descs = self._get_descriptors(entry)
        return {
            "path": norm,
            "hash": entry.path_hash,
            "flags": entry.flags,
            "descriptors": [
                {
                    "type": t,
                    "pidx": p,
                    "words": list(self.meta[p : p + 4]),
                }
                for t, p in descs
            ],
        }

    def extract_to(self, archive_path: str, dest_path: str) -> int:
        data = self.read_file(archive_path)
        os.makedirs(os.path.dirname(os.path.abspath(dest_path)), exist_ok=True)
        with open(dest_path, "wb") as out:
            out.write(data)
        return len(data)

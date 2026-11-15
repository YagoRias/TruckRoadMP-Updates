//! The CityHash64 of the SCS archives.
//!
//! The modern archives ("HashFS v2") do NOT store the paths of their
//! members: every member is keyed with the CityHash64 of its path. To walk
//! the tree of an archive the reader has to hash the candidate paths, and
//! only then it can look them up.
//!
//! This is the Google CityHash of 2011, exactly as it is shipped in
//! `String::CityHash` 0.10 - the "CITY" hash method of the archives.

/// The mixing constants of the hash.
const K0: u64 = 0xC3A5C85C97CB3127;
const K1: u64 = 0xB492B66FBE98F273;
const K2: u64 = 0x9AE16A3B2F90404F;
const K3: u64 = 0xC949D7C7509E6557;
const K_MUL: u64 = 0x9DDFEA08EB382D69;

/// Rotates the value to the right.
fn rot(value: u64, bits: u32) -> u64 {
    value.rotate_right(bits % 64)
}

/// Mixes the high bits into the low ones.
fn shift_mix(value: u64) -> u64 {
    value ^ (value >> 47)
}

/// Reads a little endian u64.
fn fetch64(data: &[u8], at: usize) -> u64 {
    let mut buf = [0u8; 8];
    buf.copy_from_slice(&data[at..at + 8]);
    u64::from_le_bytes(buf)
}

/// Reads a little endian u32.
fn fetch32(data: &[u8], at: usize) -> u32 {
    let mut buf = [0u8; 4];
    buf.copy_from_slice(&data[at..at + 4]);
    u32::from_le_bytes(buf)
}

/// Mixes a pair of 64 bit words into one.
fn hash128to64(low: u64, high: u64) -> u64 {
    let mut a = (low ^ high).wrapping_mul(K_MUL);
    a ^= a >> 47;
    let mut b = (high ^ a).wrapping_mul(K_MUL);
    b ^= b >> 47;
    b.wrapping_mul(K_MUL)
}

/// The hash of a pair of words.
fn hash_len16(low: u64, high: u64) -> u64 {
    hash128to64(low, high)
}

/// The hash of the short inputs (0 - 16 bytes).
fn hash_len0to16(data: &[u8]) -> u64 {
    let n = data.len();
    if n > 8 {
        let a = fetch64(data, 0);
        let b = fetch64(data, n - 8);
        return hash_len16(a, rot(b.wrapping_add(n as u64), n as u32)) ^ b;
    }
    if n >= 4 {
        let a = fetch32(data, 0);
        return hash_len16(
            (n as u64).wrapping_add((a as u64) << 3),
            fetch32(data, n - 4) as u64,
        );
    }
    if n > 0 {
        let a = data[0] as u64;
        let b = data[n >> 1] as u64;
        let c = data[n - 1] as u64;
        let y = a.wrapping_add(b << 8);
        let z = (n as u64).wrapping_add(c << 2);
        return shift_mix(y.wrapping_mul(K2) ^ z.wrapping_mul(K3)).wrapping_mul(K2);
    }
    K2
}

/// The hash of the medium inputs (17 - 32 bytes).
fn hash_len17to32(data: &[u8]) -> u64 {
    let n = data.len();
    let a = fetch64(data, 0).wrapping_mul(K1);
    let b = fetch64(data, 8);
    let c = fetch64(data, n - 8).wrapping_mul(K2);
    let d = fetch64(data, n - 16).wrapping_mul(K0);
    hash_len16(
        rot(a.wrapping_sub(b), 43)
            .wrapping_add(rot(c, 30))
            .wrapping_add(d),
        a.wrapping_add(rot(b ^ K3, 20))
            .wrapping_sub(c)
            .wrapping_add(n as u64),
    )
}

/// The weak hash of six words.
fn weak_hash_raw(w: u64, x: u64, y: u64, z: u64, a: u64, b: u64) -> (u64, u64) {
    let mut a = a.wrapping_add(w);
    let mut b = rot(b.wrapping_add(a).wrapping_add(z), 21);
    let c = a;
    a = a.wrapping_add(x);
    a = a.wrapping_add(y);
    b = b.wrapping_add(rot(a, 44));
    (a.wrapping_add(z), b.wrapping_add(c))
}

/// The weak hash of a block of the input.
fn weak_hash(data: &[u8], off: usize, a: u64, b: u64) -> (u64, u64) {
    weak_hash_raw(
        fetch64(data, off),
        fetch64(data, off + 8),
        fetch64(data, off + 16),
        fetch64(data, off + 24),
        a,
        b,
    )
}

/// The hash of the long inputs (33 - 64 bytes).
fn hash_len33to64(data: &[u8]) -> u64 {
    let n = data.len();
    let mut z = fetch64(data, 24);
    let mut a = fetch64(data, 0).wrapping_add(
        (n as u64)
            .wrapping_add(fetch64(data, n - 16))
            .wrapping_mul(K0),
    );
    let mut b = rot(a.wrapping_add(z), 52);
    let mut c = rot(a, 37);
    a = a.wrapping_add(fetch64(data, 8));
    c = c.wrapping_add(rot(a, 7));
    a = a.wrapping_add(fetch64(data, 16));
    let vf = a.wrapping_add(z);
    let vs = b.wrapping_add(rot(a, 31)).wrapping_add(c);

    a = fetch64(data, 16).wrapping_add(fetch64(data, n - 32));
    z = fetch64(data, n - 8);
    b = rot(a.wrapping_add(z), 52);
    c = rot(a, 37);
    a = a.wrapping_add(fetch64(data, n - 24));
    c = c.wrapping_add(rot(a, 7));
    a = a.wrapping_add(fetch64(data, n - 16));
    let wf = a.wrapping_add(z);
    let ws = b.wrapping_add(rot(a, 31)).wrapping_add(c);

    let t = vf
        .wrapping_add(ws)
        .wrapping_mul(K2)
        .wrapping_add(wf.wrapping_add(vs).wrapping_mul(K0));
    let r = shift_mix(t);
    let r = r.wrapping_mul(K0).wrapping_add(vs);
    shift_mix(r).wrapping_mul(K2)
}

/// The CityHash64 of a byte slice.
///
/// The archives hash the raw path bytes: no leading slash, forward slashes.
pub fn cityhash64(data: &[u8]) -> u64 {
    let n = data.len();
    if n <= 16 {
        return hash_len0to16(data);
    }
    if n <= 32 {
        return hash_len17to32(data);
    }
    if n <= 64 {
        return hash_len33to64(data);
    }

    let mut off = 0usize;
    let mut x = fetch64(data, n - 40);
    let mut y = fetch64(data, n - 16).wrapping_add(fetch64(data, n - 56));
    let mut z = hash_len16(
        fetch64(data, n - 48).wrapping_add(n as u64),
        fetch64(data, n - 24),
    );
    let mut v = weak_hash(data, n - 64, n as u64, z);
    let mut w = weak_hash(data, n - 32, y.wrapping_add(K1), x);
    x = x.wrapping_mul(K1).wrapping_add(fetch64(data, 0));

    let mut remaining = (n - 1) & !63;
    loop {
        x = rot(
            x.wrapping_add(y)
                .wrapping_add(v.0)
                .wrapping_add(fetch64(data, off + 8)),
            37,
        )
        .wrapping_mul(K1);
        y = rot(
            y.wrapping_add(v.1).wrapping_add(fetch64(data, off + 48)),
            42,
        )
        .wrapping_mul(K1);
        x ^= w.1;
        y = y.wrapping_add(v.0).wrapping_add(fetch64(data, off + 40));
        z = rot(z.wrapping_add(w.0), 33).wrapping_mul(K1);
        v = weak_hash(data, off, v.1.wrapping_mul(K1), x.wrapping_add(w.0));
        w = weak_hash(
            data,
            off + 32,
            z.wrapping_add(w.1),
            y.wrapping_add(fetch64(data, off + 16)),
        );
        std::mem::swap(&mut z, &mut x);
        off += 64;
        remaining -= 64;
        if remaining == 0 {
            break;
        }
    }

    let h = hash_len16(v.0, w.0)
        .wrapping_add((y ^ (y >> 47)).wrapping_mul(K1))
        .wrapping_add(z);
    hash_len16(h, hash_len16(v.1, w.1).wrapping_add(x))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The known good values of the SCS archives - a wrong port breaks the
    /// whole path lookup of the reader.
    #[test]
    fn test_the_known_hashes() {
        assert_eq!(cityhash64(b""), 0x9ae16a3b2f90404f);
        assert_eq!(cityhash64(b"a"), 0x2420662cd003acfa);
        assert_eq!(cityhash64(b"abc"), 0x3a912f483a4ece31);
        assert_eq!(cityhash64(b"def/city.sii"), 0x9a5cb1ebaac98229);
        assert_eq!(cityhash64(b"version.txt"), 0x9df28354d1b80f29);
        assert_eq!(cityhash64(&[b'x'; 17]), 0xccde5b4c17d97655);
        assert_eq!(cityhash64(&[b'x'; 33]), 0x83d2f4e954e9c837);
        assert_eq!(cityhash64(&[b'x'; 40]), 0x3613c0a0c0ee3c93);
        assert_eq!(cityhash64(&[b'y'; 100]), 0x07a9c72386a250d6);
        assert_eq!(
            cityhash64(b"automat/01/0123456789abcdef.dds"),
            0xf567a715b38ab762
        );
    }

    /// The length ranges have their own code paths - every one of them has to
    /// be stable.
    #[test]
    fn test_every_length_is_hashed() {
        let mut data = Vec::new();
        for len in 0..200usize {
            data.push((len % 251) as u8);
            let first = cityhash64(&data);
            let second = cityhash64(&data);
            assert_eq!(first, second, "the hash of {} bytes is not stable", len);
        }
    }
}

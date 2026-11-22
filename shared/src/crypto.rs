// TruckRoadMP - Shared Cryptographic Core
//
// * Zero-dependency pure-Rust SHA-256, HMAC-SHA256 and RFC 1321 MD5 (kept for
//   backwards compatibility; the mod / telemetry code still relies on them).
// * Asymmetric (Ed25519) session tickets: the SERVER holds the private key and
//   signs tickets, clients only ever see the signed string. No secret material
//   is embedded in this crate (or therefore in any client binary).

use base64::engine::general_purpose::STANDARD_NO_PAD;
use base64::Engine;
use ed25519_dalek::{Signature, Signer, Verifier};
use rand::rngs::OsRng;
use rand_core::RngCore;

// The Ed25519 key types are part of the public API: the server holds the
// signing key and hands out the verifying key, so both crates need the types.
pub use ed25519_dalek::{SigningKey, VerifyingKey};

// -----------------------------------------------------------------------------
// Pure Rust SHA-256 (FIPS 180-4 standard)
// -----------------------------------------------------------------------------
const K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

pub fn sha256(data: &[u8]) -> [u8; 32] {
    let mut h = [
        0x6a09e667u32, 0xbb67ae85u32, 0x3c6ef372u32, 0xa54ff53au32,
        0x510e527fu32, 0x9b05688cu32, 0x1f83d9abu32, 0x5be0cd19u32,
    ];

    let bit_len = (data.len() as u64) * 8;
    let mut msg = Vec::with_capacity(data.len() + 64);
    msg.extend_from_slice(data);
    msg.push(0x80);
    while (msg.len() % 64) != 56 {
        msg.push(0x00);
    }
    msg.extend_from_slice(&bit_len.to_be_bytes());

    for chunk in msg.chunks_exact(64) {
        let mut w = [0u32; 64];
        for i in 0..16 {
            w[i] = u32::from_be_bytes(chunk[i * 4..(i + 1) * 4].try_into().unwrap());
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16].wrapping_add(s0).wrapping_add(w[i - 7]).wrapping_add(s1);
        }

        let mut a = h[0];
        let mut b = h[1];
        let mut c = h[2];
        let mut d = h[3];
        let mut e = h[4];
        let mut f = h[5];
        let mut g = h[6];
        let mut h_val = h[7];

        for i in 0..64 {
            let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
            let ch = (e & f) ^ ((!e) & g);
            let temp1 = h_val
                .wrapping_add(s1)
                .wrapping_add(ch)
                .wrapping_add(K[i])
                .wrapping_add(w[i]);
            let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let temp2 = s0.wrapping_add(maj);

            h_val = g;
            g = f;
            f = e;
            e = d.wrapping_add(temp1);
            d = c;
            c = b;
            b = a;
            a = temp1.wrapping_add(temp2);
        }

        h[0] = h[0].wrapping_add(a);
        h[1] = h[1].wrapping_add(b);
        h[2] = h[2].wrapping_add(c);
        h[3] = h[3].wrapping_add(d);
        h[4] = h[4].wrapping_add(e);
        h[5] = h[5].wrapping_add(f);
        h[6] = h[6].wrapping_add(g);
        h[7] = h[7].wrapping_add(h_val);
    }

    let mut out = [0u8; 32];
    for (i, val) in h.iter().enumerate() {
        out[i * 4..(i + 1) * 4].copy_from_slice(&val.to_be_bytes());
    }
    out
}

// -----------------------------------------------------------------------------
// Pure Rust HMAC-SHA256 (RFC 2104)
// -----------------------------------------------------------------------------
pub fn hmac_sha256(key: &[u8], message: &[u8]) -> [u8; 32] {
    let mut k = [0u8; 64];
    if key.len() > 64 {
        let hashed = sha256(key);
        k[..32].copy_from_slice(&hashed);
    } else {
        k[..key.len()].copy_from_slice(key);
    }

    let mut o_key_pad = [0x5cu8; 64];
    let mut i_key_pad = [0x36u8; 64];
    for i in 0..64 {
        o_key_pad[i] ^= k[i];
        i_key_pad[i] ^= k[i];
    }

    let mut inner = Vec::with_capacity(64 + message.len());
    inner.extend_from_slice(&i_key_pad);
    inner.extend_from_slice(message);
    let inner_hash = sha256(&inner);

    let mut outer = Vec::with_capacity(64 + 32);
    outer.extend_from_slice(&o_key_pad);
    outer.extend_from_slice(&inner_hash);
    sha256(&outer)
}

pub fn hex_encode(data: &[u8]) -> String {
    let mut s = String::with_capacity(data.len() * 2);
    for b in data {
        s.push_str(&format!("{:02x}", b));
    }
    s
}

pub fn hex_decode(s: &str) -> Option<Vec<u8>> {
    if (s.len() % 2) != 0 {
        return None;
    }
    let mut bytes = Vec::with_capacity(s.len() / 2);
    for i in (0..s.len()).step_by(2) {
        let byte = u8::from_str_radix(&s[i..i + 2], 16).ok()?;
        bytes.push(byte);
    }
    Some(bytes)
}

// -----------------------------------------------------------------------------
// Pure Rust RFC 1321 MD5 (Zero External Dependencies)
// -----------------------------------------------------------------------------
const TABLE_T: [u32; 64] = [
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee,
    0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
    0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
    0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
    0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
    0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
    0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039,
    0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
    0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
];

#[derive(Clone)]
pub struct Md5Hasher {
    state: [u32; 4],
    count: u64,
    buffer: [u8; 64],
    buffer_len: usize,
}

impl Default for Md5Hasher {
    fn default() -> Self {
        Self::new()
    }
}

impl Md5Hasher {
    pub fn new() -> Self {
        Self {
            state: [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476],
            count: 0,
            buffer: [0u8; 64],
            buffer_len: 0,
        }
    }

    pub fn update(&mut self, data: &[u8]) {
        let mut offset = 0;
        self.count = self.count.wrapping_add(data.len() as u64);

        if self.buffer_len > 0 {
            let to_fill = 64 - self.buffer_len;
            if data.len() >= to_fill {
                self.buffer[self.buffer_len..64].copy_from_slice(&data[..to_fill]);
                Self::process_block(&mut self.state, &self.buffer);
                self.buffer_len = 0;
                offset = to_fill;
            } else {
                self.buffer[self.buffer_len..self.buffer_len + data.len()].copy_from_slice(data);
                self.buffer_len += data.len();
                return;
            }
        }

        while offset + 64 <= data.len() {
            let block: &[u8; 64] = data[offset..offset + 64].try_into().unwrap();
            Self::process_block(&mut self.state, block);
            offset += 64;
        }

        if offset < data.len() {
            let rem = &data[offset..];
            self.buffer[..rem.len()].copy_from_slice(rem);
            self.buffer_len = rem.len();
        }
    }

    fn process_block(state: &mut [u32; 4], block: &[u8; 64]) {
        let mut x = [0u32; 16];
        for i in 0..16 {
            x[i] = u32::from_le_bytes(block[i * 4..(i + 1) * 4].try_into().unwrap());
        }

        let mut a = state[0];
        let mut b = state[1];
        let mut c = state[2];
        let mut d = state[3];

        const SHIFTS: [u32; 16] = [
            7, 12, 17, 22,
            5, 9, 14, 20,
            4, 11, 16, 23,
            6, 10, 15, 21,
        ];

        for i in 0..64 {
            let (f, g) = if i < 16 {
                ((b & c) | ((!b) & d), i)
            } else if i < 32 {
                ((d & b) | ((!d) & c), (5 * i + 1) % 16)
            } else if i < 48 {
                (b ^ c ^ d, (3 * i + 5) % 16)
            } else {
                (c ^ (b | (!d)), (7 * i) % 16)
            };

            let round_group = i / 16;
            let s = SHIFTS[round_group * 4 + (i % 4)];
            let temp = d;
            d = c;
            c = b;
            let sum = a.wrapping_add(f).wrapping_add(x[g]).wrapping_add(TABLE_T[i]);
            b = b.wrapping_add(sum.rotate_left(s));
            a = temp;
        }

        state[0] = state[0].wrapping_add(a);
        state[1] = state[1].wrapping_add(b);
        state[2] = state[2].wrapping_add(c);
        state[3] = state[3].wrapping_add(d);
    }

    pub fn finalize(mut self) -> [u8; 16] {
        let bit_len = self.count.wrapping_mul(8);
        let mut pad = [0u8; 128];
        pad[0] = 0x80;
        let pad_len = if self.buffer_len < 56 {
            56 - self.buffer_len
        } else {
            120 - self.buffer_len
        };

        for &b in &pad[..pad_len] {
            self.buffer[self.buffer_len] = b;
            self.buffer_len += 1;
            if self.buffer_len == 64 {
                Self::process_block(&mut self.state, &self.buffer);
                self.buffer_len = 0;
            }
        }

        for &b in &bit_len.to_le_bytes() {
            self.buffer[self.buffer_len] = b;
            self.buffer_len += 1;
            if self.buffer_len == 64 {
                Self::process_block(&mut self.state, &self.buffer);
                self.buffer_len = 0;
            }
        }

        let mut out = [0u8; 16];
        for (i, val) in self.state.iter().enumerate() {
            out[i * 4..(i + 1) * 4].copy_from_slice(&val.to_le_bytes());
        }
        out
    }
}

pub fn md5(data: &[u8]) -> [u8; 16] {
    let mut hasher = Md5Hasher::new();
    hasher.update(data);
    hasher.finalize()
}

pub fn md5_file(path: &std::path::Path) -> std::io::Result<[u8; 16]> {
    use std::fs::File;
    use std::io::Read;
    let mut file = File::open(path)?;
    let mut hasher = Md5Hasher::new();
    let mut buffer = [0u8; 65536];
    loop {
        let n = file.read(&mut buffer)?;
        if n == 0 {
            break;
        }
        hasher.update(&buffer[..n]);
    }
    Ok(hasher.finalize())
}

// -----------------------------------------------------------------------------
// Asymmetric Session Tickets (Ed25519, "TRMP-V4")
// -----------------------------------------------------------------------------
// Threat model / design
// --------------------
// The server owns an Ed25519 PRIVATE key and SIGNS session tickets. The client
// (launcher + C++ game client) only ever holds the resulting signed string, so
// extracting the secret from a client binary is no longer enough to forge a
// ticket for an arbitrary SteamID (including the founder/admin account).
//
// A server can verify a ticket it did not issue itself (another server
// instance, or a future central auth service) because verification only needs
// the PUBLIC key.
//
// Wire format (each field is base64, standard alphabet, no padding; the
// standard alphabet contains no '-' so the '-' separated layout still parses
// with a plain `split('-')`):
//
//   TRMP-V4-ED25519-<head>-<nonce>-<signature>
//     head      = base64( steam_id_u64_be(8) || timestamp_u32_be(4) )  -> 16 chars
//     nonce     = base64( nonce bytes )                               ->  6 chars
//     signature = base64( ed25519 signature )                         -> 86 chars
//
//   total = 16 + 16 + 1 + 6 + 1 + 86 = 126 characters
//
// 126 <= 127, so the ticket still fits the C++ `char session_ticket[128]`
// buffer (127 usable characters + NUL, see client/src/net_client.cpp
// `strncpy(pkt.session_ticket, ..., sizeof(pkt.session_ticket) - 1)`) and the
// Rust handshake serializer (`min(127, len)` in shared/src/packet.rs).
//
// The signed payload is the canonical, unambiguous string
//
//   "<steam_id>:<lowercased_username>:<timestamp>:<hex(nonce)>"
//
// which binds the identity, the player name, the issue time and the nonce.
// -----------------------------------------------------------------------------

/// Wire-format prefix of a TRMP-V4 session ticket.
pub const TICKET_PREFIX: &str = "TRMP-V4-ED25519-";

/// Maximum number of characters a serialized ticket may occupy.
///
/// The C++ client stores the ticket in `char session_ticket[128]` and copies
/// it with `strncpy(dst, src, sizeof(dst) - 1)`, the Rust serializer uses
/// `min(127, len)`; therefore only 127 characters (+ NUL) ever reach the wire.
pub const TICKET_MAX_LEN: usize = 127;

/// Number of random nonce bytes carried inside a ticket.
///
/// The full 92 bytes of a ticket payload (steam id + timestamp + 16 byte nonce
/// + 64 byte signature) would need 139 characters in base64, which does not
/// fit into the 127 character wire budget. The nonce is therefore truncated to
/// 4 bytes (32 bit) on the wire; that is still plenty for making every
/// ticket unique inside the ticket validity window.
pub const TICKET_NONCE_BYTES: usize = 4;

/// Number of random bytes returned by [`random_nonce`].
///
/// [`create_ticket`] carries the first [`TICKET_NONCE_BYTES`] of them on the
/// wire; the remaining bytes are ignored (kept so callers can keep using a
/// 128 bit nonce buffer).
pub const TICKET_NONCE_RANDOM_BYTES: usize = 16;

/// Maximum clock skew (seconds) tolerated for a ticket issued "in the future".
pub const TICKET_FUTURE_SKEW_SECS: u64 = 600;

/// An Ed25519 key pair: the server keeps `signing` private and publishes
/// `verifying` (the public key) to whoever has to verify tickets.
#[derive(Clone)]
pub struct TicketKeyPair {
    /// Private signing key. MUST NOT be shipped to clients.
    pub signing: SigningKey,
    /// Public verification key. Safe to publish.
    pub verifying: VerifyingKey,
}

impl TicketKeyPair {
    /// Generates a fresh random key pair from the OS RNG.
    pub fn generate() -> Self {
        let mut seed = [0u8; 32];
        OsRng.fill_bytes(&mut seed);
        Self::from_bytes(&seed)
    }

    /// Builds a key pair from a 32 byte Ed25519 seed.
    pub fn from_bytes(seed: &[u8; 32]) -> Self {
        let signing = SigningKey::from_bytes(seed);
        let verifying = signing.verifying_key();
        Self { signing, verifying }
    }

    /// Builds a key pair from an existing signing key.
    pub fn from_signing_key(signing: SigningKey) -> Self {
        let verifying = signing.verifying_key();
        Self { signing, verifying }
    }

    /// Public key bytes (32 bytes).
    pub fn public_key_bytes(&self) -> [u8; 32] {
        self.verifying.to_bytes()
    }

    /// Public key as 64 lowercase hex characters.
    pub fn public_key_hex(&self) -> String {
        hex_encode(&self.public_key_bytes())
    }

    /// Private seed bytes (32 bytes).
    pub fn signing_key_bytes(&self) -> [u8; 32] {
        self.signing.to_bytes()
    }

    /// Private seed as 64 lowercase hex characters (this is what gets stored
    /// in the server key file - it is secret material).
    pub fn signing_key_hex(&self) -> String {
        hex_encode(&self.signing_key_bytes())
    }
}

/// Parses a 64 character hex Ed25519 seed into a signing key.
///
/// Also accepts the 128 character `seed || public_key` form, in which case the
/// embedded public key is checked against the seed.
pub fn parse_signing_key_hex(hex: &str) -> Option<SigningKey> {
    let bytes = hex_decode(hex.trim())?;
    match bytes.len() {
        32 => {
            let mut seed = [0u8; 32];
            seed.copy_from_slice(&bytes);
            Some(SigningKey::from_bytes(&seed))
        }
        64 => {
            let mut seed = [0u8; 32];
            seed.copy_from_slice(&bytes[..32]);
            let signing = SigningKey::from_bytes(&seed);
            let mut public = [0u8; 32];
            public.copy_from_slice(&bytes[32..]);
            if signing.verifying_key().to_bytes() != public {
                return None;
            }
            Some(signing)
        }
        _ => None,
    }
}

/// Parses a 64 character hex Ed25519 public key into a verifying key.
pub fn parse_verifying_key_hex(hex: &str) -> Option<VerifyingKey> {
    let bytes = hex_decode(hex.trim())?;
    if bytes.len() != 32 {
        return None;
    }
    let mut public = [0u8; 32];
    public.copy_from_slice(&bytes);
    VerifyingKey::from_bytes(&public).ok()
}

/// Returns the 64 character hex public key belonging to a signing key.
pub fn verifying_key_hex_from_signing(sk: &SigningKey) -> String {
    hex_encode(&sk.verifying_key().to_bytes())
}

/// Generates 16 random bytes from the OS RNG (caller controlled nonce source).
pub fn random_nonce() -> [u8; 16] {
    let mut nonce = [0u8; TICKET_NONCE_RANDOM_BYTES];
    OsRng.fill_bytes(&mut nonce);
    nonce
}

/// Normalizes a player name: trimmed and lowercased (case insensitive
/// identity, exactly like the previous symmetric ticket implementation).
fn normalize_username(username: &str) -> String {
    username.trim().to_ascii_lowercase()
}

/// The canonical byte string that is signed / verified.
fn ticket_payload(steam_id: u64, username: &str, timestamp: u64, nonce: &[u8]) -> String {
    format!(
        "{}:{}:{}:{}",
        steam_id,
        username,
        timestamp,
        hex_encode(nonce)
    )
}

/// Prefix of a ticket REQUEST (client -> server).
///
/// The request carries the identity the client claims plus a fresh nonce. The
/// SERVER signs the actual ticket with its private key; the client never
/// holds key material, so a stolen launcher binary cannot be used to mint
/// tickets for arbitrary accounts.
pub const TICKET_REQUEST_PREFIX: &str = "TRMP-REQ-V1-";

/// Prefix of a first-time TOFU (Trust-On-First-Use) account registration request
/// (launcher -> server over the existing `0x13` UDP channel).
///
/// Format:
/// `TRMP-REG-V1-<steam_id hex16>-<timestamp hex16>-<auth_secret hex64>-<username hex>`
///
/// The server ONLY accepts this when the account does not exist yet OR has an empty
/// `auth_secret` with a matching `steam_id`. Existing accounts with a non-empty
/// `auth_secret` can NEVER be overwritten.
pub const ACCOUNT_REGISTER_PREFIX: &str = "TRMP-REG-V1-";

/// Builds a TOFU account registration payload sent over UDP `0x13`.
pub fn create_account_register_request(
    steam_id: u64,
    username: &str,
    timestamp: u64,
    auth_secret_hex: &str,
) -> String {
    let clean_user = normalize_username(username);
    format!(
        "{}{:016X}-{:016X}-{}-{}",
        ACCOUNT_REGISTER_PREFIX,
        steam_id,
        timestamp,
        auth_secret_hex.trim().to_ascii_lowercase(),
        hex_encode(clean_user.as_bytes())
    )
}

/// Parses a TOFU account registration payload produced by [`create_account_register_request`].
///
/// Returns `(steam_id, timestamp, auth_secret_hex, username)`.
pub fn parse_account_register_request(
    request: &str,
) -> Result<(u64, u64, String, String), &'static str> {
    let rest = match request.strip_prefix(ACCOUNT_REGISTER_PREFIX) {
        Some(r) => r,
        None => return Err("INVALID_REGISTER_PREFIX"),
    };
    let mut parts = rest.splitn(4, '-');
    let steam_hex = parts.next().ok_or("MALFORMED_REGISTER_REQUEST")?;
    let ts_hex = parts.next().ok_or("MALFORMED_REGISTER_REQUEST")?;
    let secret_hex = parts.next().ok_or("MALFORMED_REGISTER_REQUEST")?;
    let user_hex = parts.next().ok_or("MALFORMED_REGISTER_REQUEST")?;

    let steam_id =
        u64::from_str_radix(steam_hex, 16).map_err(|_| "INVALID_REGISTER_STEAM_ID")?;
    let timestamp =
        u64::from_str_radix(ts_hex, 16).map_err(|_| "INVALID_REGISTER_TIMESTAMP")?;

    let secret_bytes = hex_decode(secret_hex).ok_or("INVALID_REGISTER_SECRET")?;
    if secret_bytes.len() != 32 {
        return Err("INVALID_REGISTER_SECRET");
    }

    let user_bytes = hex_decode(user_hex).ok_or("INVALID_REGISTER_USERNAME")?;
    let username = String::from_utf8_lossy(&user_bytes).to_string();
    if username.len() < 3 || username.len() > 24 {
        return Err("INVALID_REGISTER_USERNAME");
    }

    Ok((steam_id, timestamp, secret_hex.to_ascii_lowercase(), username))
}

/// Builds a ticket request that the dedicated server signs.
///
/// Format:
/// `TRMP-REQ-V1-<steam_id hex16>-<timestamp hex16>-<nonce hex>-<proof hex>-<username hex>`
///
/// The username is hex encoded so the request stays a single printable ASCII
/// token with no delimiter ambiguity. The proof is the account identity proof
/// (see [`identity_proof`]); the server verifies it BEFORE signing.
pub fn create_ticket_request(
    steam_id: u64,
    username: &str,
    timestamp: u64,
    nonce: &[u8; 16],
    proof: &str,
) -> String {
    let clean_user = normalize_username(username);
    let ticket = format!(
        "{}{:016X}-{:016X}-{}-{}-{}",
        TICKET_REQUEST_PREFIX,
        steam_id,
        timestamp,
        hex_encode(nonce),
        proof,
        hex_encode(clean_user.as_bytes())
    );
    ticket
}

/// Parses a ticket request produced by [`create_ticket_request`].
///
/// Returns `(steam_id, timestamp, nonce, proof, username)`.
pub fn parse_ticket_request(
    request: &str,
) -> Result<(u64, u64, [u8; 16], String, String), &'static str> {
    let rest = match request.strip_prefix(TICKET_REQUEST_PREFIX) {
        Some(r) => r,
        None => return Err("INVALID_REQUEST_PREFIX"),
    };
    let mut parts = rest.splitn(5, '-');
    let steam_hex = parts.next().ok_or("MALFORMED_REQUEST")?;
    let ts_hex = parts.next().ok_or("MALFORMED_REQUEST")?;
    let nonce_hex = parts.next().ok_or("MALFORMED_REQUEST")?;
    let proof = parts.next().ok_or("MALFORMED_REQUEST")?;
    let user_hex = parts.next().ok_or("MALFORMED_REQUEST")?;

    let steam_id = u64::from_str_radix(steam_hex, 16).map_err(|_| "INVALID_REQUEST_STEAM_ID")?;
    let timestamp = u64::from_str_radix(ts_hex, 16).map_err(|_| "INVALID_REQUEST_TIMESTAMP")?;

    let nonce_bytes = hex_decode(nonce_hex).ok_or("INVALID_REQUEST_NONCE")?;
    if nonce_bytes.len() < 16 {
        return Err("INVALID_REQUEST_NONCE");
    }
    let mut nonce = [0u8; 16];
    nonce.copy_from_slice(&nonce_bytes[..16]);

    let user_bytes = hex_decode(user_hex).ok_or("INVALID_REQUEST_USERNAME")?;
    let username = String::from_utf8_lossy(&user_bytes).to_string();

    Ok((steam_id, timestamp, nonce, proof.to_string(), username))
}

/// Computes the account identity proof that the ticket request carries.
///
/// The proof is an HMAC-SHA256 over the account identity and the request nonce,
/// keyed with the account secret (the password hash the launcher keeps in its
/// DPAPI protected vault; the server stores the same verifier in
/// `accounts.json`). The password itself is never transmitted.
pub fn identity_proof(
    key_material: &[u8],
    steam_id: u64,
    username: &str,
    nonce: &[u8; 16],
    timestamp: u64,
) -> String {
    let payload = format!(
        "{}:{}:{}:{}",
        steam_id,
        normalize_username(username),
        timestamp,
        hex_encode(nonce)
    );
    hex_encode(&hmac_sha256(key_material, payload.as_bytes()))
}

/// Constant time comparison of two hex encoded strings.
pub fn constant_time_eq_hex(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut diff = 0u8;
    for (x, y) in a.iter().zip(b.iter()) {
        diff |= x ^ y;
    }
    diff == 0
}

/// Serializes the ticket fields into the wire format.
fn encode_ticket(steam_id: u64, timestamp: u32, nonce: &[u8], signature: &[u8; 64]) -> String {
    let mut head = [0u8; 12];
    head[..8].copy_from_slice(&steam_id.to_be_bytes());
    head[8..].copy_from_slice(&timestamp.to_be_bytes());

    let ticket = format!(
        "{}{}-{}-{}",
        TICKET_PREFIX,
        STANDARD_NO_PAD.encode(head),
        STANDARD_NO_PAD.encode(nonce),
        STANDARD_NO_PAD.encode(signature)
    );

    // Hard guarantee: the ticket must fit the C++ `char session_ticket[128]`
    // buffer. A violation is a programming error, never a runtime condition.
    assert!(
        ticket.len() <= TICKET_MAX_LEN,
        "TRMP-V4 ticket exceeds the {} character wire limit (got {})",
        TICKET_MAX_LEN,
        ticket.len()
    );

    ticket
}

/// Creates a signed session ticket.
///
/// The caller owns the randomness: pass [`random_nonce`] (or any other
/// cryptographically random 16 byte value) as `nonce`.
///
/// The timestamp is transmitted with 32 bit precision (valid until 2106).
pub fn create_ticket(
    signing_key: &SigningKey,
    steam_id: u64,
    username: &str,
    timestamp: u64,
    nonce: &[u8; TICKET_NONCE_RANDOM_BYTES],
) -> String {
    let clean_user = normalize_username(username);
    let wire_timestamp = timestamp as u32;
    let wire_nonce = &nonce[..TICKET_NONCE_BYTES];

    let payload = ticket_payload(steam_id, &clean_user, wire_timestamp as u64, wire_nonce);
    let signature: Signature = signing_key.sign(payload.as_bytes());

    encode_ticket(
        steam_id,
        wire_timestamp,
        wire_nonce,
        &signature.to_bytes(),
    )
}

/// Verifies a session ticket against the server's public key.
///
/// Returns `Ok(())` when the ticket is authentic, belongs to
/// `expected_steam_id`, carries `expected_username` (case insensitive) and is
/// not expired. `max_age_secs == 0` disables the expiry check.
pub fn verify_ticket(
    verifying_key: &VerifyingKey,
    ticket: &str,
    expected_steam_id: u64,
    expected_username: &str,
    max_age_secs: u64,
) -> Result<(), &'static str> {
    if !ticket.starts_with(TICKET_PREFIX) {
        return Err("INVALID_PREFIX");
    }

    let rest = &ticket[TICKET_PREFIX.len()..];
    let parts: Vec<&str> = rest.split('-').collect();
    if parts.len() != 3 {
        return Err("MALFORMED_TICKET_FORMAT");
    }

    let head = STANDARD_NO_PAD
        .decode(parts[0])
        .map_err(|_| "MALFORMED_TICKET_FORMAT")?;
    if head.len() != 12 {
        return Err("MALFORMED_TICKET_FORMAT");
    }
    let mut steam_id_bytes = [0u8; 8];
    steam_id_bytes.copy_from_slice(&head[..8]);
    let steam_id = u64::from_be_bytes(steam_id_bytes);
    let timestamp = u32::from_be_bytes([head[8], head[9], head[10], head[11]]);

    let nonce = STANDARD_NO_PAD
        .decode(parts[1])
        .map_err(|_| "INVALID_TICKET_NONCE")?;
    if nonce.len() != TICKET_NONCE_BYTES {
        return Err("INVALID_TICKET_NONCE");
    }

    let signature_bytes = STANDARD_NO_PAD
        .decode(parts[2])
        .map_err(|_| "INVALID_SIGNATURE")?;
    if signature_bytes.len() != 64 {
        return Err("INVALID_SIGNATURE");
    }
    let mut signature_array = [0u8; 64];
    signature_array.copy_from_slice(&signature_bytes);
    let signature = Signature::from_bytes(&signature_array);

    // The payload is rebuilt from the values carried by the ticket plus the
    // EXPECTED player name, so a modified ticket can never produce a valid
    // signature and a different player name can never be substituted.
    let clean_user = normalize_username(expected_username);
    let payload = ticket_payload(steam_id, &clean_user, timestamp as u64, &nonce);

    // Ed25519 verification is constant time inside ed25519-dalek.
    verifying_key
        .verify(payload.as_bytes(), &signature)
        .map_err(|_| "INVALID_SIGNATURE")?;

    // Constant time comparison of the authenticated SteamID.
    if !constant_time_eq(&steam_id_bytes, &expected_steam_id.to_be_bytes()) {
        return Err("STEAM_ID_MISMATCH");
    }

    let now = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);

    // Allow clock skew of up to 600 seconds in the future
    if timestamp as u64 > now + TICKET_FUTURE_SKEW_SECS {
        return Err("TICKET_FROM_FUTURE");
    }
    if max_age_secs > 0 && now > timestamp as u64 + max_age_secs {
        return Err("TICKET_EXPIRED");
    }

    Ok(())
}

/// Loads the server key pair from `path`, creating it when missing.
///
/// The file contains the private seed as 64 hex characters (or as
/// `seed || public_key`, 128 hex characters). When the file does not exist a
/// new random key is generated and persisted with restrictive permissions
/// (0600 on unix; the directory ACL applies on Windows).
pub fn load_or_create_server_key(path: &std::path::Path) -> std::io::Result<TicketKeyPair> {
    match std::fs::read_to_string(path) {
        Ok(content) => {
            let signing = parse_signing_key_hex(&content).ok_or_else(|| {
                std::io::Error::new(
                    std::io::ErrorKind::InvalidData,
                    format!(
                        "invalid TRMP server key file '{}': expected 64 hex characters",
                        path.display()
                    ),
                )
            })?;
            Ok(TicketKeyPair::from_signing_key(signing))
        }
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => {
            let key_pair = TicketKeyPair::generate();
            if let Some(parent) = path.parent() {
                if !parent.as_os_str().is_empty() {
                    std::fs::create_dir_all(parent)?;
                }
            }
            write_secret_file(path, &key_pair.signing_key_hex())?;
            Ok(key_pair)
        }
        Err(err) => Err(err),
    }
}

/// Writes a secret file with restrictive permissions where the platform allows it.
#[cfg(unix)]
fn write_secret_file(path: &std::path::Path, contents: &str) -> std::io::Result<()> {
    use std::io::Write;
    use std::os::unix::fs::OpenOptionsExt;

    let mut file = std::fs::OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(true)
        .mode(0o600)
        .open(path)?;
    file.write_all(contents.as_bytes())?;
    file.write_all(b"\n")?;
    file.sync_all()
}

/// Writes a secret file (Windows: the inherited directory ACL applies).
#[cfg(not(unix))]
fn write_secret_file(path: &std::path::Path, contents: &str) -> std::io::Result<()> {
    std::fs::write(path, format!("{}\n", contents))
}

fn constant_time_eq(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut res = 0u8;
    for (x, y) in a.iter().zip(b.iter()) {
        res |= x ^ y;
    }
    res == 0
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_sha256_known_vector() {
        // SHA-256("") = e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
        let hash = sha256(b"");
        assert_eq!(hex_encode(&hash), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

        // SHA-256("abc") = ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
        let hash_abc = sha256(b"abc");
        assert_eq!(hex_encode(&hash_abc), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    }

    #[test]
    fn test_ticket_roundtrip_and_tamper_detection() {
        let steam_id = 76561198888313060u64;
        let username = "YAGOME";
        let now = 1750000000u64;

        let key_pair = TicketKeyPair::generate();
        let ticket = create_ticket(&key_pair.signing, steam_id, username, now, &random_nonce());
        assert!(ticket.starts_with(TICKET_PREFIX));

        // Valid verification with max_age = 0 (infinite)
        assert!(verify_ticket(&key_pair.verifying, &ticket, steam_id, username, 0).is_ok());

        // Username case insensitivity
        assert!(verify_ticket(&key_pair.verifying, &ticket, steam_id, "yagome", 0).is_ok());

        // Tamper steam_id in argument
        assert_eq!(
            verify_ticket(&key_pair.verifying, &ticket, 76561198000000001u64, username, 0).unwrap_err(),
            "STEAM_ID_MISMATCH"
        );

        // Tamper username
        assert_eq!(
            verify_ticket(&key_pair.verifying, &ticket, steam_id, "Hacker", 0).unwrap_err(),
            "INVALID_SIGNATURE"
        );

        // Tamper key (a different key pair must not verify the ticket)
        let other = TicketKeyPair::generate();
        assert_eq!(
            verify_ticket(&other.verifying, &ticket, steam_id, username, 0).unwrap_err(),
            "INVALID_SIGNATURE"
        );
    }

    #[test]
    fn test_md5_known_vectors() {
        assert_eq!(hex_encode(&md5(b"")), "d41d8cd98f00b204e9800998ecf8427e");
        assert_eq!(hex_encode(&md5(b"a")), "0cc175b9c0f1b6a831c399e269772661");
        assert_eq!(hex_encode(&md5(b"abc")), "900150983cd24fb0d6963f7d28e17f72");
        assert_eq!(hex_encode(&md5(b"message digest")), "f96b697d7cb7938d525a2f31aaf161d0");
        assert_eq!(hex_encode(&md5(b"abcdefghijklmnopqrstuvwxyz")), "c3fcd3d76192e4007dfb496cca67e13b");
        assert_eq!(
            hex_encode(&md5(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789")),
            "d174ab98d277d9f5a5611c2c9f419d9f"
        );
        assert_eq!(
            hex_encode(&md5(b"12345678901234567890123456789012345678901234567890123456789012345678901234567890")),
            "57edf4a22be3c955ac49da2e2107b67a"
        );
    }

    #[test]
    fn test_md5_streaming_matches_oneshot() {
        let data = b"TruckRoadMP multiplayer ETS2 mod hashing engine deterministic test";
        let oneshot = md5(data);

        let mut hasher = Md5Hasher::new();
        for chunk in data.chunks(7) {
            hasher.update(chunk);
        }
        let streamed = hasher.finalize();

        assert_eq!(oneshot, streamed);
    }

    #[test]
    fn test_md5_file() {
        let temp_dir = std::env::temp_dir();
        let test_file = temp_dir.join("truckroad_md5_test_temp.txt");
        let sample_content = b"TruckRoadMP MD5 file hashing validation";
        std::fs::write(&test_file, sample_content).unwrap();

        let file_hash = md5_file(&test_file).unwrap();
        let expected_hash = md5(sample_content);

        let _ = std::fs::remove_file(&test_file);
        assert_eq!(file_hash, expected_hash);
    }
}

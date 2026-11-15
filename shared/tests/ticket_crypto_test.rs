// Security tests for the asymmetric (Ed25519) TRMP-V4 session ticket scheme.
//
// The central property under test: a ticket can only be produced by somebody
// holding the server's PRIVATE key. Clients only ever see the signed string,
// so extracting a secret from a client binary is no longer enough to forge a
// ticket for an arbitrary SteamID.

use std::path::PathBuf;
use truckroad_shared::crypto::{
    create_ticket, load_or_create_server_key, parse_signing_key_hex, parse_verifying_key_hex,
    random_nonce, verify_ticket, verifying_key_hex_from_signing, TicketKeyPair, TICKET_MAX_LEN,
    TICKET_NONCE_BYTES, TICKET_PREFIX,
};

const STEAM_ID: u64 = 76561198888313060;
const USERNAME: &str = "YAGOME";

fn now_secs() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_secs()
}

/// Replaces the character at `index` with a different, still valid base64
/// character so the ticket stays parsable but its content changes.
fn flip_char_at(s: &str, index: usize) -> String {
    let mut chars: Vec<char> = s.chars().collect();
    let replacement = if chars[index] == 'A' { 'B' } else { 'A' };
    chars[index] = replacement;
    chars.into_iter().collect()
}

#[test]
fn test_round_trip_verifies_with_matching_public_key() {
    let keys = TicketKeyPair::generate();
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, now_secs(), &random_nonce());

    assert!(ticket.starts_with(TICKET_PREFIX));
    assert_eq!(
        verify_ticket(&keys.verifying, &ticket, STEAM_ID, USERNAME, 300),
        Ok(())
    );

    // The username comparison stays case insensitive (legacy behaviour).
    assert_eq!(
        verify_ticket(&keys.verifying, &ticket, STEAM_ID, "yagome", 300),
        Ok(())
    );
}

#[test]
fn test_wrong_public_key_is_rejected() {
    let keys = TicketKeyPair::generate();
    let attacker_keys = TicketKeyPair::generate();
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, now_secs(), &random_nonce());

    let err = verify_ticket(&attacker_keys.verifying, &ticket, STEAM_ID, USERNAME, 300)
        .expect_err("a ticket signed by a different key must not verify");
    assert_eq!(err, "INVALID_SIGNATURE");
}

#[test]
fn test_tampered_steam_id_in_ticket_is_rejected() {
    let keys = TicketKeyPair::generate();
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, now_secs(), &random_nonce());

    // The head field starts right after the prefix and encodes the SteamID.
    let head_start = TICKET_PREFIX.len();
    let tampered = flip_char_at(&ticket, head_start);

    assert_ne!(tampered, ticket);
    assert!(
        verify_ticket(&keys.verifying, &tampered, STEAM_ID, USERNAME, 300).is_err(),
        "a ticket with a modified SteamID must never verify"
    );
}

#[test]
fn test_ticket_of_another_steam_id_is_rejected() {
    let keys = TicketKeyPair::generate();
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, now_secs(), &random_nonce());

    assert_eq!(
        verify_ticket(&keys.verifying, &ticket, 76561198000000001, USERNAME, 300).unwrap_err(),
        "STEAM_ID_MISMATCH"
    );
}

#[test]
fn test_tampered_username_is_rejected() {
    let keys = TicketKeyPair::generate();
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, now_secs(), &random_nonce());

    let err = verify_ticket(&keys.verifying, &ticket, STEAM_ID, "Hacker", 300).unwrap_err();
    assert_eq!(err, "INVALID_SIGNATURE");
}

#[test]
fn test_tampered_timestamp_is_rejected() {
    let keys = TicketKeyPair::generate();
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, now_secs(), &random_nonce());

    // The timestamp lives in the last 4 bytes of the head field.
    let tampered = flip_char_at(&ticket, TICKET_PREFIX.len() + 12);

    assert_ne!(tampered, ticket);
    assert!(
        verify_ticket(&keys.verifying, &tampered, STEAM_ID, USERNAME, 300).is_err(),
        "a ticket with a modified timestamp must never verify"
    );
}

#[test]
fn test_tampered_signature_is_rejected() {
    let keys = TicketKeyPair::generate();
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, now_secs(), &random_nonce());

    let tampered = flip_char_at(&ticket, ticket.len() - 1);

    assert_ne!(tampered, ticket);
    assert!(
        verify_ticket(&keys.verifying, &tampered, STEAM_ID, USERNAME, 300).is_err(),
        "a ticket with a modified signature must never verify"
    );
}

#[test]
fn test_expired_ticket_is_rejected() {
    let keys = TicketKeyPair::generate();
    let old = now_secs() - 3600;
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, old, &random_nonce());

    assert_eq!(
        verify_ticket(&keys.verifying, &ticket, STEAM_ID, USERNAME, 300).unwrap_err(),
        "TICKET_EXPIRED"
    );

    // Without an age limit the very same ticket is still accepted.
    assert_eq!(
        verify_ticket(&keys.verifying, &ticket, STEAM_ID, USERNAME, 0),
        Ok(())
    );
}

#[test]
fn test_ticket_from_the_future_is_rejected() {
    let keys = TicketKeyPair::generate();
    let future = now_secs() + 3600;
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, future, &random_nonce());

    assert_eq!(
        verify_ticket(&keys.verifying, &ticket, STEAM_ID, USERNAME, 0).unwrap_err(),
        "TICKET_FROM_FUTURE"
    );
}

#[test]
fn test_ticket_length_fits_the_wire_buffer() {
    let keys = TicketKeyPair::generate();

    // Longest possible username / SteamID must not change the ticket length.
    let mut lengths = Vec::new();
    for name in ["A", &"x".repeat(31), "Yagome Adalances"] {
        let ticket = create_ticket(&keys.signing, u64::MAX, name, now_secs(), &random_nonce());
        lengths.push(ticket.len());

        // HARD REQUIREMENT: the C++ client stores the ticket in
        // `char session_ticket[128]` and copies it with strncpy(..., 127).
        assert!(
            ticket.len() <= 128,
            "ticket is {} bytes, the session_ticket[128] buffer cannot hold it",
            ticket.len()
        );
        assert!(
            ticket.len() <= TICKET_MAX_LEN,
            "ticket is {} bytes, the usable wire limit is {}",
            ticket.len(),
            TICKET_MAX_LEN
        );
    }

    // The length is constant, the payload is fixed size.
    assert!(lengths.windows(2).all(|w| w[0] == w[1]));
}

#[test]
fn test_ticket_is_printable_ascii_without_delimiters() {
    let keys = TicketKeyPair::generate();
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, now_secs(), &random_nonce());

    for (index, byte) in ticket.bytes().enumerate() {
        assert!(
            (0x21..=0x7E).contains(&byte),
            "byte {} of the ticket is not printable ASCII (0x{:02X})",
            index,
            byte
        );
    }

    // The encoded fields must not contain the '-' field separator, otherwise
    // the '-'-split parsing breaks.
    let fields: Vec<&str> = ticket[TICKET_PREFIX.len()..].split('-').collect();
    assert_eq!(fields.len(), 3, "ticket must expose exactly three fields");
    for field in &fields {
        assert!(!field.contains('-'), "field '{}' contains the separator", field);
    }
}

#[test]
fn test_random_nonce_is_random_and_sized() {
    let a = random_nonce();
    let b = random_nonce();
    assert_eq!(a.len(), 16);
    assert_eq!(b.len(), 16);
    assert_ne!(a, b, "two nonces must not collide");
}

#[test]
fn test_key_helpers_round_trip() {
    let keys = TicketKeyPair::generate();

    let public_hex = keys.public_key_hex();
    assert_eq!(public_hex.len(), 64);
    assert!(public_hex.chars().all(|c| c.is_ascii_hexdigit()));

    let parsed_public = parse_verifying_key_hex(&public_hex).expect("public key must parse");
    assert_eq!(parsed_public.to_bytes(), keys.public_key_bytes());

    let signing_hex = keys.signing_key_hex();
    assert_eq!(signing_hex.len(), 64);
    let parsed_signing = parse_signing_key_hex(&signing_hex).expect("signing key must parse");
    assert_eq!(parsed_signing.to_bytes(), keys.signing_key_bytes());
    assert_eq!(
        verifying_key_hex_from_signing(&parsed_signing),
        public_hex,
        "the public key must be derivable from the signing key"
    );

    // Broken input must be rejected instead of silently accepted.
    assert!(parse_signing_key_hex("not-hex").is_none());
    assert!(parse_verifying_key_hex("00").is_none());
}

#[test]
fn test_server_key_file_is_created_once_and_reused() {
    let mut path: PathBuf = std::env::temp_dir();
    path.push(format!(
        "truckroad_server_key_{}_{}.hex",
        std::process::id(),
        now_secs()
    ));
    let _ = std::fs::remove_file(&path);

    let created = load_or_create_server_key(&path).expect("key must be created");
    assert!(path.exists(), "the server key file must be persisted");

    let loaded = load_or_create_server_key(&path).expect("key must be loaded");
    assert_eq!(
        created.public_key_bytes(),
        loaded.public_key_bytes(),
        "the persisted key must be reused, not regenerated"
    );
    assert_eq!(created.signing_key_bytes(), loaded.signing_key_bytes());

    // A ticket signed by the loaded key verifies against the stored public key.
    let ticket = create_ticket(&loaded.signing, STEAM_ID, USERNAME, now_secs(), &random_nonce());
    assert_eq!(
        verify_ticket(&loaded.verifying, &ticket, STEAM_ID, USERNAME, 300),
        Ok(())
    );

    let _ = std::fs::remove_file(&path);
}

#[test]
fn test_no_hardcoded_secret_is_embedded_in_the_crate() {
    // The old scheme shipped `MASTER_SECRET` inside the binary, which let any
    // player forge a ticket for the founder account. The constant and its
    // fallback helper must not exist any more.
    let crypto_source = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("src/crypto.rs");
    let source = std::fs::read_to_string(&crypto_source)
        .expect("shared/src/crypto.rs must be readable");

    assert!(
        !source.contains("MASTER_SECRET"),
        "shared/src/crypto.rs must not mention MASTER_SECRET any more"
    );
    assert!(
        !source.contains("TRMP-V3-RUST-SECRET-KEY"),
        "the legacy hardcoded secret must be gone"
    );
    assert!(
        !source.contains("get_effective_master_secret"),
        "the legacy secret fallback helper must be gone"
    );
    assert!(
        !source.contains("TRMP_SERVER_SECRET"),
        "the legacy symmetric secret environment variable must be gone"
    );
}

#[test]
fn test_nonce_bytes_are_carried_on_the_wire() {
    // The nonce is bound into the signature; the wire only carries
    // TICKET_NONCE_BYTES of it because of the 127 character budget.
    assert!(TICKET_NONCE_BYTES <= 16);

    let keys = TicketKeyPair::generate();
    let nonce = random_nonce();
    let ticket = create_ticket(&keys.signing, STEAM_ID, USERNAME, now_secs(), &nonce);

    assert_eq!(
        verify_ticket(&keys.verifying, &ticket, STEAM_ID, USERNAME, 300),
        Ok(())
    );

    // A different nonce must produce a different ticket.
    let other = create_ticket(&keys.signing, STEAM_ID, USERNAME, now_secs(), &random_nonce());
    assert_ne!(ticket, other);
}

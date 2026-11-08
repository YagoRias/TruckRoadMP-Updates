use std::fs;
use std::path::PathBuf;
use std::ptr::null_mut;
use std::time::{SystemTime, UNIX_EPOCH};
use crate::types::{AccountRecord, AccountVault, SessionPayload, UserObject};
use truckroad_shared::crypto;

#[repr(C)]
struct DataBlob {
    cb_data: u32,
    pb_data: *mut u8,
}

#[link(name = "crypt32")]
extern "system" {
    fn CryptProtectData(
        p_data_in: *const DataBlob,
        sz_data_descr: *const u16,
        p_optional_entropy: *const DataBlob,
        pv_reserved: *mut std::ffi::c_void,
        p_prompt_struct: *mut std::ffi::c_void,
        dw_flags: u32,
        p_data_out: *mut DataBlob,
    ) -> i32;

    fn CryptUnprotectData(
        p_data_in: *const DataBlob,
        ppsz_data_descr: *mut *mut u16,
        p_optional_entropy: *const DataBlob,
        pv_reserved: *mut std::ffi::c_void,
        p_prompt_struct: *mut std::ffi::c_void,
        dw_flags: u32,
        p_data_out: *mut DataBlob,
    ) -> i32;
}

#[link(name = "kernel32")]
extern "system" {
    fn LocalFree(h_mem: *mut std::ffi::c_void) -> *mut std::ffi::c_void;
}

#[link(name = "bcrypt")]
extern "system" {
    fn BCryptGenRandom(
        h_algorithm: *mut std::ffi::c_void,
        pb_buffer: *mut u8,
        cb_buffer: u32,
        dw_flags: u32,
    ) -> i32;
}

const BCRYPT_USE_SYSTEM_PREFERRED_RNG: u32 = 0x00000002;

pub fn generate_secure_salt() -> [u8; 16] {
    let mut salt = [0u8; 16];
    let res = unsafe {
        BCryptGenRandom(
            null_mut(),
            salt.as_mut_ptr(),
            salt.len() as u32,
            BCRYPT_USE_SYSTEM_PREFERRED_RNG,
        )
    };
    if res != 0 {
        let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let pid = std::process::id();
        let ptr_val = &salt as *const _ as usize;
        let mix = format!("{}:{}:{:016X}", now, pid, ptr_val);
        let h = crypto::sha256(mix.as_bytes());
        salt.copy_from_slice(&h[..16]);
    }
    salt
}

pub fn dpapi_encrypt(data: &[u8]) -> Result<Vec<u8>, String> {
    unsafe {
        let in_blob = DataBlob {
            cb_data: data.len() as u32,
            pb_data: data.as_ptr() as *mut u8,
        };
        let mut out_blob = DataBlob {
            cb_data: 0,
            pb_data: null_mut(),
        };
        let ok = CryptProtectData(
            &in_blob,
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
            1, // CRYPTPROTECT_UI_FORBIDDEN
            &mut out_blob,
        );
        if ok != 0 && !out_blob.pb_data.is_null() {
            let slice = std::slice::from_raw_parts(out_blob.pb_data, out_blob.cb_data as usize);
            let result = slice.to_vec();
            LocalFree(out_blob.pb_data as *mut _);
            Ok(result)
        } else {
            Err("CryptProtectData failed".to_string())
        }
    }
}

pub fn dpapi_decrypt(data: &[u8]) -> Result<Vec<u8>, String> {
    unsafe {
        let in_blob = DataBlob {
            cb_data: data.len() as u32,
            pb_data: data.as_ptr() as *mut u8,
        };
        let mut out_blob = DataBlob {
            cb_data: 0,
            pb_data: null_mut(),
        };
        let ok = CryptUnprotectData(
            &in_blob,
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
            1, // CRYPTPROTECT_UI_FORBIDDEN
            &mut out_blob,
        );
        if ok != 0 && !out_blob.pb_data.is_null() {
            let slice = std::slice::from_raw_parts(out_blob.pb_data, out_blob.cb_data as usize);
            let result = slice.to_vec();
            LocalFree(out_blob.pb_data as *mut _);
            Ok(result)
        } else {
            Err("CryptUnprotectData failed".to_string())
        }
    }
}

fn get_appdata_dir() -> PathBuf {
    if let Ok(appdata) = std::env::var("APPDATA") {
        let p = PathBuf::from(appdata).join("truckroad-launcher");
        let _ = fs::create_dir_all(&p);
        p
    } else {
        let p = PathBuf::from("truckroad-data");
        let _ = fs::create_dir_all(&p);
        p
    }
}

pub fn get_vault_path() -> PathBuf {
    get_appdata_dir().join("truckroad_accounts_vault.dat")
}

pub fn get_session_path() -> PathBuf {
    get_appdata_dir().join("truckroad_auth_session.dat")
}

pub fn encrypt_payload(json_bytes: &[u8]) -> String {
    if let Ok(enc) = dpapi_encrypt(json_bytes) {
        format!("DPAPI:{}", crypto::hex_encode(&enc))
    } else {
        // Fallback: simple base64 / hex obfuscation if DPAPI fails
        format!("PLAIN:{}", crypto::hex_encode(json_bytes))
    }
}

pub fn decrypt_payload(raw_str: &str) -> Option<Vec<u8>> {
    let clean = raw_str.trim();
    if clean.starts_with("DPAPI:") {
        let hex_data = &clean[6..];
        let bytes = hex_decode(hex_data)?;
        dpapi_decrypt(&bytes).ok()
    } else if clean.starts_with("PLAIN:") {
        let hex_data = &clean[6..];
        hex_decode(hex_data)
    } else {
        // Try direct JSON
        Some(clean.as_bytes().to_vec())
    }
}

fn hex_decode(s: &str) -> Option<Vec<u8>> {
    if s.len() % 2 != 0 {
        return None;
    }
    let mut bytes = Vec::with_capacity(s.len() / 2);
    for i in (0..s.len()).step_by(2) {
        let byte = u8::from_str_radix(&s[i..i + 2], 16).ok()?;
        bytes.push(byte);
    }
    Some(bytes)
}

pub fn load_local_vault() -> AccountVault {
    let path = get_vault_path();
    if path.exists() {
        if let Ok(content) = fs::read_to_string(&path) {
            if let Some(dec) = decrypt_payload(&content) {
                if let Ok(vault) = serde_json::from_slice::<AccountVault>(&dec) {
                    return vault;
                }
            }
        }
    }
    let mut vault = AccountVault::default();
    if std::env::var("TRUCKROAD_AUTO_SEED_FOUNDER").map(|v| v == "1").unwrap_or(false)
        || std::env::var("TRUCKROAD_FOUNDER_PASSWORD").is_ok()
    {
        ensure_founder_account(&mut vault);
    }
    vault
}

pub fn save_local_vault(vault: &AccountVault) {
    let path = get_vault_path();
    if let Ok(json_bytes) = serde_json::to_vec(vault) {
        let enc = encrypt_payload(&json_bytes);
        let _ = fs::write(path, enc);
    }
}

pub fn hash_password(password: &str) -> (String, String) {
    let salt = generate_secure_salt();
    let salt_hex = crypto::hex_encode(&salt);
    let combined = format!("{}:{}", salt_hex, password);
    let hash = crypto::sha256(combined.as_bytes());
    let hash_hex = crypto::hex_encode(&hash);
    (salt_hex, hash_hex)
}

pub fn verify_password(password: &str, salt_hex: &str, expected_hash_hex: &str) -> bool {
    let combined = format!("{}:{}", salt_hex, password);
    let hash = crypto::sha256(combined.as_bytes());
    let calculated_hex = crypto::hex_encode(&hash);
    calculated_hex.eq_ignore_ascii_case(expected_hash_hex)
}

pub fn generate_secure_founder_password() -> String {
    const CHARSET: &[u8] = b"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    let mut buf = [0u8; 24];
    let res = unsafe {
        BCryptGenRandom(
            null_mut(),
            buf.as_mut_ptr(),
            buf.len() as u32,
            BCRYPT_USE_SYSTEM_PREFERRED_RNG,
        )
    };
    if res != 0 {
        for (i, b) in buf.iter_mut().enumerate() {
            let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
            let pid = std::process::id();
            let mix = format!("{}:{}:{}:{}", now, pid, i, b as *const _ as usize);
            let h = crypto::sha256(mix.as_bytes());
            *b = h[0];
        }
    }
    buf.iter().map(|&b| CHARSET[(b as usize) % CHARSET.len()] as char).collect()
}

pub fn ensure_founder_account(vault: &mut AccountVault) {
    if !vault.users.contains_key("yagome") {
        let (founder_pass, was_generated) = if let Ok(val) = std::env::var("TRUCKROAD_FOUNDER_PASSWORD") {
            let trimmed = val.trim().to_string();
            if !trimmed.is_empty() {
                (trimmed, false)
            } else {
                (generate_secure_founder_password(), true)
            }
        } else if let Ok(val) = std::env::var("TRUCKROAD_DEFAULT_ADMIN_PASS") {
            let trimmed = val.trim().to_string();
            if !trimmed.is_empty() {
                (trimmed, false)
            } else {
                (generate_secure_founder_password(), true)
            }
        } else {
            (generate_secure_founder_password(), true)
        };

        let (salt_hex, hash_hex) = hash_password(&founder_pass);
        vault.users.insert(
            "yagome".to_string(),
            AccountRecord {
                salt_hex,
                hash_hex,
                user: UserObject {
                    id: 1,
                    username: "YAGOME".to_string(),
                    display_name: "YAGOME".to_string(),
                    email: "demir@truckroadmp.com".to_string(),
                    role: "Proje Sahibi & Kurucu".to_string(),
                    level: 100,
                    vtc: "TruckRoad Official VTC".to_string(),
                    country: "TR".to_string(),
                    steam_id: Some("76561198888313060".to_string()),
                    steam_id64: Some("76561198888313060".to_string()),
                    verified_steam: true,
                    ets2_verified: true,
                    ets2_playtime_hours: 1210.1,
                    auth_provider: "steam".to_string(),
                    registered_date: "2026-01-01".to_string(),
                },
            },
        );
        save_local_vault(vault);
        sync_account_to_server_json("76561198888313060", "YAGOME", "demir@truckroadmp.com");
        if was_generated {
            println!("[SECURITY] TRUCKROAD_FOUNDER_PASSWORD not set. Generated initial founder password: {}", founder_pass);
        } else {
            println!("[SECURITY] Founder account initialized from environment variable.");
        }
    }
}

pub fn generate_session_token(prefix: &str) -> String {
    let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
    let seed = format!("{}:{}:{:08X}", prefix, now, std::process::id());
    let hash = crypto::sha256(seed.as_bytes());
    format!("{}_{}", prefix, &crypto::hex_encode(&hash)[..32])
}

pub fn current_iso_timestamp() -> String {
    let now_secs = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_secs();
    let days = now_secs / 86400;
    let rem_secs = now_secs % 86400;
    let hours = rem_secs / 3600;
    let minutes = (rem_secs % 3600) / 60;
    let seconds = rem_secs % 60;
    let (year, month, day) = days_to_ymd(days);
    format!("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}Z", year, month, day, hours, minutes, seconds)
}

fn days_to_ymd(days: u64) -> (u32, u32, u32) {
    let z = days + 719468;
    let era = z / 146097;
    let doe = z - era * 146097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = if m <= 2 { y + 1 } else { y };
    (y as u32, m as u32, d as u32)
}

pub fn sync_account_to_server_json(steam_id: &str, username: &str, email: &str) {
    for base in &[
        PathBuf::from("."),
        PathBuf::from(".."),
        PathBuf::from("D:\\TruckRoadMP"),
        PathBuf::from("D:\\TruckRoadMP\\bin"),
        PathBuf::from("D:\\TruckRoadMP\\server-deploy-vds"),
    ] {
        let acc_file = base.join("accounts.json");
        if acc_file.exists() {
            if let Ok(raw) = fs::read_to_string(&acc_file) {
                if let Ok(mut parsed) = serde_json::from_str::<serde_json::Value>(&raw) {
                    let now_secs = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_secs();
                    let sid_num = steam_id.parse::<u64>().unwrap_or(0);
                    let email_hash = if steam_id == "76561198888313060" {
                        "founder".to_string()
                    } else {
                        crypto::hex_encode(&crypto::sha256(email.to_lowercase().trim().as_bytes()))[..16].to_string()
                    };

                    let new_record = serde_json::json!({
                        "steam_id": sid_num,
                        "username": username,
                        "email": email,
                        "email_hash": email_hash,
                        "registered_at": now_secs,
                        "last_seen_at": now_secs
                    });

                    let mut updated = false;

                    // Handle { "accounts": [ ... ] } (standard server format)
                    if let Some(arr) = parsed.get_mut("accounts").and_then(|v| v.as_array_mut()) {
                        let mut found = false;
                        for item in arr.iter_mut() {
                            let item_sid = item.get("steam_id")
                                .map(|v| v.as_u64().map(|n| n.to_string()).unwrap_or_else(|| v.as_str().unwrap_or("").to_string()))
                                .unwrap_or_default();
                            let item_user = item.get("username").and_then(|v| v.as_str()).unwrap_or("");
                            if item_sid == steam_id || item_user.eq_ignore_ascii_case(username) {
                                found = true;
                                if let Some(obj) = item.as_object_mut() {
                                    if !email.is_empty() {
                                        obj.insert("email".to_string(), serde_json::json!(email));
                                    }
                                    obj.insert("last_seen_at".to_string(), serde_json::json!(now_secs));
                                    updated = true;
                                }
                                break;
                            }
                        }
                        if !found {
                            arr.push(new_record.clone());
                            updated = true;
                        }
                    } else if let Some(arr) = parsed.as_array_mut() {
                        // Fallback: top-level array
                        let mut found = false;
                        for item in arr.iter_mut() {
                            let item_sid = item.get("steam_id")
                                .map(|v| v.as_u64().map(|n| n.to_string()).unwrap_or_else(|| v.as_str().unwrap_or("").to_string()))
                                .unwrap_or_default();
                            let item_user = item.get("username").and_then(|v| v.as_str()).unwrap_or("");
                            if item_sid == steam_id || item_user.eq_ignore_ascii_case(username) {
                                found = true;
                                if let Some(obj) = item.as_object_mut() {
                                    if !email.is_empty() {
                                        obj.insert("email".to_string(), serde_json::json!(email));
                                    }
                                    obj.insert("last_seen_at".to_string(), serde_json::json!(now_secs));
                                    updated = true;
                                }
                                break;
                            }
                        }
                        if !found {
                            arr.push(new_record);
                            updated = true;
                        }
                    }

                    if updated {
                        let _ = fs::write(&acc_file, serde_json::to_string_pretty(&parsed).unwrap_or_default());
                    }
                }
            }
        }
    }
}

pub fn get_active_session() -> Option<SessionPayload> {
    let path = get_session_path();
    if path.exists() {
        if let Ok(content) = fs::read_to_string(&path) {
            if let Some(dec) = decrypt_payload(&content) {
                if let Ok(session) = serde_json::from_slice::<SessionPayload>(&dec) {
                    let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_millis() as u64;
                    if session.expires_at > now {
                        return Some(session);
                    } else {
                        let _ = fs::remove_file(&path);
                    }
                }
            }
        }
    }
    None
}

pub fn save_active_session(session: &SessionPayload) {
    let path = get_session_path();
    if let Ok(json_bytes) = serde_json::to_vec(session) {
        let enc = encrypt_payload(&json_bytes);
        let _ = fs::write(path, enc);
    }
}

pub fn clear_active_session() {
    let path = get_session_path();
    let _ = fs::remove_file(path);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_hash_and_verify_password() {
        let (salt, hash) = hash_password("SuperSecret123!");
        assert!(verify_password("SuperSecret123!", &salt, &hash));
        assert!(!verify_password("WrongPassword!", &salt, &hash));
    }

    #[test]
    fn test_generate_session_token_and_iso_timestamp() {
        let token = generate_session_token("tr_jwt");
        assert!(token.starts_with("tr_jwt_"));
        assert!(token.len() >= 35);

        let iso = current_iso_timestamp();
        assert!(iso.ends_with('Z'));
        assert!(iso.contains('T'));
        assert_eq!(iso.len(), 20); // YYYY-MM-DDTHH:MM:SSZ
    }

    #[test]
    fn test_days_to_ymd() {
        assert_eq!(days_to_ymd(0), (1970, 1, 1));
        // 2026-11-07: unix day 20764
        assert_eq!(days_to_ymd(20764), (2026, 11, 7));
        assert_eq!(days_to_ymd(20765), (2026, 11, 8));
    }

    #[test]
    fn test_generate_secure_founder_password() {
        let pass = generate_secure_founder_password();
        assert_eq!(pass.len(), 24);
        assert!(pass.chars().all(|c| c.is_ascii_alphanumeric()));
    }

    #[test]
    fn test_ensure_founder_account_dynamic() {
        let mut vault = AccountVault::default();
        ensure_founder_account(&mut vault);
        assert!(vault.users.contains_key("yagome"));
        let rec = vault.users.get("yagome").unwrap();
        assert_eq!(rec.user.username, "YAGOME");
        assert_eq!(rec.salt_hex.len(), 32);
        assert_eq!(rec.hash_hex.len(), 64);
    }
}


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
    if let Ok(override_dir) = std::env::var("TRUCKROAD_APPDATA_DIR") {
        if !override_dir.trim().is_empty() {
            let p = PathBuf::from(override_dir);
            let _ = fs::create_dir_all(&p);
            return p;
        }
    }
    #[cfg(test)]
    {
        // KRİTİK KORUMA: Birim testleri ASLA gerçek kullanıcının %APPDATA%
        // vault dosyasını (truckroad_accounts_vault.dat) veya kurucu parolasını
        // ezmemelidir. Önceki kodda `test_ensure_founder_account_dynamic` her
        // `cargo test` çalıştırışında gerçek YAGOME auth_secret'ını sıfırlayıp
        // sunucuyla uyumsuz (INVALID_PROOF) hale getiriyordu!
        let p = std::env::temp_dir().join(format!(
            "truckroad_test_appdata_{}",
            std::process::id()
        ));
        let _ = fs::create_dir_all(&p);
        return p;
    }
    #[cfg(not(test))]
    {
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
}

pub fn get_vault_path() -> PathBuf {
    get_appdata_dir().join("truckroad_accounts_vault.dat")
}

pub fn get_session_path() -> PathBuf {
    get_appdata_dir().join("truckroad_auth_session.dat")
}

/// Üretilen kurucu parolasının yazıldığı DPAPI korumalı dosya.
pub fn get_founder_credentials_path() -> PathBuf {
    get_appdata_dir().join("truckroad_founder_password.dat")
}

/// Kurucu parolasını mevcut DPAPI korumalı depoya yazar ve dosya yolunu döner.
///
/// GÜVENLİK: Parola konsola ASLA basılmaz (stdout log dosyalarına ve ekran
/// görüntülerine yazılabilir) ve düz metin olarak diske düşmez - dosya DPAPI ile
/// şifrelenir, yani sadece aynı Windows kullanıcısı okuyabilir.
fn store_founder_password(password: &str) -> Result<PathBuf, String> {
    let path = get_founder_credentials_path();
    let enc = encrypt_payload(password.as_bytes())?;
    fs::write(&path, enc).map_err(|e| format!("dosya yazılamadı: {}", e))?;
    Ok(path)
}

/// Şifreler ve oturum verileri DPAPI ile korunur.
///
/// GÜVENLİK: DPAPI başarısız olursa eski davranış veriyi `PLAIN:<hex>`
/// olarak DÜZ METİN yazıyordu - hesap parola hash'leri ve oturum token'ı
/// diskte okunabilir halde kalıyordu. Artık bu YAZILMAZ: şifreleme
/// başarısız olursa kayıt hiç yapılmaz (fail-closed).
///
/// `decrypt_payload` eski `PLAIN:` kayıtlarını OKUMAYA devam eder (mevcut
/// kurulumların bozulmaması için), ama artık hiçbir yeni `PLAIN:` kayıt
/// oluşturulmaz.
pub fn encrypt_payload(json_bytes: &[u8]) -> Result<String, String> {
    match dpapi_encrypt(json_bytes) {
        Ok(enc) => Ok(format!("DPAPI:{}", crypto::hex_encode(&enc))),
        Err(e) => Err(format!(
            "DPAPI şifreleme başarısız ({}): veri düz metin olarak KAYDEDİLMEDİ. \
             Windows kullanıcı profiliyle DPAPI erişimi bozulmuş olabilir.",
            e
        )),
    }
}

pub fn decrypt_payload(raw_str: &str) -> Option<Vec<u8>> {
    let clean = raw_str.trim();
    if clean.starts_with("DPAPI:") {
        let hex_data = &clean[6..];
        let bytes = hex_decode(hex_data)?;
        dpapi_decrypt(&bytes).ok()
    } else if clean.starts_with("PLAIN:") {
        // LEGACY-SUPPORT: Eski sürümlerin yazdığı düz metin kayıtlar okunabilir
        // durumda kalır, ama bir daha ASLA yazılmaz.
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

/// Kayıtları DPAPI ile korunmuş olarak diske yazar.
///
/// GÜVENLİK: DPAPI şifrelemesi başarısız olursa KAYIT YAPILMAZ (fail-closed).
/// Düz metin bir vault, parola hash'lerini ve oturum token'ını okunabilir halde
/// bırakırdı.
pub fn save_local_vault(vault: &AccountVault) -> Result<(), String> {
    let path = get_vault_path();
    let json_bytes = serde_json::to_vec(vault).map_err(|e| format!("serileştirilemedi: {}", e))?;
    let enc = encrypt_payload(&json_bytes)?;
    fs::write(path, enc).map_err(|e| format!("dosyaya yazılamadı: {}", e))
}

// -----------------------------------------------------------------------------
// Password hashing (PBKDF2-HMAC-SHA256)
// -----------------------------------------------------------------------------
//
// GÜVENLİK: Eski sürüm parolayı TEK bir SHA-256 turu ile özetliyordu
// (`sha256(salt + ":" + password)`). Tek tur SHA-256 modern GPU ile saniyeler
// içinde kırılabilir - parola hash'leri sızdırıldığında hesaplar ele geçirilebilir.
//
// Yeni (SÜRÜMLÜ) format:
//     hash_hex = "pbkdf2-sha256$<iterasyon>$<hex özet>"
//     salt_hex = "<32 hex karakter>"  -> kayıt başına rastgele 16 byte
// Eski (tek SHA-256) format hâlâ OKUNUR; başarılı girişten sonra kayıt sessizce
// yeni formata yeniden yazılır - mevcut kullanıcılar kilitlenmez.

/// KDF algoritmasının adı - hash formatının sürüm etiketi olarak da kullanılır.
pub const PASSWORD_HASH_ALGO: &str = "pbkdf2-sha256";
/// PBKDF2 iterasyon sayısı (>= 100000 gereksinimi).
pub const PASSWORD_HASH_ITERATIONS: u32 = 210_000;

/// PBKDF2-HMAC-SHA256 (RFC 8018) - saf Rust, ek bağımlılık gerektirmez.
///
/// DK = T1 || T2 || ... || Tl
/// Ti = F(P, S, c, i), F = U1 xor U2 xor ... xor Uc, U1 = PRF(P, S || INT(i)),
/// Uj = PRF(P, U(j-1)), PRF = HMAC-SHA256
pub fn pbkdf2_hmac_sha256(password: &[u8], salt: &[u8], iterations: u32, dk_len: usize) -> Vec<u8> {
    let mut out: Vec<u8> = Vec::with_capacity(dk_len);
    let mut block_index: u32 = 1;

    while out.len() < dk_len {
        // U1 = PRF(P, S || INT_32_BE(i))
        let mut seed = Vec::with_capacity(salt.len() + 4);
        seed.extend_from_slice(salt);
        seed.extend_from_slice(&block_index.to_be_bytes());

        let mut u = crypto::hmac_sha256(password, &seed);
        let mut t = u;

        for _ in 1..iterations {
            u = crypto::hmac_sha256(password, &u);
            for (tb, ub) in t.iter_mut().zip(u.iter()) {
                *tb ^= *ub;
            }
        }

        out.extend_from_slice(&t);
        block_index = block_index.wrapping_add(1);
    }

    out.truncate(dk_len);
    out
}

/// Yeni formatta bir parola özeti üretir: (salt_hex, hash_hex).
pub fn hash_password(password: &str) -> (String, String) {
    let salt = generate_secure_salt();
    let salt_hex = crypto::hex_encode(&salt);
    let dk = pbkdf2_hmac_sha256(
        password.as_bytes(),
        &salt,
        PASSWORD_HASH_ITERATIONS,
        32,
    );
    let hash_hex = format!(
        "{}${}${}",
        PASSWORD_HASH_ALGO,
        PASSWORD_HASH_ITERATIONS,
        crypto::hex_encode(&dk)
    );
    (salt_hex, hash_hex)
}

/// Ayrıştırır: "pbkdf2-sha256$<iterasyon>$<hex özet>".
/// Sürümlü olmayan (eski) formatlar için `None` döner.
fn parse_versioned_hash(hash_hex: &str) -> Option<(String, u32, String)> {
    let mut parts = hash_hex.split('$');
    let algo = parts.next()?.trim().to_string();
    if algo != PASSWORD_HASH_ALGO {
        return None;
    }
    let iterations: u32 = parts.next()?.trim().parse().ok()?;
    if iterations == 0 {
        return None;
    }
    let digest = parts.next()?.trim().to_string();
    if parts.next().is_some() || digest.len() < 2 || digest.len() % 2 != 0 {
        return None;
    }
    Some((algo, iterations, digest))
}

/// Bir parolayı saklanan hash'e karşı doğrular.
///
/// Hem yeni (PBKDF2) formatı hem de eski (tek SHA-256) formatı kabul eder - eski
/// kayıtlar "migration" yoluyla yeni formata taşınır.
pub fn verify_password(password: &str, salt_hex: &str, expected_hash_hex: &str) -> bool {
    if let Some((_algo, iterations, digest_hex)) = parse_versioned_hash(expected_hash_hex) {
        let salt = match hex_decode(salt_hex) {
            Some(s) => s,
            None => return false,
        };
        let dk = pbkdf2_hmac_sha256(
            password.as_bytes(),
            &salt,
            iterations,
            digest_hex.len() / 2,
        );
        return crypto::hex_encode(&dk).eq_ignore_ascii_case(&digest_hex);
    }

    // LEGACY: tek SHA-256 turu (`sha256(salt_hex + ":" + password)`).
    let combined = format!("{}:{}", salt_hex, password);
    let hash = crypto::sha256(combined.as_bytes());
    crypto::hex_encode(&hash).eq_ignore_ascii_case(expected_hash_hex)
}

/// Kayıt hâlâ eski (tek SHA-256) formatta mı? Başarılı girişten sonra `hash_password`
/// ile yeni formata taşınmalı.
pub fn password_hash_needs_rehash(_salt_hex: &str, hash_hex: &str) -> bool {
    parse_versioned_hash(hash_hex).is_none()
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

        // GÜVENLİK: Üretilen parola önce güvenli dosyaya yazılır. Yazılamazsa
        // hesap HİÇ OLUŞTURULMAZ - kimsenin bilmediği bir parolayla kurulmuş bir
        // hesap sahibi kilitlerdi.
        let pw_path = if was_generated {
            match store_founder_password(&founder_pass) {
                Ok(p) => Some(p),
                Err(e) => {
                    eprintln!(
                        "[SECURITY] Kurucu parolası güvenli dosyaya yazılamadı ({}): hesap oluşturulmuyor.",
                        e
                    );
                    None
                }
            }
        } else {
            None
        };
        if was_generated && pw_path.is_none() {
            return;
        }

        let (salt_hex, hash_hex) = hash_password(&founder_pass);
        vault.users.insert(
            "yagome".to_string(),
            AccountRecord {
                salt_hex,
                hash_hex,
                auth_secret: generate_auth_secret(),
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
        if let Err(e) = save_local_vault(vault) {
            eprintln!("[SECURITY] Kurucu hesabı kaydedilemedi (düz metne düşülmez): {}", e);
        }
        sync_account_to_server_json("76561198888313060", "YAGOME", "demir@truckroadmp.com");
        if let Some(pw_path) = pw_path {
            // GÜVENLİK: Kurucu parolası ASLA stdout'a basılmaz - konsol
            // çıktısı log dosyalarına ve ekran görüntülerine yazılabilir.
            // Parola DPAPI ile korumalı bir dosyaya yazılır ve yalnızca
            // DOSYA YOLU bildirilir.
            println!(
                "[SECURITY] Kurucu parolası üretildi ve DPAPI ile korunan '{}' dosyasına yazıldı. Parola konsola basılmadı.",
                pw_path.display()
            );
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

/// Returns the account's identity secret, creating it on first use.
///
/// The secret is 32 random bytes. It is stored inside the DPAPI protected
/// vault (so it never touches the disk in the clear) and synced to the
/// server's account database, where the server uses it to verify the launcher's
/// identity when it asks for a signed session ticket.
///
/// This is what breaks the "embedded master secret" problem: the launcher
/// never holds a SIGNING key, so extracting the binary yields nothing that
/// lets an attacker mint tickets.
pub fn get_or_create_auth_secret(steam_id: &str, username: &str) -> String {
    let mut vault = load_local_vault();
    let key = username.trim().to_ascii_lowercase();
    if let Some(rec) = vault.users.get_mut(&key) {
        if !rec.auth_secret.is_empty() {
            return rec.auth_secret.clone();
        }
        let secret = generate_auth_secret();
        rec.auth_secret = secret.clone();
        let _ = save_local_vault(&vault);
        return secret;
    }
    // Hesap vault'ta yoksa (ör. başka makineden giriş) yeni bir secret üret.
    //
    // GÜVENLİK: Üretilen secret MUTLAKA vault'a yazılmalıdır. Yazılmazsa her
    // çağrıda FARKLI bir secret üretilir ve sunucunun bildiği secret ile
    // eşleşmez - ticket isteği "INVALID_PROOF" ile reddedilir.
    let _ = steam_id;
    let secret = generate_auth_secret();

    // Hesabı vault'a ekle (kayıt yoksa kullanıcı verisi de eksik olabilir).
    let mut record = AccountRecord {
        salt_hex: String::new(),
        hash_hex: String::new(),
        auth_secret: secret.clone(),
        user: UserObject {
            id: 0,
            username: username.to_string(),
            display_name: username.to_string(),
            email: String::new(),
            role: String::new(),
            level: 1,
            vtc: String::new(),
            country: String::new(),
            steam_id: Some(steam_id.to_string()),
            steam_id64: Some(steam_id.to_string()),
            verified_steam: true,
            ets2_verified: false,
            ets2_playtime_hours: 0.0,
            auth_provider: "steam".to_string(),
            registered_date: "".to_string(),
        },
    };
    // Parola hash'i yoksa hesap girişi yapılamaz; yalnızca kimlik sırrı saklanır.
    if record.salt_hex.is_empty() {
        record.salt_hex = crypto::hex_encode(&generate_secure_salt());
        record.hash_hex = crypto::hex_encode(&crypto::sha256(
            format!("{}:{}", record.salt_hex, String::new()).as_bytes(),
        ));
    }
    vault.users.insert(key, record);
    let _ = save_local_vault(&vault);
    secret
}

/// Generates a fresh 32 byte account identity secret as lowercase hex.
pub fn generate_auth_secret() -> String {
    let mut bytes = [0u8; 32];
    #[cfg(windows)]
    {
        let res = unsafe {
            BCryptGenRandom(
                null_mut(),
                bytes.as_mut_ptr(),
                bytes.len() as u32,
                BCRYPT_USE_SYSTEM_PREFERRED_RNG,
            )
        };
        if res == 0 {
            return crypto::hex_encode(&bytes);
        }
    }
    // Fallback: zaman ve adres tabanlı gürültü.
    let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default();
    let mut seed = Vec::with_capacity(48);
    seed.extend_from_slice(&now.as_nanos().to_le_bytes());
    seed.extend_from_slice(&(std::process::id() as u64).to_le_bytes());
    seed.extend_from_slice(&(&bytes as *const _ as usize).to_le_bytes());
    let h = crypto::sha256(&seed);
    bytes.copy_from_slice(&h[..32]);
    crypto::hex_encode(&bytes)
}

pub fn sync_account_to_server_json(steam_id: &str, username: &str, email: &str) {
    // Birim testleri sırasında canlı repo/sunucu accounts.json dosyalarına ASLA
    // yazma! Önceki kodda `cargo test` her çalıştırıldığında `server-deploy-vds/accounts.json`
    // içindeki YAGOME auth_secret değerini rastgele yenisiyle ezip VDS sunucusuyla
    // kalıcı INVALID_PROOF uyumsuzluğu yaratıyordu.
    if cfg!(test) {
        return;
    }
    let auth_secret = get_or_create_auth_secret(steam_id, username);
    for base in &[
        PathBuf::from("."),
        PathBuf::from(".."),
        PathBuf::from("D:\\TruckRoadMP"),
        PathBuf::from("D:\\TruckRoadMP\\bin"),
        PathBuf::from("D:\\TruckRoadMP\\server-deploy-vds"),
    ] {
        let acc_file = base.join("accounts.json");
        let _ = sync_account_to_json_file(&acc_file, steam_id, username, email, &auth_secret);
    }
}

pub fn sync_account_to_json_file(
    acc_file: &std::path::Path,
    steam_id: &str,
    username: &str,
    email: &str,
    auth_secret: &str,
) -> bool {
    if !acc_file.exists() {
        return false;
    }
    let raw = match fs::read_to_string(acc_file) {
        Ok(r) => r,
        Err(_) => return false,
    };
    let mut parsed = match serde_json::from_str::<serde_json::Value>(&raw) {
        Ok(v) => v,
        Err(_) => return false,
    };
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
        "auth_secret": auth_secret,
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
                    obj.insert("auth_secret".to_string(), serde_json::json!(auth_secret));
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
                    obj.insert("auth_secret".to_string(), serde_json::json!(auth_secret));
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
        return fs::write(acc_file, serde_json::to_string_pretty(&parsed).unwrap_or_default()).is_ok();
    }
    false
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

/// Oturumu DPAPI ile korunmuş olarak diske yazar (fail-closed).
pub fn save_active_session(session: &SessionPayload) -> Result<(), String> {
    let path = get_session_path();
    let json_bytes = serde_json::to_vec(session).map_err(|e| format!("serileştirilemedi: {}", e))?;
    let enc = encrypt_payload(&json_bytes)?;
    fs::write(path, enc).map_err(|e| format!("dosyaya yazılamadı: {}", e))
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

        // Yeni format sürümlüdür ve PBKDF2 kullanır.
        assert!(hash.starts_with(&format!("{}$", PASSWORD_HASH_ALGO)));
        assert!(!password_hash_needs_rehash(&salt, &hash));

        // Kayıt başına rastgele salt: iki hash aynı parola için bile farklı olmalı.
        let (salt2, hash2) = hash_password("SuperSecret123!");
        assert_ne!(salt, salt2);
        assert_ne!(hash, hash2);
    }

    #[test]
    fn test_legacy_single_sha256_hash_is_still_verified() {
        // Eski format: sha256(salt_hex + ":" + password)
        let salt = "00112233445566778899aabbccddeeff";
        let legacy = crypto::hex_encode(&crypto::sha256(
            format!("{}:{}", salt, "SuperSecret123!").as_bytes(),
        ));
        assert!(verify_password("SuperSecret123!", salt, &legacy));
        assert!(!verify_password("WrongPassword!", salt, &legacy));

        // Eski format "yeniden hash'lenmeli" olarak işaretlenir.
        assert!(password_hash_needs_rehash(salt, &legacy));
    }

    #[test]
    fn test_pbkdf2_hmac_sha256_known_vectors() {
        // RFC 7914 / yaygın PBKDF2-HMAC-SHA256 test vektörleri
        let v1 = pbkdf2_hmac_sha256(b"password", b"salt", 1, 32);
        assert_eq!(
            crypto::hex_encode(&v1),
            "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"
        );
        let v2 = pbkdf2_hmac_sha256(b"password", b"salt", 2, 32);
        assert_eq!(
            crypto::hex_encode(&v2),
            "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43"
        );
        let v3 = pbkdf2_hmac_sha256(b"password", b"salt", 4096, 32);
        assert_eq!(
            crypto::hex_encode(&v3),
            "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"
        );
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
        // Yeni format: "pbkdf2-sha256$<iterasyon>$<64 hex özet>"
        assert!(rec.hash_hex.starts_with(&format!("{}$", PASSWORD_HASH_ALGO)));
        let digest = rec.hash_hex.rsplit('$').next().unwrap_or("");
        assert_eq!(digest.len(), 64);
        assert!(digest.chars().all(|c| c.is_ascii_hexdigit()));
        assert!(!password_hash_needs_rehash(&rec.salt_hex, &rec.hash_hex));
        // Vault path MUST stay inside temp dir during tests so production AppData is never overwritten!
        assert!(
            get_vault_path().starts_with(std::env::temp_dir()),
            "test vault path {:?} must be isolated under temp_dir",
            get_vault_path()
        );
    }

    #[test]
    fn test_sync_account_to_json_file_preserves_other_accounts() {
        let dir = std::env::temp_dir().join(format!("trmp_sync_acc_test_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let file = dir.join("accounts.json");
        fs::write(
            &file,
            r#"{
  "accounts": [
    {
      "steam_id": 76561198888313060,
      "username": "YAGOME",
      "email": "demir@truckroadmp.com",
      "email_hash": "founder",
      "auth_secret": "old_secret",
      "registered_at": 1750000000,
      "last_seen_at": 1750000000
    },
    {
      "steam_id": 76561198999999998,
      "username": "BOT_BETA",
      "email": "",
      "email_hash": "",
      "auth_secret": "bot_secret_keep",
      "registered_at": 1794777337,
      "last_seen_at": 1794777337
    }
  ]
}"#,
        )
        .unwrap();

        assert!(sync_account_to_json_file(
            &file,
            "76561198888313060",
            "YAGOME",
            "demir@truckroadmp.com",
            "new_secret_1234",
        ));

        let parsed: serde_json::Value =
            serde_json::from_str(&fs::read_to_string(&file).unwrap()).unwrap();
        let arr = parsed["accounts"].as_array().unwrap();
        assert_eq!(arr.len(), 2);
        assert_eq!(arr[0]["auth_secret"].as_str().unwrap(), "new_secret_1234");
        assert_eq!(arr[1]["auth_secret"].as_str().unwrap(), "bot_secret_keep");

        let _ = fs::remove_dir_all(&dir);
    }
}


use std::collections::HashMap;
use std::fs::{self, File};
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};
use std::time::Instant;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BanEntry {
    pub steam_id: u64,
    pub player_name: String,
    pub banned_by_steam_id: u64,
    pub reason: String,
    pub banned_at: u64,   // Unix timestamp in seconds
    pub expires_at: u64,  // 0 = permanent, >0 = expiration timestamp in seconds
}

#[derive(Debug, Clone)]
pub struct BanDatabase {
    pub file_path: PathBuf,
    pub roles: HashMap<u64, String>,
    pub bans: HashMap<u64, BanEntry>,
}

#[allow(dead_code)]
impl BanDatabase {
    pub fn new<P: AsRef<Path>>(path: P) -> Self {
        let mut db = Self {
            file_path: path.as_ref().to_path_buf(),
            roles: HashMap::new(),
            bans: HashMap::new(),
        };

        // Seed default owner / admin steam IDs
        db.roles.insert(76561198888313060u64, "Owner".to_string());
        db.roles.insert(76561198000000000u64, "Owner".to_string());
        db.roles.insert(76561198000000001u64, "Admin".to_string());
        db.roles.insert(76561198000000010u64, "Admin".to_string());

        // Read optional ADMIN_STEAM_IDS env var (comma-separated list of 64-bit Steam IDs)
        if let Ok(admins_str) = std::env::var("ADMIN_STEAM_IDS") {
            for part in admins_str.split(',') {
                let trimmed = part.trim();
                if let Ok(steam_id) = trimmed.parse::<u64>() {
                    db.roles.insert(steam_id, "Admin".to_string());
                }
            }
        }

        db
    }

    pub fn load_or_init(&mut self) -> io::Result<()> {
        if !self.file_path.exists() {
            return self.save_atomic();
        }

        let mut file = File::open(&self.file_path)?;
        let mut content = String::new();
        file.read_to_string(&mut content)?;

        self.parse_json(&content);
        Ok(())
    }

    pub fn is_admin(&self, steam_id: u64) -> bool {
        if let Some(role) = self.roles.get(&steam_id) {
            let r = role.to_ascii_lowercase();
            return r == "owner" || r == "admin" || r == "moderator";
        }
        false
    }

    pub fn set_role(&mut self, steam_id: u64, role: &str) -> io::Result<()> {
        self.roles.insert(steam_id, role.to_string());
        self.save_atomic()
    }

    pub fn is_banned(&self, steam_id: u64, now_secs: u64) -> Option<&BanEntry> {
        if let Some(entry) = self.bans.get(&steam_id) {
            if entry.expires_at == 0 || entry.expires_at > now_secs {
                return Some(entry);
            }
        }
        None
    }

    pub fn add_ban(&mut self, entry: BanEntry) -> io::Result<()> {
        self.bans.insert(entry.steam_id, entry);
        self.save_atomic()
    }

    pub fn remove_ban(&mut self, steam_id: u64) -> io::Result<bool> {
        let removed = self.bans.remove(&steam_id).is_some();
        if removed {
            self.save_atomic()?;
        }
        Ok(removed)
    }

    pub fn prune_expired(&mut self, now_secs: u64) -> usize {
        let before = self.bans.len();
        self.bans.retain(|_, entry| entry.expires_at == 0 || entry.expires_at > now_secs);
        let pruned = before - self.bans.len();
        if pruned > 0 {
            let _ = self.save_atomic();
        }
        pruned
    }

    pub fn save_atomic(&self) -> io::Result<()> {
        if let Some(parent) = self.file_path.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)?;
            }
        }

        let temp_path = self.file_path.with_extension("tmp");
        {
            let mut file = File::create(&temp_path)?;
            let json = self.to_json();
            file.write_all(json.as_bytes())?;
            file.flush()?;
        }

        // Atomic file replacement
        if let Err(e) = fs::rename(&temp_path, &self.file_path) {
            // Windows fallback when destination exists
            let _ = fs::remove_file(&self.file_path);
            fs::rename(&temp_path, &self.file_path).map_err(|_| e)?;
        }

        Ok(())
    }

    fn to_json(&self) -> String {
        let mut out = String::with_capacity(2048);
        out.push_str("{\n  \"roles\": {\n");

        let mut role_vec: Vec<_> = self.roles.iter().collect();
        role_vec.sort_by_key(|&(k, _)| *k);
        for (i, (&steam_id, role)) in role_vec.iter().enumerate() {
            out.push_str(&format!("    \"{}\": \"{}\"", steam_id, escape_str(role)));
            if i + 1 < role_vec.len() {
                out.push(',');
            }
            out.push('\n');
        }

        out.push_str("  },\n  \"bans\": [\n");

        let mut ban_vec: Vec<_> = self.bans.values().collect();
        ban_vec.sort_by_key(|b| b.steam_id);
        for (i, ban) in ban_vec.iter().enumerate() {
            out.push_str("    {\n");
            out.push_str(&format!("      \"steam_id\": {},\n", ban.steam_id));
            out.push_str(&format!("      \"player_name\": \"{}\",\n", escape_str(&ban.player_name)));
            out.push_str(&format!("      \"banned_by\": {},\n", ban.banned_by_steam_id));
            out.push_str(&format!("      \"reason\": \"{}\",\n", escape_str(&ban.reason)));
            out.push_str(&format!("      \"banned_at\": {},\n", ban.banned_at));
            out.push_str(&format!("      \"expires_at\": {}\n", ban.expires_at));
            out.push_str("    }");
            if i + 1 < ban_vec.len() {
                out.push(',');
            }
            out.push('\n');
        }

        out.push_str("  ]\n}\n");
        out
    }

    fn parse_json(&mut self, content: &str) {
        // Robust lightweight JSON parser without external crates
        let mut in_roles = false;
        let mut in_bans = false;
        let mut cur_ban: Option<BanEntry> = None;

        for line in content.lines() {
            let trimmed = line.trim();

            if trimmed.starts_with("\"roles\"") {
                in_roles = true;
                in_bans = false;
                continue;
            }

            if trimmed.starts_with("\"bans\"") {
                in_roles = false;
                in_bans = true;
                continue;
            }

            if in_roles {
                if trimmed.starts_with('}') {
                    in_roles = false;
                    continue;
                }
                // e.g. "76561198000000000": "Admin"
                if let Some((k, v)) = parse_kv_string(trimmed) {
                    if let Ok(sid) = k.parse::<u64>() {
                        self.roles.insert(sid, v);
                    }
                }
            } else if in_bans {
                if trimmed.starts_with('{') {
                    cur_ban = Some(BanEntry {
                        steam_id: 0,
                        player_name: String::new(),
                        banned_by_steam_id: 0,
                        reason: String::new(),
                        banned_at: 0,
                        expires_at: 0,
                    });
                } else if trimmed.starts_with('}') {
                    if let Some(b) = cur_ban.take() {
                        if b.steam_id != 0 {
                            self.bans.insert(b.steam_id, b);
                        }
                    }
                } else if let Some(ref mut b) = cur_ban {
                    if trimmed.starts_with("\"steam_id\"") {
                        if let Some(val) = extract_numeric_value(trimmed) {
                            b.steam_id = val;
                        }
                    } else if trimmed.starts_with("\"player_name\"") {
                        if let Some(val) = extract_string_value(trimmed) {
                            b.player_name = val;
                        }
                    } else if trimmed.starts_with("\"banned_by\"") {
                        if let Some(val) = extract_numeric_value(trimmed) {
                            b.banned_by_steam_id = val;
                        }
                    } else if trimmed.starts_with("\"reason\"") {
                        if let Some(val) = extract_string_value(trimmed) {
                            b.reason = val;
                        }
                    } else if trimmed.starts_with("\"banned_at\"") {
                        if let Some(val) = extract_numeric_value(trimmed) {
                            b.banned_at = val;
                        }
                    } else if trimmed.starts_with("\"expires_at\"") {
                        if let Some(val) = extract_numeric_value(trimmed) {
                            b.expires_at = val;
                        }
                    }
                }
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Persistent Account Database & Anti-Impersonation Protection
// -----------------------------------------------------------------------------
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AccountRecord {
    pub steam_id: u64,
    pub username: String,
    pub email: String,
    pub email_hash: String,
    pub registered_at: u64,
    pub last_seen_at: u64,
    /// Account identity secret (hex). The launcher stores the same value in its
    /// DPAPI protected vault and proves possession of it with an HMAC when it
    /// requests a server-signed session ticket.
    ///
    /// This is what allows the server to sign tickets WITHOUT any signing key
    /// ever existing on the client side: the client proves "I am this
    /// account", the server does the signing.
    pub auth_secret: String,
}

#[derive(Debug, Clone)]
pub struct AccountDatabase {
    pub file_path: PathBuf,
    pub accounts: HashMap<String, AccountRecord>, // lowercase BASE username -> record
    /// Bellekteki içerik disktekinden farklı mı? (yazma gerekiyor)
    dirty: bool,
    /// Son disk yazımının zamanı (monotonik).
    last_saved: Instant,
    /// İki yazım arasındaki asgari aralık (saniye).
    ///
    /// `register_or_update` her başarılı girişte çağrıldığı için, her
    /// çağrıda diske yazmak `accounts.json` dosyasını sürekli yeniden
    /// yazıyordu (gereksiz I/O + SSD ömrü + dosya şişmesi). Artık yalnızca
    /// GERÇEKTEN yeni bir hesap oluştuğunda anında yazılır; sadece
    /// `last_seen_at` güncellenen kayıtlar toplu (batch) olarak yazılır.
    pub save_interval_secs: u64,
}

/// Hesap defteri anahtarı: etiketlerden arındırılmış, küçük harfe çevrilmiş
/// kullanıcı adı.
///
/// Kayıtlar TAM OLARAK bu anahtarla eşleştirilir. Anahtarın `base_username`
/// yerine tam ad üzerinden hesaplanması, aynı kullanıcı adının iki farklı
/// SteamID tarafından sahiplenilmesine (hesap ele geçirme) yol açardı.
fn account_key(username: &str) -> String {
    truckroad_shared::packet::extract_base_username(username)
        .trim()
        .to_ascii_lowercase()
}

#[allow(dead_code)]
impl AccountDatabase {
    pub fn new<P: AsRef<Path>>(path: P) -> Self {
        let mut db = Self {
            file_path: path.as_ref().to_path_buf(),
            accounts: HashMap::new(),
            dirty: false,
            last_saved: Instant::now(),
            save_interval_secs: 30,
        };

        // Permanent Founder / Owner binding
        db.accounts.insert("yagome".to_string(), AccountRecord {
            steam_id: 76561198888313060,
            username: "YAGOME".to_string(),
            email: "demir@truckroadmp.com".to_string(),
            email_hash: "founder".to_string(),
            registered_at: 1750000000,
            last_seen_at: 1750000000,
            auth_secret: String::new(),
        });

        db
    }

    pub fn load_or_init(&mut self) -> io::Result<()> {
        if !self.file_path.exists() {
            return self.save_atomic();
        }

        let mut file = File::open(&self.file_path)?;
        let mut content = String::new();
        file.read_to_string(&mut content)?;

        self.parse_json(&content);
        self.last_saved = Instant::now();
        self.dirty = false;
        Ok(())
    }

    pub fn register_or_update(&mut self, steam_id: u64, username: &str, email: &str, email_hash: &str, now_secs: u64) -> Result<(), String> {
        let uname_clean = username.trim();
        let base_name = truckroad_shared::packet::extract_base_username(uname_clean);
        let base_lower = account_key(uname_clean);
        if base_lower.len() < 3 {
            return Err("Kullanıcı adı çok kısa (en az 3 karakter olmalı)!".to_string());
        }

        // Owner protection: "yagome", "founder", "owner", "admin" reserved against impostors (even with tags)
        if (base_lower == "yagome" || base_lower == "founder" || base_lower == "owner") && steam_id != 76561198888313060 {
            return Err(format!(
                "Kullanıcı adı '{}' sunucu kurucusuna (SteamID: 76561198888313060) aittir ve başkası tarafından kullanılamaz!",
                uname_clean
            ));
        }

        // KURAL 1: Var olan bir kullanıcı adı BAŞKA bir SteamID'ye yeniden
        // bağlanamaz (hesap ele geçirme koruması).
        if let Some(existing) = self.accounts.get(&base_lower) {
            if existing.steam_id != steam_id {
                return Err(format!(
                    "Hesap ele geçirme engellendi! '{}' kullanıcı adı SteamID {} hesabına bağlıdır. SteamID {} ile kullanılamaz!",
                    existing.username, existing.steam_id, steam_id
                ));
            }
        }

        // KURAL 2: Bir SteamID ikinci bir kullanıcı adı edinemez (1-to-1
        // bağlama). Test botu aralığı (76561198000000000..76561198000000099)
        // bu kuraldan muaftır.
        if steam_id >= 76561198000000100 {
            if let Some(rec) = self.account_for_steam_id(steam_id) {
                let rec_base_lower = account_key(&rec.username);
                if rec_base_lower != base_lower {
                    return Err(format!(
                        "Bu SteamID ({}) zaten '{}' kullanıcı adına bağlıdır! Başka bir kullanıcı adı ('{}') ile giriş yapılamaz.",
                        steam_id, rec.username, uname_clean
                    ));
                }
            }
        }

        // YENİ hesap mu? Yeni hesaplar ANINDA diske yazılır (nadir ve
        // önemli olaylar). Yalnızca `last_seen_at` güncellenen mevcut kayıtlar
        // toplu (batch) olarak yazılır: her handshake'te dosyayı yeniden
        // yazmak gereksiz I/O demektir (DEFECT 5).
        let is_new_account = !self.accounts.contains_key(&base_lower);

        let entry = self.accounts.entry(base_lower).or_insert_with(|| AccountRecord {
            steam_id,
            username: base_name.to_string(),
            email: email.to_string(),
            email_hash: email_hash.to_string(),
            registered_at: now_secs,
            last_seen_at: now_secs,
            auth_secret: String::new(),
        });

        entry.last_seen_at = now_secs;
        if !email.is_empty() {
            entry.email = email.to_string();
        }
        if !email_hash.is_empty() {
            entry.email_hash = email_hash.to_string();
        }
        self.dirty = true;

        if is_new_account {
            let _ = self.save_now();
        }
        Ok(())
    }

    /// Bir SteamID'nin kayıtlı hesabını döndürür (varsa).
    pub fn account_for_steam_id(&self, steam_id: u64) -> Option<&AccountRecord> {
        self.accounts.values().find(|r| r.steam_id == steam_id)
    }

    /// Bekleyen değişiklikleri diske yazar ve "dirty" bayrağını temizler.
    pub fn save_now(&mut self) -> io::Result<()> {
        self.save_atomic()?;
        self.dirty = false;
        self.last_saved = Instant::now();
        Ok(())
    }

    /// Toplu (batch) yazma: yalnızca bekleyen değişiklik varsa VE
    /// `save_interval_secs` süresi geçtiyse diske yazar.
    ///
    /// Sunucunun periyodik döngüsünde çağrılır. `true` dönerse dosya
    /// yazıldı.
    pub fn flush_if_due(&mut self) -> bool {
        if !self.dirty {
            return false;
        }
        if self.last_saved.elapsed().as_secs() < self.save_interval_secs {
            return false;
        }
        match self.save_now() {
            Ok(()) => true,
            Err(_) => false,
        }
    }

    /// Bekleyen değişiklik var mı?
    pub fn has_pending_changes(&self) -> bool {
        self.dirty
    }

    /// Computes the expected identity proof for a ticket request.
    ///
    /// The launcher proves possession of the account secret with an HMAC over
    /// the request nonce. The server recomputes the same HMAC with the stored
    /// secret and compares it in constant time.
    pub fn identity_proof(
        &self,
        base_username_lower: &str,
        steam_id: u64,
        nonce: &[u8; 16],
        timestamp: u64,
    ) -> Result<String, &'static str> {
        let rec = self
            .accounts
            .get(base_username_lower)
            .ok_or("UNKNOWN_ACCOUNT")?;
        if rec.steam_id != steam_id {
            return Err("ACCOUNT_MISMATCH");
        }
        if rec.auth_secret.is_empty() {
            return Err("NO_AUTH_SECRET");
        }
        let key = match truckroad_shared::crypto::hex_decode(&rec.auth_secret) {
            Some(k) if !k.is_empty() => k,
            _ => return Err("NO_AUTH_SECRET"),
        };
        Ok(truckroad_shared::crypto::identity_proof(
            &key,
            steam_id,
            &rec.username,
            nonce,
            timestamp,
        ))
    }

    /// Registers a brand-new account or binds the initial `auth_secret` for an
    /// existing account whose `auth_secret` is currently empty (Trust-On-First-Use).
    ///
    /// Security invariants:
    /// - Existing accounts with a non-empty `auth_secret` can NEVER be overwritten
    ///   (returns `Err("ACCOUNT_ALREADY_EXISTS")` on mismatch, or `Ok("ALREADY_REGISTERED")`
    ///   on an idempotent retry with identical `steam_id` + `auth_secret`).
    /// - Reserved founder names (`yagome`, `founder`, `owner`) are locked to
    ///   SteamID `76561198888313060`.
    /// - A real SteamID (`>= 76561198000000100`) cannot bind to two different usernames.
    pub fn register_tofu_account(
        &mut self,
        steam_id: u64,
        username: &str,
        auth_secret_hex: &str,
        now_secs: u64,
    ) -> Result<&'static str, &'static str> {
        let base_name = truckroad_shared::packet::extract_base_username(username).trim();
        let base_lower = account_key(base_name);
        if base_lower.len() < 3 || base_lower.len() > 24 {
            return Err("INVALID_USERNAME");
        }
        if steam_id < 76561197960265728 {
            return Err("INVALID_STEAM_ID");
        }
        let secret_lower = auth_secret_hex.trim().to_ascii_lowercase();
        let secret_bytes = match truckroad_shared::crypto::hex_decode(&secret_lower) {
            Some(b) if b.len() == 32 => b,
            _ => return Err("INVALID_AUTH_SECRET"),
        };
        let _ = secret_bytes;

        if (base_lower == "yagome" || base_lower == "founder" || base_lower == "owner")
            && steam_id != 76561198888313060
        {
            return Err("RESERVED_USERNAME");
        }

        if let Some(existing) = self.accounts.get_mut(&base_lower) {
            if existing.steam_id != steam_id {
                return Err("ACCOUNT_ALREADY_EXISTS");
            }
            if existing.auth_secret.is_empty() {
                existing.auth_secret = secret_lower;
                existing.last_seen_at = now_secs;
                self.dirty = true;
                let _ = self.save_now();
                return Ok("BOUND");
            }
            if truckroad_shared::crypto::constant_time_eq_hex(
                existing.auth_secret.to_ascii_lowercase().as_bytes(),
                secret_lower.as_bytes(),
            ) {
                return Ok("ALREADY_REGISTERED");
            }
            return Err("ACCOUNT_ALREADY_EXISTS");
        }

        if steam_id >= 76561198000000100 {
            if let Some(rec) = self.account_for_steam_id(steam_id) {
                if account_key(&rec.username) != base_lower {
                    return Err("STEAM_ID_ALREADY_BOUND");
                }
            }
        }

        self.accounts.insert(
            base_lower,
            AccountRecord {
                steam_id,
                username: base_name.to_string(),
                email: String::new(),
                email_hash: if steam_id == 76561198888313060 {
                    "founder".to_string()
                } else {
                    String::new()
                },
                registered_at: now_secs,
                last_seen_at: now_secs,
                auth_secret: secret_lower,
            },
        );
        self.dirty = true;
        let _ = self.save_now();
        Ok("REGISTERED")
    }

    pub fn save_atomic(&self) -> io::Result<()> {
        if let Some(parent) = self.file_path.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)?;
            }
        }

        let temp_path = self.file_path.with_extension("tmp");
        {
            let mut file = File::create(&temp_path)?;
            let json = self.to_json();
            file.write_all(json.as_bytes())?;
            file.flush()?;
        }

        if let Err(e) = fs::rename(&temp_path, &self.file_path) {
            let _ = fs::remove_file(&self.file_path);
            fs::rename(&temp_path, &self.file_path).map_err(|_| e)?;
        }

        Ok(())
    }

    fn to_json(&self) -> String {
        let mut out = String::with_capacity(2048);
        out.push_str("{\n  \"accounts\": [\n");

        let mut acc_vec: Vec<_> = self.accounts.values().collect();
        acc_vec.sort_by_key(|a| a.steam_id);
        for (i, acc) in acc_vec.iter().enumerate() {
            out.push_str("    {\n");
            out.push_str(&format!("      \"steam_id\": {},\n", acc.steam_id));
            out.push_str(&format!("      \"username\": \"{}\",\n", escape_str(truckroad_shared::packet::extract_base_username(&acc.username))));
            out.push_str(&format!("      \"email\": \"{}\",\n", escape_str(&acc.email)));
            out.push_str(&format!("      \"email_hash\": \"{}\",\n", escape_str(&acc.email_hash)));
            out.push_str(&format!("      \"auth_secret\": \"{}\",\n", escape_str(&acc.auth_secret)));
            out.push_str(&format!("      \"registered_at\": {},\n", acc.registered_at));
            out.push_str(&format!("      \"last_seen_at\": {}\n", acc.last_seen_at));
            out.push_str("    }");
            if i + 1 < acc_vec.len() {
                out.push(',');
            }
            out.push('\n');
        }

        out.push_str("  ]\n}\n");
        out
    }

    fn parse_json(&mut self, content: &str) {
        let mut in_accounts = false;
        let mut cur_acc: Option<AccountRecord> = None;

        for line in content.lines() {
            let trimmed = line.trim();

            if trimmed.starts_with("\"accounts\"") {
                in_accounts = true;
                continue;
            }

            if in_accounts {
                if trimmed.starts_with('{') {
                    cur_acc = Some(AccountRecord {
                        steam_id: 0,
                        username: String::new(),
                        email: String::new(),
                        email_hash: String::new(),
                        registered_at: 0,
                        last_seen_at: 0,
                        auth_secret: String::new(),
                    });
                } else if trimmed.starts_with('}') {
                    if let Some(acc) = cur_acc.take() {
                        if acc.steam_id != 0 && !acc.username.is_empty() {
                            // Anahtar DAİMA etiketlerden arındırılmış taban
                            // addır. Tam ad kullanılırsa, aynı kullanıcı adı
                            // iki farklı SteamID tarafından sahiplenilebilir
                            // (hesap ele geçirme).
                            let key = account_key(&acc.username);
                            match self.accounts.get(&key) {
                                // Çakışma: aynı kullanıcı adı iki farklı
                                // SteamID'ye bağlanmış. ASIL SAHİBİ (en eski
                                // kayıt) korunur, yeni bağlama reddedilir.
                                Some(existing) if existing.steam_id != acc.steam_id => {
                                    if acc.registered_at < existing.registered_at {
                                        self.accounts.insert(key, acc);
                                    }
                                }
                                Some(existing) => {
                                    // AYNI SteamID: dosyadaki kayit ayni hesaptir,
                                    // sadece daha guncel bilgileri tasir. Kayit
                                    // TAMAMEN atilmaz - aksi halde kurucu kaydi
                                    // (bos auth_secret ile ekleniyor) dosyadaki
                                    // secret'i yukleyemez ve hesap ticket
                                    // alamaz (NO_AUTH_SECRET).
                                    let keep_secret = existing.auth_secret.clone();
                                    let keep_email = existing.email.clone();
                                    let keep_hash = existing.email_hash.clone();
                                    let keep_registered = existing.registered_at;
                                    let mut merged = acc;
                                    if merged.auth_secret.is_empty() {
                                        merged.auth_secret = keep_secret;
                                    }
                                    if merged.email.is_empty() {
                                        merged.email = keep_email;
                                    }
                                    if merged.email_hash.is_empty() {
                                        merged.email_hash = keep_hash;
                                    }
                                    if merged.registered_at == 0 {
                                        merged.registered_at = keep_registered;
                                    }
                                    self.accounts.insert(key, merged);
                                }
                                None => {
                                    self.accounts.insert(key, acc);
                                }
                            }
                        }
                    }
                } else if let Some(ref mut a) = cur_acc {
                    if trimmed.starts_with("\"steam_id\"") {
                        if let Some(val) = extract_numeric_value(trimmed) {
                            a.steam_id = val;
                        }
                    } else if trimmed.starts_with("\"username\"") {
                        if let Some(val) = extract_string_value(trimmed) {
                            a.username = val;
                        }
                    } else if trimmed.starts_with("\"email\"") && !trimmed.starts_with("\"email_hash\"") {
                        if let Some(val) = extract_string_value(trimmed) {
                            a.email = val;
                        }
                    } else if trimmed.starts_with("\"email_hash\"") {
                        if let Some(val) = extract_string_value(trimmed) {
                            a.email_hash = val;
                        }
                    } else if trimmed.starts_with("\"auth_secret\"") {
                        if let Some(val) = extract_string_value(trimmed) {
                            a.auth_secret = val;
                        }
                    } else if trimmed.starts_with("\"registered_at\"") {
                        if let Some(val) = extract_numeric_value(trimmed) {
                            a.registered_at = val;
                        }
                    } else if trimmed.starts_with("\"last_seen_at\"") {
                        if let Some(val) = extract_numeric_value(trimmed) {
                            a.last_seen_at = val;
                        }
                    }
                }
            }
        }
    }
}

fn escape_str(s: &str) -> String {
    s.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', "\\n")
}

fn parse_kv_string(line: &str) -> Option<(String, String)> {
    let parts: Vec<&str> = line.splitn(2, ':').collect();
    if parts.len() == 2 {
        let key = extract_string_value(parts[0])?;
        let val = extract_string_value(parts[1])?;
        return Some((key, val));
    }
    None
}

fn extract_string_value(s: &str) -> Option<String> {
    let target = if let Some(idx) = s.find(':') {
        &s[idx + 1..]
    } else {
        s
    };
    let first = target.find('"')?;
    let second = target[first + 1..].find('"')?;
    Some(target[first + 1..first + 1 + second].replace("\\\"", "\"").replace("\\\\", "\\"))
}

fn extract_numeric_value(s: &str) -> Option<u64> {
    let parts: Vec<&str> = s.splitn(2, ':').collect();
    if parts.len() == 2 {
        let val_str = parts[1].trim().trim_end_matches(',').trim();
        return val_str.parse::<u64>().ok();
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_ban_database_roundtrip_and_auth() {
        let temp_dir = std::env::temp_dir().join("truckroad_test_db");
        let _ = fs::create_dir_all(&temp_dir);
        let db_file = temp_dir.join("test_bans.json");
        let _ = fs::remove_file(&db_file);

        let mut db = BanDatabase::new(&db_file);
        assert!(db.is_admin(76561198000000000u64));
        assert!(db.is_admin(76561198000000001u64));
        assert!(!db.is_admin(76561198000000099u64));

        // Add a temporary ban (expires at 2000)
        let ban_temp = BanEntry {
            steam_id: 76561198000000099u64,
            player_name: "TrollDriver".to_string(),
            banned_by_steam_id: 76561198000000001u64,
            reason: "Ters Yon".to_string(),
            banned_at: 1000,
            expires_at: 2000,
        };
        db.add_ban(ban_temp).unwrap();

        // Add a permanent ban (expires at 0)
        let ban_perm = BanEntry {
            steam_id: 76561198000000088u64,
            player_name: "Cheater".to_string(),
            banned_by_steam_id: 76561198000000000u64,
            reason: "Fly Hack".to_string(),
            banned_at: 1000,
            expires_at: 0,
        };
        db.add_ban(ban_perm).unwrap();

        // Check ban statuses
        assert!(db.is_banned(76561198000000099u64, 1500).is_some());
        assert!(db.is_banned(76561198000000099u64, 2001).is_none()); // Expired!
        assert!(db.is_banned(76561198000000088u64, 999999).is_some()); // Perm ban stays active!

        // Reload from file to ensure disk persistence
        let mut reloaded = BanDatabase::new(&db_file);
        reloaded.load_or_init().unwrap();
        assert!(reloaded.is_admin(76561198000000001u64));
        assert!(reloaded.is_banned(76561198000000099u64, 1500).is_some());
        assert_eq!(
            reloaded.is_banned(76561198000000099u64, 1500).unwrap().reason,
            "Ters Yon"
        );
        assert!(reloaded.is_banned(76561198000000088u64, 999999).is_some());

        // Test Unban
        assert!(reloaded.remove_ban(76561198000000099u64).unwrap());
        assert!(reloaded.is_banned(76561198000000099u64, 1500).is_none());

        let _ = fs::remove_file(&db_file);
    }

    #[test]
    fn test_account_database_hijack_prevention() {
        let temp_dir = std::env::temp_dir().join("truckroad_test_acc");
        let _ = fs::create_dir_all(&temp_dir);
        let acc_file = temp_dir.join("test_accounts.json");
        let _ = fs::remove_file(&acc_file);

        let mut acc_db = AccountDatabase::new(&acc_file);

        // Pre-seeded Founder YAGOME check
        assert!(acc_db.accounts.contains_key("yagome"));

        // Impersonator trying to claim YAGOME with fake SteamID
        let fake_steam_id = 76561198000000999u64;
        let hijack_yagome = acc_db.register_or_update(fake_steam_id, "YAGOME", "fake@fake.com", "fakehash", 1000);
        assert!(hijack_yagome.is_err(), "Should reject non-founder claiming YAGOME");

        // Legit registration of driver "Mehmet42"
        let legit_sid = 76561198123456789u64;
        let reg_mehmet = acc_db.register_or_update(legit_sid, "Mehmet42", "mehmet@domain.com", "hash_mehmet", 1000);
        assert!(reg_mehmet.is_ok());

        // Hacker trying to hijack "Mehmet42" with different SteamID
        let hacker_sid = 76561198999999999u64;
        let hijack_mehmet = acc_db.register_or_update(hacker_sid, "Mehmet42", "hacker@domain.com", "hash_hacker", 1100);
        assert!(hijack_mehmet.is_err(), "Should block account hijack of Mehmet42");

        // Case insensitivity: "mehmet42" should also be blocked
        let hijack_case = acc_db.register_or_update(hacker_sid, "mehmet42", "hacker@domain.com", "hash_hacker", 1100);
        assert!(hijack_case.is_err());

        // Legit driver logging in again with same SteamID: succeeds and updates last_seen
        let legit_relogin = acc_db.register_or_update(legit_sid, "Mehmet42", "mehmet@domain.com", "hash_mehmet", 2000);
        assert!(legit_relogin.is_ok());

        // Legit driver logging in with a custom tag "[TRMP] Mehmet42": SUCCEEDS!
        let legit_tag_login = acc_db.register_or_update(legit_sid, "[TRMP] Mehmet42", "mehmet@domain.com", "hash_mehmet", 2010);
        assert!(legit_tag_login.is_ok(), "Custom tag prepended to legit driver should succeed without hijack trigger");

        // Attacker trying to bypass owner protection using a custom tag "[VIP] YAGOME": BLOCKED!
        let fake_owner_tag = acc_db.register_or_update(fake_steam_id, "[VIP] YAGOME", "fake@fake.com", "fakehash", 2020);
        assert!(fake_owner_tag.is_err(), "Attacker should NOT be able to spoof owner name using custom tag");

        // Same driver trying to register a second username "MehmetClone" with same SteamID: BLOCKED!
        let second_name = acc_db.register_or_update(legit_sid, "MehmetClone", "mehmet2@domain.com", "hash_mehmet2", 2050);
        assert!(second_name.is_err(), "A SteamID should not be able to claim multiple usernames");

        // File persistence reload test
        let mut reloaded = AccountDatabase::new(&acc_file);
        reloaded.load_or_init().unwrap();
        assert!(reloaded.accounts.contains_key("mehmet42"));
        assert_eq!(reloaded.accounts.get("mehmet42").unwrap().steam_id, legit_sid);

        let _ = fs::remove_file(&acc_file);
    }

    // ── DEFECT 2: HESAP BAĞLAMA (1-to-1) ────────────────────────────────

    /// Bir SteamID ikinci bir kullanıcı adı edinemez ve var olan bir kullanıcı
    /// adı başka bir SteamID'ye yeniden bağlanamaz.
    #[test]
    fn account_binding_is_strictly_one_to_one() {
        let temp_dir = std::env::temp_dir().join("truckroad_test_acc2");
        let _ = fs::create_dir_all(&temp_dir);
        let acc_file = temp_dir.join("test_accounts_binding.json");
        let _ = fs::remove_file(&acc_file);

        let mut db = AccountDatabase::new(&acc_file);
        let sid_a = 76561198222222222u64;
        let sid_b = 76561198333333333u64;

        assert!(db.register_or_update(sid_a, "AlphaOne", "", "", 1000).is_ok());

        // Aynı kullanıcı adı, farklı SteamID -> reddedilir.
        assert!(
            db.register_or_update(sid_b, "AlphaOne", "", "", 1100).is_err(),
            "var olan kullanıcı adı başka bir SteamID'ye bağlanamamalı"
        );

        // Aynı SteamID, farklı kullanıcı adı -> reddedilir.
        assert!(
            db.register_or_update(sid_a, "AlphaTwo", "", "", 1200).is_err(),
            "bir SteamID ikinci bir kullanıcı adı edinememeli"
        );

        // Etiketli hâli de aynı hesaba bağlıdır.
        assert!(
            db.register_or_update(sid_b, "[TAG] AlphaOne", "", "", 1300).is_err(),
            "etiketli varyant da reddedilmeli"
        );

        // Kendi hesabıyla giriş çalışır.
        assert!(db.register_or_update(sid_a, "[TAG] AlphaOne", "", "", 1400).is_ok());

        // Hesap sayısı artmamış olmalı.
        assert_eq!(db.accounts.len(), 2, "kurucu + 1 sürücü");

        let _ = fs::remove_file(&acc_file);
    }

    /// REGRESYON: Kayıt defteri, etiketli bir kullanıcı adıyla yüklenirse
    /// anahtar yine de TABAN AD olmalıdır. Aksi halde aynı kullanıcı adı iki
    /// farklı SteamID tarafından sahiplenilebilir (hesap ele geçirme).
    #[test]
    fn tagged_username_in_accounts_file_still_binds_to_base_name() {
        let temp_dir = std::env::temp_dir().join("truckroad_test_acc3");
        let _ = fs::create_dir_all(&temp_dir);
        let acc_file = temp_dir.join("test_accounts_tagged.json");
        let _ = fs::remove_file(&acc_file);

        // Elle yazılmış, ETİKETLİ kullanıcı adı içeren defter.
        let content = "{\n  \"accounts\": [\n    {\n      \"steam_id\": 76561198444444444,\n      \"username\": \"[TRMP] BravoTwo\",\n      \"email\": \"\",\n      \"email_hash\": \"\",\n      \"auth_secret\": \"\",\n      \"registered_at\": 100,\n      \"last_seen_at\": 100\n    }\n  ]\n}\n";
        fs::write(&acc_file, content).unwrap();

        let mut db = AccountDatabase::new(&acc_file);
        db.load_or_init().unwrap();

        // Anahtar TABAN AD olmalı ("bravotwo"), etiketli hali değil.
        assert!(
            db.accounts.contains_key("bravotwo"),
            "kayıt taban ad anahtarıyla yüklenmeli: {:?}",
            db.accounts.keys().collect::<Vec<_>>()
        );

        // Başka bir SteamID aynı taban adı talip edemez.
        let other = 76561198555555555u64;
        assert!(
            db.register_or_update(other, "BravoTwo", "", "", 200).is_err(),
            "etiketli kayıttan sonra başka bir SteamID aynı adı edinememeli"
        );

        // Sahibi girebilir.
        assert!(db.register_or_update(76561198444444444, "BravoTwo", "", "", 300).is_ok());

        let _ = fs::remove_file(&acc_file);
    }

    /// REGRESYON: Dosyadaki kayit ayni SteamID ile zaten var olan bir
    /// hesabi guncellemelidir - **atilmamalidir**.
    ///
    /// `AccountDatabase::new()` kurucu hesabi ("yagome") BOS auth_secret ile
    /// ekler. Dosyadaki ayni SteamID'li kayit tamamen atilirsa secret hiç
    /// yuklenmez ve hesap ticket alamaz (NO_AUTH_SECRET) - yani kurucunun
    /// launcher'ı sunucuya baglanamaz.
    #[test]
    fn founder_auth_secret_is_loaded_from_the_accounts_file() {
        let temp_dir = std::env::temp_dir().join("truckroad_test_acc6");
        let _ = fs::create_dir_all(&temp_dir);
        let acc_file = temp_dir.join("test_accounts_founder.json");
        let _ = fs::remove_file(&acc_file);

        let secret = "d42b743e46d6c8dc0d10c2230cecb4a7bc1e084292daff62c9f3c02a952bcf14";
        let content = format!(
            "{{\n  \"accounts\": [\n    {{\n      \"steam_id\": 76561198888313060,\n      \"username\": \"YAGOME\",\n      \"email\": \"demir@truckroadmp.com\",\n      \"email_hash\": \"founder\",\n      \"auth_secret\": \"{}\",\n      \"registered_at\": 1750000000,\n      \"last_seen_at\": 1750000000\n    }}\n  ]\n}}\n",
            secret
        );
        fs::write(&acc_file, content).unwrap();

        let mut db = AccountDatabase::new(&acc_file);
        db.load_or_init().unwrap();

        let rec = db.accounts.get("yagome").expect("kurucu kaydı yüklenmeli");
        assert_eq!(
            rec.steam_id, 76561198888313060,
            "kurucunun SteamID'si korunmalı"
        );
        assert_eq!(
            rec.auth_secret, secret,
            "dosyadaki auth_secret kurucu kaydına YÜKLENMELİ"
        );

        // Kimlik belirteci bu secret ile üretilebilmeli.
        let proof = db
            .identity_proof(
                "yagome",
                76561198888313060,
                &[0x11u8; 16],
                1_700_000_000,
            )
            .expect("kimlik belirteci üretilebilmeli");
        assert!(!proof.is_empty(), "kimlik belirteci boş olmamalı");

        let _ = fs::remove_file(&acc_file);
    }

    /// Bozuk (elle düzenlenmiş) bir defterde aynı kullanıcı adı iki SteamID'ye
    /// bağlanmışsa ASIL SAHİBİ (en eski kayıt) korunur.
    #[test]
    fn conflicting_records_in_accounts_file_keep_the_original_owner() {
        let temp_dir = std::env::temp_dir().join("truckroad_test_acc4");
        let _ = fs::create_dir_all(&temp_dir);
        let acc_file = temp_dir.join("test_accounts_conflict.json");
        let _ = fs::remove_file(&acc_file);

        let content = "{\n  \"accounts\": [\n    {\n      \"steam_id\": 11111111111,\n      \"username\": \"CharlieThree\",\n      \"email\": \"\",\n      \"email_hash\": \"\",\n      \"auth_secret\": \"\",\n      \"registered_at\": 500,\n      \"last_seen_at\": 500\n    },\n    {\n      \"steam_id\": 22222222222,\n      \"username\": \"CharlieThree\",\n      \"email\": \"\",\n      \"email_hash\": \"\",\n      \"auth_secret\": \"\",\n      \"registered_at\": 100,\n      \"last_seen_at\": 100\n    }\n  ]\n}\n";
        fs::write(&acc_file, content).unwrap();

        let mut db = AccountDatabase::new(&acc_file);
        db.load_or_init().unwrap();

        let rec = db.accounts.get("charliethree").expect("kayıt yüklenmeli");
        assert_eq!(
            rec.steam_id, 22222222222,
            "en eski kayıt (asıl sahibi) korunmalı"
        );

        let _ = fs::remove_file(&acc_file);
    }

    // ── DEFECT 5: TOPLU (BATCH) PERSİSTANS ──────────────────────────────

    /// Her başarılı girişte dosya YENİDEN YAZILMAZ; yalnızca bekleyen
    /// değişiklikler toplu olarak yazılır.
    #[test]
    fn account_file_is_not_rewritten_on_every_login() {
        let temp_dir = std::env::temp_dir().join("truckroad_test_acc5");
        let _ = fs::create_dir_all(&temp_dir);
        let acc_file = temp_dir.join("test_accounts_batch.json");
        let _ = fs::remove_file(&acc_file);

        let mut db = AccountDatabase::new(&acc_file);
        let sid = 76561198666666666u64;

        // İlk kayıt: yeni hesap -> anında diske yazılır.
        db.register_or_update(sid, "DeltaFour", "", "", 1000).unwrap();
        assert!(
            acc_file.exists(),
            "yeni hesap anında diske yazılmalı"
        );
        assert!(!db.has_pending_changes(), "yazımdan sonra bekleyen değişiklik kalmamalı");

        // Sonraki girişler: sadece last_seen_at güncellenir -> dosya
        // YENIDEN YAZILMAZ, değişiklik biriktirilir.
        for i in 0..10u64 {
            db.register_or_update(sid, "DeltaFour", "", "", 2000 + i).unwrap();
        }
        assert!(
            db.has_pending_changes(),
            "last_seen_at değişikliği bekleyen değişiklik olarak işaretlenmeli"
        );

        // Aralık dolmadığı sürece toplu yazma gerçekleşmez.
        db.save_interval_secs = 3_600;
        assert!(!db.flush_if_due(), "aralık dolmadan yazılmamalı");

        // Aralık dolduğunda tek seferde yazılır.
        db.save_interval_secs = 0;
        assert!(db.flush_if_due(), "aralık dolduğunda yazılmalı");
        assert!(!db.has_pending_changes());

        // Yazılan dosya gerçekten güncel.
        let mut reloaded = AccountDatabase::new(&acc_file);
        reloaded.load_or_init().unwrap();
        assert_eq!(
            reloaded.accounts.get("deltafour").unwrap().last_seen_at,
            2009,
            "toplu yazma sonrası güncel veri diskte olmalı"
        );

        let _ = fs::remove_file(&acc_file);
    }
}

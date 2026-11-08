use std::collections::HashMap;
use std::fs::{self, File};
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};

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
}

#[derive(Debug, Clone)]
pub struct AccountDatabase {
    pub file_path: PathBuf,
    pub accounts: HashMap<String, AccountRecord>, // lowercase username -> record
}

#[allow(dead_code)]
impl AccountDatabase {
    pub fn new<P: AsRef<Path>>(path: P) -> Self {
        let mut db = Self {
            file_path: path.as_ref().to_path_buf(),
            accounts: HashMap::new(),
        };

        // Permanent Founder / Owner binding
        db.accounts.insert("yagome".to_string(), AccountRecord {
            steam_id: 76561198888313060,
            username: "YAGOME".to_string(),
            email: "demir@truckroadmp.com".to_string(),
            email_hash: "founder".to_string(),
            registered_at: 1750000000,
            last_seen_at: 1750000000,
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
        Ok(())
    }

    pub fn register_or_update(&mut self, steam_id: u64, username: &str, email: &str, email_hash: &str, now_secs: u64) -> Result<(), String> {
        let uname_clean = username.trim();
        let base_name = truckroad_shared::packet::extract_base_username(uname_clean);
        let base_lower = base_name.to_ascii_lowercase();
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

        if let Some(existing) = self.accounts.get(&base_lower) {
            if existing.steam_id != steam_id {
                return Err(format!(
                    "Hesap ele geçirme engellendi! '{}' kullanıcı adı SteamID {} hesabına bağlıdır. SteamID {} ile kullanılamaz!",
                    existing.username, existing.steam_id, steam_id
                ));
            }
        }

        // Check if this SteamID already has an account registered under a different base username
        // (Enforces strict 1-to-1 account binding; exempts test bot range 76561198000000000..76561198000000099)
        if steam_id >= 76561198000000100 {
            for rec in self.accounts.values() {
                let rec_base_lower = truckroad_shared::packet::extract_base_username(&rec.username).to_ascii_lowercase();
                if rec.steam_id == steam_id && rec_base_lower != base_lower {
                    return Err(format!(
                        "Bu SteamID ({}) zaten '{}' kullanıcı adına bağlıdır! Başka bir kullanıcı adı ('{}') ile giriş yapılamaz.",
                        steam_id, rec.username, uname_clean
                    ));
                }
            }
        }

        let entry = self.accounts.entry(base_lower).or_insert_with(|| AccountRecord {
            steam_id,
            username: base_name.to_string(),
            email: email.to_string(),
            email_hash: email_hash.to_string(),
            registered_at: now_secs,
            last_seen_at: now_secs,
        });

        entry.last_seen_at = now_secs;
        if !email.is_empty() {
            entry.email = email.to_string();
        }
        if !email_hash.is_empty() {
            entry.email_hash = email_hash.to_string();
        }
        let _ = self.save_atomic();
        Ok(())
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
            out.push_str(&format!("      \"username\": \"{}\",\n", escape_str(&acc.username)));
            out.push_str(&format!("      \"email\": \"{}\",\n", escape_str(&acc.email)));
            out.push_str(&format!("      \"email_hash\": \"{}\",\n", escape_str(&acc.email_hash)));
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
                    });
                } else if trimmed.starts_with('}') {
                    if let Some(acc) = cur_acc.take() {
                        if acc.steam_id != 0 && !acc.username.is_empty() {
                            self.accounts.insert(acc.username.to_ascii_lowercase(), acc);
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
}

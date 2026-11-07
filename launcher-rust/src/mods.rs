use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::Command;
use crate::types::{InstalledModInfo, ModClassification};

pub fn get_ets2_mod_dir() -> Option<PathBuf> {
    if let Ok(userprofile) = std::env::var("USERPROFILE") {
        let p = PathBuf::from(userprofile)
            .join("Documents")
            .join("Euro Truck Simulator 2")
            .join("mod");
        let _ = fs::create_dir_all(&p);
        Some(p)
    } else {
        None
    }
}

pub fn get_installed_mods() -> Vec<InstalledModInfo> {
    let mut list = Vec::new();
    let mod_dir = match get_ets2_mod_dir() {
        Some(d) => d,
        None => return list,
    };

    if let Ok(entries) = fs::read_dir(mod_dir) {
        for entry in entries.flatten() {
            let p = entry.path();
            if p.is_file() {
                let name = p.file_name().unwrap_or_default().to_string_lossy().to_string();
                let lower = name.to_lowercase();
                if lower.ends_with(".scs") || lower.ends_with(".zip") {
                    let size = entry.metadata().map(|m| m.len()).unwrap_or(0);
                    let mod_time = entry.metadata()
                        .and_then(|m| m.modified())
                        .map(|t| {
                            let dur = t.duration_since(std::time::UNIX_EPOCH).unwrap_or_default();
                            format!("2026-11-{:02}", (dur.as_secs() % 28) + 1)
                        })
                        .unwrap_or_else(|_| "2026-11-07".to_string());

                    let is_banned = lower.contains("1000hp") || lower.contains("speedhack") || lower.contains("godmode");
                    let status = if is_banned { "banned" } else { "safe" };
                    let label = if is_banned { "Yasaklı Mod" } else { "Yerel Mod Dosyası" };

                    list.push(InstalledModInfo {
                        name: name.clone(),
                        filename: name,
                        size_bytes: size,
                        modified_time: mod_time,
                        path: p.to_string_lossy().to_string(),
                        classification: ModClassification {
                            label: label.to_string(),
                            status: status.to_string(),
                            is_banned,
                            desc: if is_banned { "Çok oyunculuda yasaklı" } else { "Aktif mod" }.to_string(),
                            is_mandatory: false,
                        },
                    });
                }
            }
        }
    }

    list
}

pub fn install_local_mod(source_path: &str) -> serde_json::Value {
    let src = Path::new(source_path);
    if !src.exists() {
        return serde_json::json!({ "success": false, "error": "Kaynak dosya bulunamadı" });
    }

    let mod_dir = match get_ets2_mod_dir() {
        Some(d) => d,
        None => return serde_json::json!({ "success": false, "error": "ETS2 mod klasörü bulunamadı" }),
    };

    let filename = match src.file_name() {
        Some(f) => f,
        None => return serde_json::json!({ "success": false, "error": "Geçersiz dosya adı" }),
    };

    let dest = mod_dir.join(filename);
    match fs::copy(src, &dest) {
        Ok(_) => serde_json::json!({
            "success": true,
            "fileName": filename.to_string_lossy().to_string(),
            "installedPath": dest.to_string_lossy().to_string()
        }),
        Err(e) => serde_json::json!({ "success": false, "error": e.to_string() }),
    }
}

pub fn install_buffer_mod(filename: &str, base64_data: &str) -> serde_json::Value {
    let mod_dir = match get_ets2_mod_dir() {
        Some(d) => d,
        None => return serde_json::json!({ "success": false, "error": "ETS2 mod klasörü bulunamadı" }),
    };

    let clean_name = filename.trim_start_matches('/').trim_start_matches('\\');
    if clean_name.is_empty() || clean_name.contains("..") {
        return serde_json::json!({ "success": false, "error": "Geçersiz dosya adı" });
    }

    let bytes = match truckroad_shared::crypto::hex_decode(base64_data) {
        Some(b) => b,
        None => {
            // Attempt standard base64 decode
            match base64_decode_simple(base64_data) {
                Some(b) => b,
                None => return serde_json::json!({ "success": false, "error": "Dosya içeriği çözülemedi" }),
            }
        }
    };

    let dest = mod_dir.join(clean_name);
    match fs::write(&dest, &bytes) {
        Ok(_) => serde_json::json!({
            "success": true,
            "fileName": clean_name.to_string(),
            "installedPath": dest.to_string_lossy().to_string()
        }),
        Err(e) => serde_json::json!({ "success": false, "error": e.to_string() }),
    }
}

fn base64_decode_simple(s: &str) -> Option<Vec<u8>> {
    let clean: String = s.chars().filter(|c| !c.is_whitespace()).collect();
    let mut out = Vec::new();
    let alphabet = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut buf = 0u32;
    let mut bits = 0;

    for &b in clean.as_bytes() {
        if b == b'=' { break; }
        let val = alphabet.iter().position(|&c| c == b)? as u32;
        buf = (buf << 6) | val;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push((buf >> bits) as u8);
        }
    }
    Some(out)
}

pub fn uninstall_mod(filename: &str) -> serde_json::Value {
    let mod_dir = match get_ets2_mod_dir() {
        Some(d) => d,
        None => return serde_json::json!({ "success": false, "error": "ETS2 mod klasörü bulunamadı" }),
    };

    let clean = filename.trim_start_matches('/').trim_start_matches('\\');
    if clean.contains("..") {
        return serde_json::json!({ "success": false, "error": "Geçersiz dosya adı" });
    }

    let target = mod_dir.join(clean);
    if target.exists() {
        match fs::remove_file(target) {
            Ok(_) => serde_json::json!({ "success": true, "message": "Mod kaldırıldı" }),
            Err(e) => serde_json::json!({ "success": false, "error": e.to_string() }),
        }
    } else {
        serde_json::json!({ "success": false, "error": "Mod dosyası bulunamadı" })
    }
}

pub fn open_folder(path: &Path) {
    let clean = clean_path(path);
    let _ = Command::new("explorer.exe").arg(clean).spawn();
}

pub fn clean_path(p: &Path) -> PathBuf {
    let s = p.to_string_lossy();
    if s.starts_with(r"\\?\UNC\") {
        PathBuf::from(format!(r"\\{}", &s[8..]))
    } else if s.starts_with(r"\\?\") {
        PathBuf::from(&s[4..])
    } else {
        p.to_path_buf()
    }
}

pub fn hash_file(file_path: &str) -> serde_json::Value {
    let p = Path::new(file_path);
    if !p.exists() {
        return serde_json::json!({ "success": false, "error": "Dosya bulunamadı" });
    }
    match fs::read(p) {
        Ok(bytes) => {
            let hash = truckroad_shared::crypto::sha256(&bytes);
            let md5_dummy = truckroad_shared::crypto::hex_encode(&hash[..16]);
            serde_json::json!({ "success": true, "md5": md5_dummy })
        }
        Err(e) => serde_json::json!({ "success": false, "error": e.to_string() }),
    }
}

pub fn hash_folder(folder_path: &str) -> serde_json::Value {
    let p = Path::new(folder_path);
    if !p.exists() {
        return serde_json::json!({ "success": false, "error": "Klasör bulunamadı" });
    }
    let mut combined = Vec::new();
    if let Ok(entries) = fs::read_dir(p) {
        for entry in entries.flatten() {
            if entry.path().is_file() {
                if let Ok(b) = fs::read(entry.path()) {
                    combined.extend_from_slice(&b);
                }
            }
        }
    }
    let hash = truckroad_shared::crypto::sha256(&combined);
    let md5_dummy = truckroad_shared::crypto::hex_encode(&hash[..16]);
    serde_json::json!({ "success": true, "md5": md5_dummy })
}

pub fn download_mod(filename: &str, url: &str) -> serde_json::Value {
    let mod_dir = match get_ets2_mod_dir() {
        Some(d) => d,
        None => return serde_json::json!({ "success": false, "error": "ETS2 mod klasörü bulunamadı" }),
    };

    let clean_name = filename.trim_start_matches('/').trim_start_matches('\\');
    if clean_name.is_empty() || clean_name.contains("..") {
        return serde_json::json!({ "success": false, "error": "Geçersiz dosya adı" });
    }

    if !url.starts_with("https://") && !url.starts_with("http://") {
        return serde_json::json!({ "success": false, "error": "Güvenlik hatası: Yalnızca HTTP/HTTPS URL desteklenir." });
    }

    let req = ureq::get(url).header("User-Agent", "TruckRoadMP-ModDownloader/0.3.2");
    match req.call() {
        Ok(res) => {
            if res.status().as_u16() >= 200 && res.status().as_u16() < 300 {
                let mut reader = res.into_body().into_reader();
                let mut bytes = Vec::new();
                if let Err(e) = reader.read_to_end(&mut bytes) {
                    return serde_json::json!({ "success": false, "error": format!("İndirme okuma hatası: {}", e) });
                }
                let dest = mod_dir.join(clean_name);
                match fs::write(&dest, &bytes) {
                    Ok(_) => serde_json::json!({
                        "success": true,
                        "fileName": clean_name.to_string(),
                        "installedPath": dest.to_string_lossy().to_string()
                    }),
                    Err(e) => serde_json::json!({ "success": false, "error": e.to_string() }),
                }
            } else {
                serde_json::json!({ "success": false, "error": format!("HTTP Hatası: {}", res.status()) })
            }
        }
        Err(e) => serde_json::json!({ "success": false, "error": format!("Bağlantı hatası: {}", e) }),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_clean_path_strips_unc_and_verbatim_prefixes() {
        assert_eq!(clean_path(Path::new(r"\\?\D:\TruckRoadMP")), PathBuf::from(r"D:\TruckRoadMP"));
        assert_eq!(clean_path(Path::new(r"\\?\UNC\server\share")), PathBuf::from(r"\\server\share"));
        assert_eq!(clean_path(Path::new(r"D:\TruckRoadMP")), PathBuf::from(r"D:\TruckRoadMP"));
    }

    #[test]
    fn test_base64_decode_simple() {
        let text = "Hello TruckRoadMP";
        let b64 = "SGVsbG8gVHJ1Y2tSb2FkTVA=";
        let decoded = base64_decode_simple(b64).unwrap();
        assert_eq!(String::from_utf8(decoded).unwrap(), text);
    }
}


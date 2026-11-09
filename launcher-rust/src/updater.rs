use std::fs::{self, File};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::Command;
use zip::ZipArchive;

const DEFAULT_LAUNCHER_VERSION: &str = "v0.3.5";

pub fn get_current_version(root_dir: &Path) -> String {
    let ver_file = root_dir.join("version.json");
    if ver_file.exists() {
        if let Ok(raw) = fs::read_to_string(&ver_file) {
            if let Ok(parsed) = serde_json::from_str::<serde_json::Value>(&raw) {
                if let Some(v) = parsed.get("version").and_then(|v| v.as_str()) {
                    return v.to_string();
                }
            }
        }
    }
    DEFAULT_LAUNCHER_VERSION.to_string()
}

pub fn persist_version(root_dir: &Path, ver: &str) {
    let ver_file = root_dir.join("version.json");
    let content = serde_json::json!({
        "version": ver,
        "channel": "stable",
        "name": "TruckRoadMP Native",
        "updated_at": "2026-11-07"
    });
    let _ = fs::write(ver_file, serde_json::to_string_pretty(&content).unwrap_or_default());
}

pub fn check_for_updates(root_dir: &Path) -> serde_json::Value {
    let current_ver = get_current_version(root_dir);

    let endpoints = [
        "https://api.github.com/repos/YagoRias/TruckRoadMP-Updates/releases/latest",
        "https://api.github.com/repos/YagoRias/TruckRoadMP/releases/latest",
    ];

    for url in endpoints {
        let req = ureq::get(url)
            .header("User-Agent", "TruckRoadMP-Rust-Launcher/0.3.5")
            .header("Accept", "application/vnd.github.v3+json");

        if let Ok(res) = req.call() {
            if res.status().as_u16() == 200 {
                if let Ok(release) = serde_json::from_reader::<_, serde_json::Value>(res.into_body().into_reader()) {
                    let latest_tag = release.get("tag_name")
                        .or_else(|| release.get("name"))
                        .and_then(|v| v.as_str())
                        .unwrap_or("")
                        .to_string();

                    let has_update = !latest_tag.is_empty() && is_newer_version(&latest_tag, &current_ver);
                    let mut download_url = String::new();

                    if let Some(assets) = release.get("assets").and_then(|v| v.as_array()) {
                        for a in assets {
                            let name = a.get("name").and_then(|v| v.as_str()).unwrap_or("");
                            if name.to_lowercase().contains("patch") && name.ends_with(".zip") {
                                download_url = a.get("browser_download_url").and_then(|v| v.as_str()).unwrap_or("").to_string();
                                break;
                            }
                        }
                        if download_url.is_empty() {
                            for a in assets {
                                let name = a.get("name").and_then(|v| v.as_str()).unwrap_or("");
                                if name.ends_with(".zip") || name.ends_with(".dll") {
                                    download_url = a.get("browser_download_url").and_then(|v| v.as_str()).unwrap_or("").to_string();
                                    break;
                                }
                            }
                        }
                    }

                    return serde_json::json!({
                        "success": true,
                        "updateAvailable": has_update,
                        "currentVersion": current_ver,
                        "latestVersion": latest_tag,
                        "releaseNotes": release.get("body").and_then(|v| v.as_str()).unwrap_or(""),
                        "downloadUrl": download_url
                    });
                }
            }
        }
    }

    serde_json::json!({
        "success": true,
        "updateAvailable": false,
        "currentVersion": current_ver,
        "latestVersion": current_ver,
        "message": "Sistem gÃ¼ncel"
    })
}

fn is_newer_version(remote: &str, local: &str) -> bool {
    let parse_nums = |s: &str| -> Vec<u32> {
        let clean = s.trim().trim_start_matches('v').trim_start_matches('V');
        clean.split('.')
            .filter_map(|part| part.chars().take_while(|c| c.is_ascii_digit()).collect::<String>().parse().ok())
            .collect()
    };

    let r_nums = parse_nums(remote);
    let l_nums = parse_nums(local);

    for i in 0..r_nums.len().max(l_nums.len()) {
        let r = *r_nums.get(i).unwrap_or(&0);
        let l = *l_nums.get(i).unwrap_or(&0);
        if r > l { return true; }
        if r < l { return false; }
    }
    false
}

pub fn apply_update<F>(root_dir: &Path, download_url: &str, target_version: &str, progress_fn: F) -> serde_json::Value
where
    F: Fn(u32),
{
    if download_url.is_empty() {
        return serde_json::json!({ "success": false, "error": "Ä°ndirme URL'si boÅŸ" });
    }

    let temp_zip_path = std::env::temp_dir().join(format!("trmp_patch_{}.tmp", std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_millis()));

    progress_fn(5);

    let res = match ureq::get(download_url)
        .header("User-Agent", "TruckRoadMP-Rust-Launcher/0.3.5")
        .call()
    {
        Ok(r) => r,
        Err(e) => return serde_json::json!({ "success": false, "error": format!("Download error: {}", e) }),
    };

    let content_len = res.headers()
        .get("content-length")
        .and_then(|v| v.to_str().ok())
        .and_then(|s| s.parse::<u64>().ok())
        .unwrap_or(0);

    let mut reader = res.into_body().into_reader();
    let mut file = match File::create(&temp_zip_path) {
        Ok(f) => f,
        Err(e) => return serde_json::json!({ "success": false, "error": format!("File create failed: {}", e) }),
    };

    let mut buffer = [0u8; 16384];
    let mut downloaded = 0u64;

    loop {
        match reader.read(&mut buffer) {
            Ok(0) => break,
            Ok(n) => {
                if file.write_all(&buffer[..n]).is_err() {
                    break;
                }
                downloaded += n as u64;
                if content_len > 0 {
                    let pct = ((downloaded as f64 / content_len as f64) * 85.0).round() as u32 + 5;
                    progress_fn(pct.min(90));
                }
            }
            Err(_) => break,
        }
    }
    drop(file);

    progress_fn(92);

    // Extract ZIP directly in Rust
    let zip_file = match File::open(&temp_zip_path) {
        Ok(f) => f,
        Err(e) => return serde_json::json!({ "success": false, "error": format!("Cannot open downloaded file: {}", e) }),
    };

    let mut archive = match ZipArchive::new(zip_file) {
        Ok(a) => a,
        Err(_) => {
            // Check if it's a raw DLL instead of ZIP
            let bin_dll = root_dir.join("bin").join("TruckRoadClient.dll");
            if fs::copy(&temp_zip_path, bin_dll).is_ok() {
                let _ = fs::remove_file(&temp_zip_path);
                persist_version(root_dir, target_version);
                progress_fn(100);
                return serde_json::json!({ "success": true, "newVersion": target_version, "message": "GÃ¼ncelleme kuruldu!" });
            }
            let _ = fs::remove_file(&temp_zip_path);
            return serde_json::json!({ "success": false, "error": "GeÃ§ersiz ZIP veya DLL paketi" });
        }
    };

    for i in 0..archive.len() {
        if let Ok(mut entry) = archive.by_index(i) {
            let name = match entry.name() {
                Ok(n) => n.to_string(),
                Err(_) => continue,
            };
            // Sanitize against directory traversal
            if name.contains("..") || name.starts_with('/') || name.starts_with('\\') {
                continue;
            }

            let clean_rel = name.trim_start_matches("TruckRoadMP/").trim_start_matches("TruckRoadMP\\");
            if clean_rel.is_empty() {
                continue;
            }

            let out_path = crate::mods::clean_path(&root_dir.join(clean_rel));

            if entry.is_dir() {
                let _ = fs::create_dir_all(&out_path);
            } else {
                if let Some(parent) = out_path.parent() {
                    let _ = fs::create_dir_all(parent);
                }
                // Windows executable in-place overwrite workaround
                if out_path.exists() {
                    if let Some(ext) = out_path.extension() {
                        if ext.eq_ignore_ascii_case("exe") {
                            let old_exe = out_path.with_extension("old");
                            let _ = fs::remove_file(&old_exe);
                            let _ = fs::rename(&out_path, &old_exe);
                        }
                    }
                }
                if let Ok(mut outfile) = File::create(&out_path) {
                    let _ = std::io::copy(&mut entry, &mut outfile);
                }
            }
        }
    }

    let _ = fs::remove_file(&temp_zip_path);
    persist_version(root_dir, target_version);
    progress_fn(100);

    serde_json::json!({
        "success": true,
        "newVersion": target_version,
        "message": format!("v{} gÃ¼ncellemesi baÅŸarÄ±yla kuruldu!", target_version.trim_start_matches('v'))
    })
}

pub fn restart_launcher() {
    if let Ok(exe) = std::env::current_exe() {
        let clean_exe = crate::mods::clean_path(&exe);
        let _ = Command::new(clean_exe).spawn();
        std::process::exit(0);
    }
}

pub fn auto_fix_ets2_version(steam_libraries: &[PathBuf]) -> serde_json::Value {
    let mut patched = 0;
    for lib in steam_libraries {
        let acf = lib.join("steamapps").join("appmanifest_227300.acf");
        if acf.exists() {
            if let Ok(content) = fs::read_to_string(&acf) {
                let mut lines = Vec::new();
                let mut modified = false;
                for line in content.lines() {
                    let trimmed = line.trim();
                    if trimmed.starts_with("\"BetaKey\"") {
                        lines.push("\t\"BetaKey\"\t\t\"\"".to_string());
                        modified = true;
                    } else if trimmed.starts_with("\"Betas\"") {
                        lines.push("\t\"Betas\"\t\t\"\"".to_string());
                        modified = true;
                    } else if trimmed.starts_with("\"StateFlags\"") {
                        lines.push("\t\"StateFlags\"\t\t\"2\"".to_string());
                        modified = true;
                    } else {
                        lines.push(line.to_string());
                    }
                }
                if modified {
                    let new_content = lines.join("\r\n");
                    let _ = fs::write(&acf, new_content);
                    patched += 1;
                }
            }
        }
    }
    crate::types::open_external_url("steam://validate/227300");
    serde_json::json!({
        "success": true,
        "patchedManifests": patched,
        "message": "ETS2 eski beta kilidi kaldÄ±rÄ±ldÄ± ve Steam otomatik doÄŸrulama baÅŸlatÄ±ldÄ±!"
    })
}

pub fn verify_installation_files(root_dir: &Path, quick_mode: bool) -> serde_json::Value {
    let start = std::time::Instant::now();
    let mut cache = crate::file_cache::get_global_file_cache().lock().unwrap();

    let ncz_path = if root_dir.join("bin").join("ncz_zones.txt").exists() {
        root_dir.join("bin").join("ncz_zones.txt")
    } else {
        root_dir.join("ncz_zones.txt")
    };

    let candidates = [
        ("TruckRoadLauncher.exe", root_dir.join("TruckRoadLauncher.exe")),
        ("TruckRoadClient.dll", root_dir.join("bin").join("TruckRoadClient.dll")),
        ("truckroad-server.exe", root_dir.join("bin").join("truckroad-server.exe")),
        ("roads.bin", root_dir.join("bin").join("roads.bin")),
        ("ncz_zones.txt", ncz_path),
    ];

    let mut verified = 0;
    let mut missing = Vec::new();
    let mut verified_files = Vec::new();

    for (label, path) in &candidates {
        if path.exists() {
            let norm_key = path.to_string_lossy().to_string();
            let size = fs::metadata(path).map(|m| m.len()).unwrap_or(0);
            if size == 0 {
                verified_files.push(serde_json::json!({
                    "name": label,
                    "path": path.to_string_lossy(),
                    "sizeBytes": 0,
                    "md5": "",
                    "valid": false,
                    "error": "0 bayt bozuk dosya"
                }));
                continue;
            }

            if let Some(md5) = cache.get_or_calculate_md5(path, &norm_key) {
                verified += 1;
                verified_files.push(serde_json::json!({
                    "name": label,
                    "path": path.to_string_lossy(),
                    "sizeBytes": size,
                    "md5": md5,
                    "valid": true
                }));
            }
        } else {
            missing.push(label.to_string());
        }
    }

    let elapsed = start.elapsed();

    serde_json::json!({
        "success": missing.is_empty(),
        "quickMode": quick_mode,
        "verifiedCount": verified,
        "missingCount": missing.len(),
        "missingFiles": missing,
        "files": verified_files,
        "durationMs": elapsed.as_millis()
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_is_newer_version() {
        assert!(is_newer_version("v0.3.5", "v0.3.4"));
        assert!(is_newer_version("v0.3.2", "v0.3.1"));
        assert!(is_newer_version("v0.4.0", "v0.3.9"));
        assert!(is_newer_version("1.0.0", "0.9.9"));
        assert!(!is_newer_version("v0.3.5", "v0.3.5"));
        assert!(!is_newer_version("v0.3.1", "v0.3.1"));
        assert!(!is_newer_version("v0.3.0", "v0.3.1"));
        assert!(!is_newer_version("0.2.9", "0.3.0"));
    }

    #[test]
    fn test_verify_installation_files() {
        let temp_dir = std::env::temp_dir().join(format!("trmp_verify_test_{}", std::process::id()));
        let bin_dir = temp_dir.join("bin");
        let _ = fs::create_dir_all(&bin_dir);

        fs::write(temp_dir.join("TruckRoadLauncher.exe"), b"launcher_bin").unwrap();
        fs::write(bin_dir.join("TruckRoadClient.dll"), b"client_dll").unwrap();
        fs::write(bin_dir.join("truckroad-server.exe"), b"server_bin").unwrap();
        fs::write(bin_dir.join("roads.bin"), b"roads_data").unwrap();
        fs::write(temp_dir.join("ncz_zones.txt"), b"ncz_data").unwrap();

        let res = verify_installation_files(&temp_dir, true);
        assert_eq!(res["success"], true);
        assert_eq!(res["verifiedCount"], 5);
        assert_eq!(res["missingCount"], 0);

        let _ = fs::remove_dir_all(&temp_dir);
    }
}

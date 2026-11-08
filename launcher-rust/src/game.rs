use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use crate::types::{AppConfig, UserObject};
use truckroad_shared::crypto;

#[cfg(windows)]
use std::os::windows::process::CommandExt;

pub static IS_GAME_RUNNING: AtomicBool = AtomicBool::new(false);

pub fn is_process_running(proc_name: &str) -> bool {
    let mut cmd = Command::new("tasklist.exe");
    cmd.args(["/FI", &format!("IMAGENAME eq {}", proc_name), "/NH"]);
    #[cfg(windows)]
    cmd.creation_flags(0x08000000);
    let output = cmd.output();

    if let Ok(out) = output {
        let text = String::from_utf8_lossy(&out.stdout);
        text.to_lowercase().contains(&proc_name.to_lowercase())
    } else {
        false
    }
}

pub fn detect_cheat_process() -> Option<String> {
    let cheats = [
        "cheatengine-x86_64.exe",
        "cheatengine.exe",
        "speedhack.exe",
        "artmoney.exe",
        "artmoneypro.exe",
    ];

    for c in cheats {
        if is_process_running(c) {
            return Some(c.to_string());
        }
    }
    None
}

pub fn create_launch_ticket(user: &UserObject) -> String {
    let sid: u64 = user.steam_id64.as_ref()
        .or(user.steam_id.as_ref())
        .and_then(|s| s.parse().ok())
        .unwrap_or(76561198000000000);

    let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_secs();
    let secret = crypto::get_effective_master_secret();
    crypto::create_ticket(&secret, sid, &user.username, now)
}

pub fn ensure_telemetry_installed(target_exe: &Path, root_dir: &Path) -> bool {
    let game_root = if target_exe.ends_with("eurotrucks2.exe") || target_exe.ends_with("amtrucks.exe") {
        target_exe.parent().and_then(|p| p.parent()).and_then(|p| p.parent()).map(|p| p.to_path_buf())
    } else {
        Some(target_exe.to_path_buf())
    };

    let game_root = match game_root {
        Some(r) => r,
        None => return false,
    };

    let plugins_dir = game_root.join("bin").join("win_x64").join("plugins");
    let _ = fs::create_dir_all(&plugins_dir);

    // Look for scs-telemetry.dll in launcher search paths
    let candidate_sources = [
        root_dir.join("bin").join("scs-telemetry.dll"),
        root_dir.join("assets").join("scs-telemetry.dll"),
        root_dir.join("scs-telemetry.dll"),
        root_dir.join("launcher-gui").join("src").join("assets").join("scs-telemetry.dll"),
    ];

    let mut source_dll = None;
    for c in &candidate_sources {
        if c.exists() && fs::metadata(c).map(|m| m.len() > 0).unwrap_or(false) {
            source_dll = Some(c.clone());
            break;
        }
    }

    if let Some(src) = source_dll {
        let dest = plugins_dir.join("scs-telemetry.dll");
        let _ = fs::copy(src, dest);

        // Remove conflicting duplicate telemetry plugin
        let dup = plugins_dir.join("ETSSharedMemoryMapPlugin64v3.dll");
        if dup.exists() {
            let _ = fs::remove_file(dup);
        }
        true
    } else {
        false
    }
}

pub fn launch_game<F>(
    game_type: &str,
    root_dir: &Path,
    user: &UserObject,
    config: &AppConfig,
    emit_event: F,
) -> serde_json::Value
where
    F: Fn(&str, serde_json::Value) + Send + Sync + 'static,
{
    let proc_name = if game_type == "ats" { "amtrucks.exe" } else { "eurotrucks2.exe" };
    let app_id = if game_type == "ats" { "270880" } else { "227300" };

    if let Some(cheat) = detect_cheat_process() {
        return serde_json::json!({
            "success": false,
            "code": "CHEAT_DETECTED",
            "error": format!("Yasaklı hile aracı tespit edildi ({}). Lütfen kapatın.", cheat)
        });
    }

    // Resolve target executable
    let mut target_exe = None;
    if game_type == "ats" {
        if let Some(ref p) = config.ats_path {
            let exe = PathBuf::from(p).join("bin").join("win_x64").join("amtrucks.exe");
            if exe.exists() { target_exe = Some(exe); }
        }
    } else {
        let exe = PathBuf::from(&config.ets2_path).join("bin").join("win_x64").join("eurotrucks2.exe");
        if exe.exists() { target_exe = Some(exe); }
    }

    if target_exe.is_none() {
        let detected = crate::config::auto_detect_games();
        if let Some(exe_str) = detected.get("detected")
            .and_then(|d| d.get(game_type))
            .and_then(|g| g.get("exePath"))
            .and_then(|v| v.as_str())
        {
            let p = PathBuf::from(exe_str);
            if p.exists() { target_exe = Some(p); }
        }
    }

    let target_exe = match target_exe {
        Some(e) => e,
        None => {
            return serde_json::json!({
                "success": false,
                "error": "Euro Truck Simulator 2 bulunamadı! Lütfen Ayarlar sekmesinden oyun klasörünüzü seçin."
            });
        }
    };

    // Deploy scs-telemetry.dll
    ensure_telemetry_installed(&target_exe, root_dir);

    // Reset live_session.json to 0 for a clean new driving session
    if let Ok(appdata) = std::env::var("APPDATA") {
        let live_path = PathBuf::from(&appdata).join("truckroad-launcher").join("live_session.json");
        let initial_json = serde_json::json!({
            "sessionDistanceKm": 0.0,
            "speedKph": 0.0,
            "isMoving": false,
            "connected": false
        });
        let _ = fs::write(live_path, serde_json::to_string_pretty(&initial_json).unwrap_or_default());
    }

    // Auto-install cabin live radio streams (live_streams.sii)
    let _ = crate::radio::install_live_streams();

    // Deploy steam_appid.txt
    if let Some(bin_dir) = target_exe.parent() {
        let appid_file = bin_dir.join("steam_appid.txt");
        let _ = fs::write(appid_file, app_id);
    }

    let launch_ticket = create_launch_ticket(user);
    let steam_id = user.steam_id64.as_ref()
        .or(user.steam_id.as_ref())
        .cloned()
        .unwrap_or_else(|| "76561198888313060".to_string());

    // Format driver name with custom VTC tag if configured
    let driver_name = if let Some(ref tag) = config.vtc_tag {
        let clean = tag.trim();
        if !clean.is_empty() {
            if clean.starts_with('[') && clean.ends_with(']') {
                format!("{} {}", clean, user.username)
            } else {
                format!("[{}] {}", clean, user.username)
            }
        } else {
            user.username.clone()
        }
    } else {
        user.username.clone()
    };

    let helper_exe = root_dir.join("bin").join("gamehelper.exe");
    let client_dll = root_dir.join("bin").join("TruckRoadClient.dll");

    emit_event(
        "game-status-update",
        serde_json::json!({
            "state": "launching_game",
            "message": "Euro Truck Simulator 2 TruckRoadMP ile başlatılıyor (DirectX 11)..."
        }),
    );

    let mut launched = false;
    let clean_target_exe = crate::mods::clean_path(&target_exe);
    let clean_client_dll = crate::mods::clean_path(&client_dll);
    let clean_helper_exe = crate::mods::clean_path(&helper_exe);

    let launch_args_str = if config.launch_args.trim().is_empty() {
        "-nointro -rdevice dx11".to_string()
    } else {
        config.launch_args.clone()
    };

    if clean_helper_exe.exists() && clean_client_dll.exists() {
        let mut cmd = Command::new(&clean_helper_exe);
        cmd.args([
            "-mode", "auto",
            "-game", &clean_target_exe.to_string_lossy(),
            "-dll", &clean_client_dll.to_string_lossy(),
            "-user", &driver_name,
            "-steamid", &steam_id,
            "-ticket", &launch_ticket,
            "-server", &config.server_host,
            "-port", &config.server_port.to_string(),
            "-args", &launch_args_str
        ]);
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            const CREATE_NO_WINDOW: u32 = 0x08000000;
            cmd.creation_flags(CREATE_NO_WINDOW);
        }
        cmd.env("TRMP_AUTH_USER", &driver_name);
        cmd.env("TRMP_STEAM_ID", &steam_id);
        cmd.env("TRMP_AUTH_TICKET", &launch_ticket);
        cmd.env("TRMP_SERVER_HOST", &config.server_host);
        cmd.env("TRMP_SERVER_PORT", config.server_port.to_string());
        cmd.env("TRMP_LANG", &config.language);

        if let Ok(_child) = cmd.spawn() {
            launched = true;
        }
    }

    if !launched {
        // Fallback: Steam protocol launch
        let steam_url = format!("steam://rungameid/{}", app_id);
        crate::types::open_external_url(&steam_url);
    }

    // Start background monitor thread
    let emit_event_arc = Arc::new(emit_event);
    let proc_name_string = proc_name.to_string();

    thread::spawn(move || {
        IS_GAME_RUNNING.store(true, Ordering::SeqCst);

        // Wait up to 20 seconds for game to appear
        let mut started = false;
        for _ in 0..20 {
            thread::sleep(Duration::from_secs(1));
            if is_process_running(&proc_name_string) {
                started = true;
                break;
            }
        }

        if started {
            emit_event_arc(
                "game-status-update",
                serde_json::json!({
                    "state": "in_game",
                    "message": "Yoldasın"
                }),
            );

            // Poll until game exits
            while is_process_running(&proc_name_string) {
                thread::sleep(Duration::from_secs(2));
            }
        }

        IS_GAME_RUNNING.store(false, Ordering::SeqCst);
        emit_event_arc(
            "game-status-update",
            serde_json::json!({
                "state": "idle",
                "message": "Oyun kapandı"
            }),
        );
    });

    serde_json::json!({ "success": true, "message": "Oyun başlatıldı" })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_create_and_validate_launch_ticket() {
        let user = UserObject {
            id: 1,
            username: "YAGOME".to_string(),
            display_name: "YAGOME".to_string(),
            email: "yago@truckroadmp.com".to_string(),
            role: "Kurucu & Geliştirici".to_string(),
            level: 99,
            vtc: "TruckRoad Founder VTC".to_string(),
            country: "TR".to_string(),
            steam_id: Some("76561198888313060".to_string()),
            steam_id64: Some("76561198888313060".to_string()),
            verified_steam: true,
            ets2_verified: true,
            ets2_playtime_hours: 1210.0,
            auth_provider: "steam".to_string(),
            registered_date: "2026-11-07".to_string(),
        };

        let ticket = create_launch_ticket(&user);
        assert!(ticket.starts_with("TRMP-V3-RUST-"));

        let secret = crypto::get_effective_master_secret();
        let verified = crypto::verify_ticket(&secret, &ticket, 76561198888313060, "YAGOME", 300);
        assert!(verified.is_ok());

        // Tampered ticket must fail
        let tampered = format!("{}X", ticket);
        assert!(crypto::verify_ticket(&secret, &tampered, 76561198888313060, "YAGOME", 300).is_err());
    }
}

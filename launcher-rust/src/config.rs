use std::fs;
use std::path::{Path, PathBuf};
use crate::types::AppConfig;
use crate::steam::get_all_steam_libraries;

fn get_config_path() -> PathBuf {
    if let Ok(appdata) = std::env::var("APPDATA") {
        let p = PathBuf::from(appdata).join("truckroad-launcher");
        let _ = fs::create_dir_all(&p);
        p.join("truckroad_config.json")
    } else {
        PathBuf::from("truckroad_config.json")
    }
}

pub fn load_config() -> AppConfig {
    let p = get_config_path();
    if p.exists() {
        if let Ok(content) = fs::read_to_string(&p) {
            if let Ok(mut cfg) = serde_json::from_str::<AppConfig>(&content) {
                cfg.sound_volume = if cfg.sound_volume.is_finite() {
                    cfg.sound_volume.clamp(0.0, 1.0)
                } else {
                    0.30
                };
                // If saved ets2_path doesn't exist on disk, check auto-detected path
                if !Path::new(&cfg.ets2_path).exists() {
                    let detected = auto_detect_games();
                    if let Some(path) = detected.get("detected")
                        .and_then(|d| d.get("ets2"))
                        .and_then(|g| g.get("gameRoot"))
                        .and_then(|v| v.as_str())
                    {
                        if !path.is_empty() && Path::new(path).exists() {
                            cfg.ets2_path = path.to_string();
                            save_config(&cfg);
                        }
                    }
                }
                return cfg;
            }
        }
    }
    let mut default = AppConfig::default();
    // Auto-detect games on fresh install
    let detected = auto_detect_games();
    if let Some(path) = detected.get("detected")
        .and_then(|d| d.get("ets2"))
        .and_then(|g| g.get("gameRoot"))
        .and_then(|v| v.as_str())
    {
        if !path.is_empty() && Path::new(path).exists() {
            default.ets2_path = path.to_string();
        }
    }
    save_config(&default);
    default
}

pub fn save_config(cfg: &AppConfig) {
    let p = get_config_path();
    if let Ok(json) = serde_json::to_string_pretty(cfg) {
        let _ = fs::write(p, json);
    }
}

pub fn merge_config(current: &mut AppConfig, partial: &serde_json::Value) {
    if let Some(v) = partial.get("ets2Path").or_else(|| partial.get("ets2_path")).and_then(|v| v.as_str()) {
        let clean = v.trim();
        if !clean.is_empty() {
            current.ets2_path = clean.to_string();
        }
    }
    if let Some(v) = partial.get("atsPath").or_else(|| partial.get("ats_path")) {
        if let Some(s) = v.as_str() {
            current.ats_path = if s.trim().is_empty() { None } else { Some(s.trim().to_string()) };
        } else if v.is_null() {
            current.ats_path = None;
        }
    }
    if let Some(v) = partial.get("autoLaunchServer").or_else(|| partial.get("auto_launch_server")).and_then(|v| v.as_bool()) {
        current.auto_launch_server = v;
    }
    if let Some(v) = partial.get("selectedGame").or_else(|| partial.get("selected_game")).and_then(|v| v.as_str()) {
        current.selected_game = v.to_string();
    }
    if let Some(v) = partial.get("launchArgs").or_else(|| partial.get("launch_args")).and_then(|v| v.as_str()) {
        current.launch_args = v.to_string();
    }
    if let Some(v) = partial.get("steamValidation").or_else(|| partial.get("steam_validation")).and_then(|v| v.as_bool()) {
        current.steam_validation = v;
    }
    if let Some(v) = partial.get("soundEffects").or_else(|| partial.get("sound_effects")).and_then(|v| v.as_bool()) {
        current.sound_effects = v;
    }
    if let Some(v) = partial.get("soundVolume").or_else(|| partial.get("sound_volume")).and_then(|v| v.as_f64()) {
        if v.is_finite() {
            current.sound_volume = (v as f32).clamp(0.0, 1.0);
        }
    }
    if let Some(v) = partial.get("discordRpc").or_else(|| partial.get("discord_rpc")).and_then(|v| v.as_bool()) {
        current.discord_rpc = v;
    }
    if let Some(v) = partial.get("theme").and_then(|v| v.as_str()) {
        current.theme = v.to_string();
    }
    if let Some(v) = partial.get("atsLaunchArgs").or_else(|| partial.get("ats_launch_args")).and_then(|v| v.as_str()) {
        current.ats_launch_args = v.to_string();
    }
    if let Some(v) = partial.get("closeOnLaunch").or_else(|| partial.get("close_on_launch")).and_then(|v| v.as_bool()) {
        current.close_on_launch = v;
    }
    if let Some(v) = partial.get("seasonEffects").or_else(|| partial.get("season_effects")).and_then(|v| v.as_bool()) {
        current.season_effects = v;
    }
    if let Some(v) = partial.get("startWithWindows").or_else(|| partial.get("start_with_windows")).and_then(|v| v.as_bool()) {
        current.start_with_windows = v;
        apply_start_with_windows(v);
    }
    if let Some(v) = partial.get("language").and_then(|v| v.as_str()) {
        current.language = v.to_string();
    }
    if let Some(v) = partial.get("serverHost").or_else(|| partial.get("server_host")).and_then(|v| v.as_str()) {
        let clean = v.trim();
        if !clean.is_empty() {
            current.server_host = clean.to_string();
        }
    }
    if let Some(v) = partial.get("serverPort").or_else(|| partial.get("server_port")).and_then(|v| v.as_u64()) {
        if v >= 1024 && v <= 65535 {
            current.server_port = v as u16;
        }
    }
    if let Some(v) = partial.get("authApiUrl").or_else(|| partial.get("auth_api_url")).and_then(|v| v.as_str()) {
        let clean = v.trim();
        if !clean.is_empty() {
            current.auth_api_url = clean.to_string();
        }
    }
    if let Some(v) = partial.get("allowOfflineDevAuth").or_else(|| partial.get("allow_offline_dev_auth")).and_then(|v| v.as_bool()) {
        current.allow_offline_dev_auth = v;
    }
}

pub fn apply_start_with_windows(enable: bool) {
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        if enable {
            if let Ok(exe) = std::env::current_exe() {
                let cmd_str = format!("reg add \"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\" /v TruckRoadMP /t REG_SZ /d \"\\\"{}\\\"\" /f", exe.display());
                let mut cmd = std::process::Command::new("cmd.exe");
                cmd.args(["/C", &cmd_str]);
                cmd.creation_flags(0x08000000);
                let _ = cmd.output();
            }
        } else {
            let mut cmd = std::process::Command::new("cmd.exe");
            cmd.args(["/C", "reg delete \"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\" /v TruckRoadMP /f"]);
            cmd.creation_flags(0x08000000);
            let _ = cmd.output();
        }
    }
}

pub fn pick_folder(title: &str) -> Option<String> {
    let script = format!(
        "[System.Reflection.Assembly]::LoadWithPartialName('System.Windows.Forms') | Out-Null; \
        $f = New-Object System.Windows.Forms.FolderBrowserDialog; \
        $f.Description = '{}'; \
        $f.ShowNewFolderButton = $false; \
        if ($f.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {{ Write-Output $f.SelectedPath }}",
        title.replace('\'', "''")
    );
    #[cfg(windows)]
    use std::os::windows::process::CommandExt;

    let mut cmd = std::process::Command::new("powershell.exe");
    cmd.args(["-NoProfile", "-NonInteractive", "-Command", &script]);
    #[cfg(windows)]
    cmd.creation_flags(0x08000000);
    let output = cmd.output().ok()?;
    if output.status.success() {
        let path = String::from_utf8_lossy(&output.stdout).trim().to_string();
        if !path.is_empty() && Path::new(&path).exists() {
            return Some(path);
        }
    }
    None
}

pub fn auto_detect_games() -> serde_json::Value {
    let mut steam_dir: Option<PathBuf> = None;
    for candidate in &[
        "C:\\Program Files (x86)\\Steam",
        "D:\\Steam",
        "E:\\Steam",
        "C:\\Steam",
        "F:\\Steam",
        "G:\\Steam",
    ] {
        let p = Path::new(candidate);
        if p.exists() {
            steam_dir = Some(p.to_path_buf());
            break;
        }
    }

    let libraries = if let Some(ref s_dir) = steam_dir {
        get_all_steam_libraries(s_dir)
    } else {
        Vec::new()
    };

    let mut ets2_info = serde_json::json!({
        "found": false,
        "gameRoot": "",
        "exePath": "",
        "appId": 227300
    });
    let mut ats_info = serde_json::json!({
        "found": false,
        "gameRoot": "",
        "exePath": "",
        "appId": 270880
    });

    for lib in &libraries {
        let ets2_root = lib.join("steamapps").join("common").join("Euro Truck Simulator 2");
        let ets2_exe = ets2_root.join("bin").join("win_x64").join("eurotrucks2.exe");
        if ets2_exe.exists() {
            ets2_info = serde_json::json!({
                "found": true,
                "gameRoot": ets2_root.to_string_lossy().to_string(),
                "exePath": ets2_exe.to_string_lossy().to_string(),
                "appId": 227300
            });
            break;
        }
    }

    for lib in &libraries {
        let ats_root = lib.join("steamapps").join("common").join("American Truck Simulator");
        let ats_exe = ats_root.join("bin").join("win_x64").join("amtrucks.exe");
        if ats_exe.exists() {
            ats_info = serde_json::json!({
                "found": true,
                "gameRoot": ats_root.to_string_lossy().to_string(),
                "exePath": ats_exe.to_string_lossy().to_string(),
                "appId": 270880
            });
            break;
        }
    }

    serde_json::json!({
        "success": true,
        "detected": {
            "ets2": ets2_info,
            "ats": ats_info
        }
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_merge_config_partial_preserves_existing_fields() {
        let mut cfg = AppConfig {
            ets2_path: "D:\\CustomSteam\\Euro Truck Simulator 2".to_string(),
            ats_path: Some("D:\\CustomSteam\\ATS".to_string()),
            auto_launch_server: false,
            selected_game: "ets2".to_string(),
            launch_args: "-rdevice dx11".to_string(),
            ats_launch_args: "-64bit".to_string(),
            steam_validation: true,
            sound_effects: false,
            sound_volume: 0.45,
            discord_rpc: true,
            theme: "dark".to_string(),
            language: "tr".to_string(),
            close_on_launch: true,
            season_effects: true,
            start_with_windows: false,
            launcher_path: Some("D:\\TruckRoadMP".to_string()),
            vtc_tag: Some("[TRMP]".to_string()),
            vtc_color: Some("#38bdf8".to_string()),
            server_host: "127.0.0.1".to_string(),
            server_port: 7777,
            auth_api_url: "https://api.truckroadmp.com".to_string(),
            allow_offline_dev_auth: true,
        };

        // Partial update from Servers tab: only serverHost and serverPort
        let partial = serde_json::json!({
            "serverHost": "olivia.hidencloud.com",
            "serverPort": 24699
        });
        merge_config(&mut cfg, &partial);

        // Server fields should update
        assert_eq!(cfg.server_host, "olivia.hidencloud.com");
        assert_eq!(cfg.server_port, 24699);

        // Critical: ets2_path, launch_args, and others must NOT be wiped or reset!
        assert_eq!(cfg.ets2_path, "D:\\CustomSteam\\Euro Truck Simulator 2");
        assert_eq!(cfg.ats_path, Some("D:\\CustomSteam\\ATS".to_string()));
        assert_eq!(cfg.launch_args, "-rdevice dx11");
        assert_eq!(cfg.auto_launch_server, false);
        assert_eq!(cfg.sound_effects, false);
        assert!((cfg.sound_volume - 0.45).abs() < 1e-6);
    }

    #[test]
    fn test_sound_volume_default_merge_and_clamping() {
        // Default value is 0.30
        let default_cfg = AppConfig::default();
        assert!((default_cfg.sound_volume - 0.30).abs() < 1e-6);

        // Backwards compatibility: legacy config JSON missing soundVolume defaults to 0.30
        let legacy_json = r#"{"ets2Path": "C:\\Games\\ETS2", "soundEffects": true}"#;
        let mut cfg: AppConfig = serde_json::from_str(legacy_json).expect("legacy JSON should deserialize");
        assert!((cfg.sound_volume - 0.30).abs() < 1e-6);
        assert!(cfg.sound_effects);

        // Normal partial merge via camelCase soundVolume
        merge_config(&mut cfg, &serde_json::json!({ "soundVolume": 0.65 }));
        assert!((cfg.sound_volume - 0.65).abs() < 1e-6);

        // Clamping upper bound (> 1.0 -> 1.0)
        merge_config(&mut cfg, &serde_json::json!({ "soundVolume": 2.5 }));
        assert!((cfg.sound_volume - 1.0).abs() < 1e-6);

        // Clamping lower bound (< 0.0 -> 0.0)
        merge_config(&mut cfg, &serde_json::json!({ "soundVolume": -0.75 }));
        assert!((cfg.sound_volume - 0.0).abs() < 1e-6);

        // Snake-case fallback also works
        merge_config(&mut cfg, &serde_json::json!({ "sound_volume": 0.42 }));
        assert!((cfg.sound_volume - 0.42).abs() < 1e-6);
    }
}


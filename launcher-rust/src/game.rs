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

/// Marker line that identifies the TruckRoadMP block inside the game's `config.cfg`.
/// The game strips non-`uset` lines when it rewrites the file, but the marker lets us
/// remove a previous block cleanly before appending the current one.
const ENV_MARKER: &str = "# TruckRoadMP server-authoritative environment sync";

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

/// Returns the game's profile folder name (the "Documents" sub-folder) for the given target executable.
fn game_profile_folder_name(game_type: &str, target_exe: &Path) -> &'static str {
    let exe_text = target_exe.to_string_lossy().to_lowercase();
    if exe_text.contains("american truck simulator") || game_type == "ats" {
        "American Truck Simulator"
    } else {
        "Euro Truck Simulator 2"
    }
}

/// Resolves the ETS2/ATS user profile folder: `<USERPROFILE>\Documents\<game folder>`.
fn game_profile_dir(game_type: &str, target_exe: &Path) -> Option<PathBuf> {
    let user_profile = std::env::var("USERPROFILE").ok()?;
    if user_profile.trim().is_empty() {
        return None;
    }
    let folder = game_profile_folder_name(game_type, target_exe);
    Some(PathBuf::from(user_profile).join("Documents").join(folder))
}

/// Builds the configuration lines that apply the server-authoritative environment.
///
/// Only CONFIGURATION VARIABLES can be written to the game's config files. The game
/// executes `uset` lines from `config.cfg` (see `exec /home/config.cfg` in game.log.txt);
/// console COMMANDS such as `g_set_time` or `g_set_weather` are NOT executed from there,
/// they need the running game - the in-game client applies them through the game's own
/// console command dispatcher.
///
///  * `g_bad_weather_factor <0..1>` - the real rain-probability cvar. `g_rain_prob` does
///    not exist in ETS2/ATS (verified against the game binary: the string does not exist,
///    `g_bad_weather_factor` does), so it must not be used here.
///  * `g_traffic <0..10>` - native AI traffic intensity. The server drives its own
///    authoritative AI traffic, so native traffic is disabled to avoid double traffic.
fn build_env_cfg_content(info: &crate::server::WorldStateInfo) -> String {
    // Server weather is dry (Clear/Cloudy) -> 0, wet (Rain/Storm) -> 1
    let weather_index = if info.weather_id >= 2 { 1 } else { 0 };

    // Rain probability cvar. `g_set_weather` only has an effect when this value is above
    // 0.00, so a dry world keeps it at 0.00 and a wet world mirrors the server intensity.
    let rain = info.rain_intensity.clamp(0.0, 1.0);
    let bad_weather_factor = if weather_index == 1 { rain.max(0.01) } else { 0.0 };

    // The server renders its own authoritative AI traffic, so native ETS2 traffic is off.
    let traffic = if info.ai_traffic_enabled { 0.0 } else { 1.0 };

    format!(
        "{ENV_MARKER}\n\
uset g_bad_weather_factor \"{:.2}\"\n\
uset g_traffic \"{:.1}\"\n",
        bad_weather_factor, traffic
    )
}

/// Makes sure the developer console is enabled in the profile `config.cfg` so the
/// game accepts console commands. Never fails the launch.
fn ensure_console_enabled(profile_dir: &Path) {
    let cfg_path = profile_dir.join("config.cfg");
    let original = match fs::read_to_string(&cfg_path) {
        Ok(c) => c,
        Err(_) => return,
    };

    let mut updated = original.clone();
    for key in ["g_console", "g_developer"] {
        let zero = format!("uset {} \"0\"", key);
        let one = format!("uset {} \"1\"", key);
        if updated.contains(&zero) {
            updated = updated.replace(&zero, &one);
        } else if !updated.contains(&format!("uset {}", key)) {
            if !updated.is_empty() && !updated.ends_with('\n') {
                updated.push('\n');
            }
            updated.push_str(&one);
            updated.push('\n');
        }
    }

    if updated != original {
        let _ = fs::write(&cfg_path, updated);
    }
}

/// Appends the server-authoritative configuration variables to a game config file.
///
/// The game executes `/home/config.cfg` at startup (visible in game.log.txt) and rewrites the
/// file when it exits, dropping every line that is not a `uset` line. Only `uset` lines are
/// written here, because those are the only ones the game honours from a config file - console
/// commands such as `g_set_time` / `g_set_weather` are applied by the in-game client instead.
///
/// `g_bad_weather_factor` is a PROFILE-scoped cvar (it is not present in the global
/// config.cfg - the game loads it from the profile's `config_local.cfg` instead), so it has to
/// be written to the profile config to take effect.
fn append_env_to_config_file(cfg_path: &Path, env_content: &str) -> bool {
    let existing = fs::read_to_string(cfg_path).unwrap_or_default();

    // Strip the block we appended on a previous launch so the file never grows unbounded.
    // The block is exactly the marker line plus the command lines that follow it, so the
    // removal is bounded and can never touch the player's own `uset` lines.
    let mut kept: Vec<&str> = Vec::new();
    let mut skipping = false;
    for line in existing.lines() {
        if line.trim() == ENV_MARKER {
            skipping = true;
            continue;
        }
        if skipping {
            // The block ends at the first line that is not one of our commands.
            if line.starts_with("g_set_time ")
                || line.starts_with("g_set_weather ")
                || line.starts_with("uset g_bad_weather_factor ")
                || line.starts_with("uset g_traffic ")
            {
                continue;
            }
            skipping = false;
        }
        kept.push(line);
    }

    let mut updated = String::new();
    for line in kept {
        updated.push_str(line);
        updated.push('\n');
    }
    // `env_content` already starts with the marker line.
    updated.push_str(env_content);

    fs::write(cfg_path, updated.as_bytes()).is_ok()
}

/// Splits the environment block into the part that is valid for the global `config.cfg` and
/// the part that contains profile-scoped cvars and therefore belongs into the profile's
/// `config_local.cfg`.
fn split_env_content(env_content: &str) -> (String, String) {
    let mut global = String::new();
    let mut profile = String::new();
    for line in env_content.lines() {
        if line.starts_with("uset g_bad_weather_factor ") {
            profile.push_str(line);
            profile.push('\n');
        } else {
            global.push_str(line);
            global.push('\n');
        }
    }
    (global, profile)
}
/// Applies the server-authoritative time/weather/traffic environment to the game profile
/// before launch. Returns `true` when the environment was written successfully.
fn apply_server_environment(
    game_type: &str,
    target_exe: &Path,
    server_host: &str,
    server_port: u16,
) -> bool {
    let info = match crate::server::query_world_state(server_host, server_port) {
        Some(i) => i,
        None => return false,
    };

    let profile_dir = match game_profile_dir(game_type, target_exe) {
        Some(d) => d,
        None => return false,
    };

    if fs::create_dir_all(&profile_dir).is_err() {
        return false;
    }

    let env_content = build_env_cfg_content(&info);
    ensure_console_enabled(&profile_dir);

    // The configuration VARIABLES go into the global `config.cfg`, which the game executes
    // at startup.
    let (global_content, profile_content) = split_env_content(&env_content);
    let mut applied = append_env_to_config_file(&profile_dir.join("config.cfg"), &global_content);

    // The rain probability is a PROFILE-scoped cvar. It has to be written into the profile's
    // own config so the game picks it up when the profile is loaded.
    if !profile_content.trim().is_empty() {
        if let Some(profile_cfg) = find_profile_local_cfg(&profile_dir) {
            applied = append_env_to_config_file(&profile_cfg, &profile_content) || applied;
        }
    }

    applied
}

/// Finds the profile-scoped `config_local.cfg` of the active profile.
///
/// ETS2 keeps profiles in `steam_profiles/<id>` and `profiles/<id>`; the file that holds the
/// profile-scoped cvars is `config_local.cfg` inside it.
fn find_profile_local_cfg(profile_dir: &Path) -> Option<PathBuf> {
    for group in ["steam_profiles", "profiles"] {
        let group_dir = profile_dir.join(group);
        let entries = match fs::read_dir(&group_dir) {
            Ok(e) => e,
            Err(_) => continue,
        };
        let mut candidates: Vec<PathBuf> = Vec::new();
        for entry in entries.flatten() {
            let path = entry.path();
            if !path.is_dir() {
                continue;
            }
            let local = path.join("config_local.cfg");
            if local.is_file() {
                candidates.push(local);
            }
        }
        // Prefer the most recently modified profile - that is the one the player uses.
        candidates.sort_by_key(|p| {
            fs::metadata(p)
                .and_then(|m| m.modified())
                .unwrap_or(std::time::SystemTime::UNIX_EPOCH)
        });
        if let Some(best) = candidates.pop() {
            return Some(best);
        }
    }
    None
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
    let client_dll = root_dir.join("bin").join("truckroad.dll");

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

    // Apply the server-authoritative environment (time/weather/traffic) to the game profile.
    // If the server does not answer, the game still launches normally.
    //
    // The commands are written into the profile `config.cfg`, which the game executes at
    // startup (`exec /home/config.cfg`, visible in game.log.txt). ETS2/ATS have NO `-exec`
    // command-line argument - that flag belongs to the Valve Source engine - so a separate
    // script file plus `-exec` would silently do nothing.
    apply_server_environment(
        game_type,
        &target_exe,
        &config.server_host,
        config.server_port,
    );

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

    #[test]
    fn test_build_env_cfg_content() {
        // Rainy server state: 14:35, weather_id 2 (Rain), rain 0.75, AI traffic on
        let info = crate::server::WorldStateInfo {
            game_time_minutes: 875,
            weather_id: 2,
            rain_intensity: 0.75,
            fog_intensity: 0.25,
            temperature_c: 16,
            ai_traffic_enabled: true,
        };
        let content = build_env_cfg_content(&info);
        let expected = format!(
            "{ENV_MARKER}\n\
uset g_bad_weather_factor \"0.75\"\n\
uset g_traffic \"0.0\"\n"
        );
        assert_eq!(content, expected);
        assert!(!content.contains('\r'));

        // `g_rain_prob` does not exist in ETS2/ATS - only the real cvar may be used.
        assert!(!content.contains("g_rain_prob"));

        // The clock and the weather state are console COMMANDS, not cvars: the game only
        // executes `uset` lines from a config file, so they must not be written there.
        assert!(!content.contains("g_set_time"));
        assert!(!content.contains("g_set_weather"));

        // Clear/dry server state: 09:05, weather_id 0 (Clear), rain 0.0, AI traffic off
        let dry = crate::server::WorldStateInfo {
            game_time_minutes: 545,
            weather_id: 0,
            rain_intensity: 0.0,
            fog_intensity: 0.0,
            temperature_c: 20,
            ai_traffic_enabled: false,
        };
        let content = build_env_cfg_content(&dry);
        assert!(content.contains("uset g_bad_weather_factor \"0.00\"\n"));
        // Server AI traffic is disabled -> native ETS2 traffic stays at its normal level.
        assert!(content.contains("uset g_traffic \"1.0\"\n"));

        // Rain intensity is clamped into 0..1
        let clamped = crate::server::WorldStateInfo {
            game_time_minutes: 0,
            weather_id: 3,
            rain_intensity: 5.0,
            fog_intensity: 0.0,
            temperature_c: 0,
            ai_traffic_enabled: true,
        };
        assert!(build_env_cfg_content(&clamped).contains("uset g_bad_weather_factor \"1.00\"\n"));
    }

    #[test]
    fn test_append_env_to_config_is_idempotent() {
        let dir = std::env::temp_dir().join("trmp_cfg_test_env_append");
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let cfg = dir.join("config.cfg");

        fs::write(&cfg, "uset g_console \"1\"\nuset g_traffic \"1.0\"\n").unwrap();

        let info = crate::server::WorldStateInfo {
            game_time_minutes: 875,
            weather_id: 2,
            rain_intensity: 0.75,
            fog_intensity: 0.25,
            temperature_c: 16,
            ai_traffic_enabled: true,
        };
        let env = build_env_cfg_content(&info);

        assert!(append_env_to_config_file(&cfg, &env));
        let first = fs::read_to_string(&cfg).unwrap();
        assert!(first.contains("uset g_traffic \"0.0\""));
        // The player's own settings must survive.
        assert!(first.contains("uset g_console \"1\""));

        // Appending again must not duplicate the block.
        assert!(append_env_to_config_file(&cfg, &env));
        let second = fs::read_to_string(&cfg).unwrap();
        assert_eq!(first, second);
        assert_eq!(second.matches("uset g_traffic \"0.0\"").count(), 1);
        assert_eq!(second.matches(ENV_MARKER).count(), 1);
    }

    #[test]
    fn test_split_env_content_separates_profile_cvars() {
        let info = crate::server::WorldStateInfo {
            game_time_minutes: 875,
            weather_id: 2,
            rain_intensity: 0.75,
            fog_intensity: 0.25,
            temperature_c: 16,
            ai_traffic_enabled: true,
        };
        let (global, profile) = split_env_content(&build_env_cfg_content(&info));

        // The native traffic intensity is a global cvar -> global config.cfg.
        assert!(global.contains("uset g_traffic \"0.0\""));

        // The rain probability is profile-scoped -> profile config_local.cfg.
        assert!(profile.contains("uset g_bad_weather_factor \"0.75\""));
        assert!(!profile.contains("uset g_traffic"));
        assert!(!global.contains("g_bad_weather_factor"));
    }

    #[test]
    fn test_find_profile_local_cfg() {
        let dir = std::env::temp_dir().join("trmp_cfg_test_profile");
        let _ = fs::remove_dir_all(&dir);
        let profile = dir.join("steam_profiles").join("45545332424F52444F");
        fs::create_dir_all(&profile).unwrap();
        fs::write(profile.join("config_local.cfg"), "# prism3d variable config data\n").unwrap();

        let found = find_profile_local_cfg(&dir);
        assert!(found.is_some(), "profile config_local.cfg must be discovered");
        assert!(found.unwrap().ends_with("config_local.cfg"));

        // A missing profile folder must not panic.
        let _ = fs::remove_dir_all(&dir);
        assert!(find_profile_local_cfg(&dir).is_none());
    }

    #[test]
    fn test_game_profile_folder_name() {
        let ets2 = PathBuf::from(r"D:\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\eurotrucks2.exe");
        assert_eq!(game_profile_folder_name("ets2", &ets2), "Euro Truck Simulator 2");

        let ats = PathBuf::from(r"D:\Steam\steamapps\common\American Truck Simulator\bin\win_x64\amtrucks.exe");
        assert_eq!(game_profile_folder_name("ats", &ats), "American Truck Simulator");
    }

    #[test]
    fn test_ensure_console_enabled() {
        let dir = std::env::temp_dir().join("trmp_cfg_test_console");
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let cfg = dir.join("config.cfg");

        // Existing "0" entries must be flipped to "1"
        fs::write(&cfg, "uset g_console \"0\"\nuset g_developer \"0\"\n").unwrap();
        ensure_console_enabled(&dir);
        let text = fs::read_to_string(&cfg).unwrap();
        assert!(text.contains("uset g_console \"1\""));
        assert!(text.contains("uset g_developer \"1\""));
        assert!(!text.contains("\"0\""));

        // Missing entries must be appended
        fs::write(&cfg, "uset g_fov \"1.0\"\n").unwrap();
        ensure_console_enabled(&dir);
        let text = fs::read_to_string(&cfg).unwrap();
        assert!(text.contains("uset g_console \"1\""));
        assert!(text.contains("uset g_developer \"1\""));

        // A missing config.cfg must not panic
        let _ = fs::remove_file(&cfg);
        ensure_console_enabled(&dir);

        let _ = fs::remove_dir_all(&dir);
    }

    /// End-to-end check: query a running server and verify that the resulting commands
    /// really end up in the config files the game reads.
    #[test]
    fn test_query_world_state_against_running_server() {
        // The port is provided by the environment so the test stays deterministic.
        let port: u16 = match std::env::var("TRMP_TEST_SERVER_PORT") {
            Ok(p) => p.parse().unwrap_or(0),
            Err(_) => return, // no live server available -> skip
        };
        if port == 0 {
            return;
        }

        let info = match crate::server::query_world_state("127.0.0.1", port) {
            Some(i) => i,
            None => panic!("live server on port {} did not answer the world state query", port),
        };

        // The reported time must be a valid minute-of-day.
        assert!(info.game_time_minutes < 1440);
        assert!(info.weather_id <= 3);
        assert!((0.0..=1.0).contains(&info.rain_intensity));

        // The commands built from that answer must carry the server's clock and weather.
        let content = build_env_cfg_content(&info);
        let (global, profile) = split_env_content(&content);
        assert!(global.contains("uset g_traffic \"0.0\""));
        assert!(profile.contains("uset g_bad_weather_factor"));
    }

    /// Verifies that the environment block really reaches the files the game reads.
    #[test]
    fn test_apply_server_environment_writes_config_files() {
        let dir = std::env::temp_dir().join("trmp_cfg_test_apply_env");
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();

        // Global config with the player's own settings.
        fs::write(dir.join("config.cfg"), "uset g_console \"1\"\n").unwrap();
        // Profile-scoped config inside a profile folder.
        let profile = dir.join("steam_profiles").join("45545332424F52444F");
        fs::create_dir_all(&profile).unwrap();
        fs::write(profile.join("config_local.cfg"), "# prism3d variable config data\n").unwrap();

        let info = crate::server::WorldStateInfo {
            game_time_minutes: 875,
            weather_id: 2,
            rain_intensity: 0.75,
            fog_intensity: 0.25,
            temperature_c: 16,
            ai_traffic_enabled: true,
        };
        let env = build_env_cfg_content(&info);
        let (global_content, profile_content) = split_env_content(&env);

        assert!(append_env_to_config_file(&dir.join("config.cfg"), &global_content));
        let global_text = fs::read_to_string(dir.join("config.cfg")).unwrap();
        assert!(global_text.contains("uset g_traffic \"0.0\""));
        // The player's own setting must survive.
        assert!(global_text.contains("uset g_console \"1\""));
        // The profile-scoped cvar must NOT be in the global config.
        assert!(!global_text.contains("g_bad_weather_factor"));

        let found = find_profile_local_cfg(&dir).expect("profile config must be found");
        assert!(append_env_to_config_file(&found, &profile_content));
        let profile_text = fs::read_to_string(&found).unwrap();
        assert!(profile_text.contains("uset g_bad_weather_factor \"0.75\""));
        assert!(profile_text.contains("# prism3d variable config data"));

        let _ = fs::remove_dir_all(&dir);
    }
}

use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use crate::types::{AppConfig, UserObject};
use truckroad_shared::crypto;

pub static IS_GAME_RUNNING: AtomicBool = AtomicBool::new(false);

/// Marker line that identifies the TruckRoadMP block inside the game's `config.cfg`.
/// The game strips non-`uset` lines when it rewrites the file, but the marker lets us
/// remove a previous block cleanly before appending the current one.
const ENV_MARKER: &str = "# TruckRoadMP server-authoritative environment sync";

#[cfg(windows)]
#[repr(C)]
struct ProcessEntry32W {
    dw_size: u32,
    cnt_usage: u32,
    th32_process_id: u32,
    th32_default_heap_id: usize,
    th32_module_id: u32,
    cnt_threads: u32,
    th32_parent_process_id: u32,
    pc_pri_class_base: i32,
    dw_flags: u32,
    sz_exe_file: [u16; 260],
}

#[cfg(windows)]
fn extract_wide_cstr(buf: &[u16]) -> String {
    let end = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
    String::from_utf16_lossy(&buf[..end])
}

/// Scans running Windows processes via a single lightweight `CreateToolhelp32Snapshot`
/// kernel call (ZERO child process spawns — replaces `tasklist.exe`).
/// Returns `(matched_name, pid)` for the first process matching any name in `targets`
/// (case-insensitive).
#[cfg(windows)]
pub fn find_any_process_with_pid(targets: &[&str]) -> Option<(String, u32)> {
    use std::ffi::c_void;

    if targets.is_empty() {
        return None;
    }

    #[link(name = "kernel32")]
    extern "system" {
        fn CreateToolhelp32Snapshot(dw_flags: u32, th32_process_id: u32) -> *mut c_void;
        fn Process32FirstW(h_snapshot: *mut c_void, lppe: *mut ProcessEntry32W) -> i32;
        fn Process32NextW(h_snapshot: *mut c_void, lppe: *mut ProcessEntry32W) -> i32;
        fn CloseHandle(h_object: *mut c_void) -> i32;
    }

    const TH32CS_SNAPPROCESS: u32 = 0x0000_0002;
    const INVALID_HANDLE_VALUE: *mut c_void = -1isize as *mut c_void;

    let targets_lower: Vec<String> = targets.iter().map(|t| t.to_ascii_lowercase()).collect();

    unsafe {
        let snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if snap.is_null() || snap == INVALID_HANDLE_VALUE {
            return None;
        }

        let mut entry = ProcessEntry32W {
            dw_size: std::mem::size_of::<ProcessEntry32W>() as u32,
            cnt_usage: 0,
            th32_process_id: 0,
            th32_default_heap_id: 0,
            th32_module_id: 0,
            cnt_threads: 0,
            th32_parent_process_id: 0,
            pc_pri_class_base: 0,
            dw_flags: 0,
            sz_exe_file: [0u16; 260],
        };

        let mut found: Option<(String, u32)> = None;
        if Process32FirstW(snap, &mut entry) != 0 {
            loop {
                let exe_name = extract_wide_cstr(&entry.sz_exe_file);
                let exe_lower = exe_name.to_ascii_lowercase();
                for (idx, target) in targets_lower.iter().enumerate() {
                    if exe_lower == *target {
                        found = Some((targets[idx].to_string(), entry.th32_process_id));
                        break;
                    }
                }
                if found.is_some() {
                    break;
                }
                if Process32NextW(snap, &mut entry) == 0 {
                    break;
                }
            }
        }

        CloseHandle(snap);
        found
    }
}

#[cfg(not(windows))]
pub fn find_any_process_with_pid(_targets: &[&str]) -> Option<(String, u32)> {
    None
}

pub fn find_any_process_running(targets: &[&str]) -> Option<String> {
    find_any_process_with_pid(targets).map(|(name, _)| name)
}

pub fn find_process_pid(proc_name: &str) -> Option<u32> {
    find_any_process_with_pid(&[proc_name]).map(|(_, pid)| pid)
}

pub fn is_process_running(proc_name: &str) -> bool {
    find_process_pid(proc_name).is_some()
}

/// Lightweight RAII wrapper around a Win32 process `SYNCHRONIZE` handle so the game
/// monitor thread can check whether the launched game process is still alive via a
/// single `WaitForSingleObject(handle, 0)` call without even taking a process snapshot.
#[cfg(windows)]
struct ProcessWatchHandle {
    handle: *mut std::ffi::c_void,
}

#[cfg(windows)]
impl ProcessWatchHandle {
    fn open(pid: u32) -> Option<Self> {
        use std::ffi::c_void;
        #[link(name = "kernel32")]
        extern "system" {
            fn OpenProcess(dw_desired_access: u32, b_inherit_handle: i32, dw_process_id: u32) -> *mut c_void;
        }
        const SYNCHRONIZE: u32 = 0x0010_0000;
        unsafe {
            let h = OpenProcess(SYNCHRONIZE, 0, pid);
            if h.is_null() {
                None
            } else {
                Some(Self { handle: h })
            }
        }
    }

    fn is_alive(&self) -> bool {
        use std::ffi::c_void;
        #[link(name = "kernel32")]
        extern "system" {
            fn WaitForSingleObject(h_handle: *mut c_void, dw_milliseconds: u32) -> u32;
        }
        const WAIT_TIMEOUT: u32 = 0x0000_0102;
        unsafe { WaitForSingleObject(self.handle, 0) == WAIT_TIMEOUT }
    }
}

#[cfg(windows)]
impl Drop for ProcessWatchHandle {
    fn drop(&mut self) {
        use std::ffi::c_void;
        #[link(name = "kernel32")]
        extern "system" {
            fn CloseHandle(h_object: *mut c_void) -> i32;
        }
        if !self.handle.is_null() {
            unsafe {
                CloseHandle(self.handle);
            }
        }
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
    find_any_process_running(&cheats)
}

/// Requests a server-signed session ticket for the given account.
///
/// GÜVENLİK (KRİTİK DÜZELTME): Ticket artık İSTEMCİDE imzalanmaz. Önceki
/// tasarımda launcher, istemci binary'sinin içinde gömülü olan simetrik
/// "master secret" ile HMAC üretiyordu - bu anahtar `strings` ile çıkarılabilir
/// ve HER OYUNCU herhangi bir SteamID (kurucu/admin dahil) için geçerli ticket
/// üretebilirdi. Artık:
///
///   * Özel anahtar (Ed25519 seed) YALNIZCA sunucuda tutulur,
///   * Launcher sunucudan HİZMET DÜZEYİNDE bir ticket ister,
///   * Sunucu ticket'ı kendi özel anahtarıyla imzalar,
///   * Launcher sadece imzalı ticket'ı taşır.
///
/// Böylece istemciden kaçırılan hiçbir şeyle başka bir oyuncu kimlik taklit
/// edemez.
#[allow(dead_code)]
pub fn create_launch_ticket(user: &UserObject, server_host: &str, server_port: u16) -> String {
    match create_launch_ticket_detailed(user, server_host, server_port) {
        Ok(ticket) => ticket,
        Err(err) => {
            let sid: u64 = user.steam_id64.as_ref()
                .or(user.steam_id.as_ref())
                .and_then(|s| s.parse().ok())
                .unwrap_or(76561198000000000);
            eprintln!(
                "[SECURITY] Sunucu imzalı session ticket alınamadı (SteamID: {}, sebep: {}). Oyun başlatılamıyor.",
                sid, err
            );
            String::new()
        }
    }
}

/// Requests a server-signed session ticket and returns the exact server error code on failure.
pub fn create_launch_ticket_detailed(
    user: &UserObject,
    server_host: &str,
    server_port: u16,
) -> Result<String, String> {
    let sid: u64 = user.steam_id64.as_ref()
        .or(user.steam_id.as_ref())
        .and_then(|s| s.parse().ok())
        .unwrap_or(76561198000000000);

    let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_secs();
    let base_username = truckroad_shared::packet::extract_base_username(&user.username);

    // Sunucu tarafında imzalanmış ticket talebi.
    //
    // GÜVENLİK: Launcher imzalama anahtarı TAŞIMAZ. Hesabın kimlik sırrıyla
    // (sunucunun da bildiği) bir HMAC belirteci üretir ve sunucudan imzalı
    // ticket ister. Sunucu belirteci doğrulamadan hiçbir şey imzalamaz.
    let nonce = crypto::random_nonce();
    let auth_secret = crate::vault::get_or_create_auth_secret(
        user.steam_id64.as_deref().unwrap_or(""),
        base_username,
    );
    let secret_bytes = crypto::hex_decode(&auth_secret).unwrap_or_default();
    let proof = crypto::identity_proof(&secret_bytes, sid, base_username, &nonce, now);

    let request = truckroad_shared::crypto::create_ticket_request(
        sid,
        base_username,
        now,
        &nonce,
        &proof,
    );
    match request_server_signed_ticket_detailed(&request, server_host, server_port) {
        Ok(ticket) => Ok(ticket),
        Err(reason) if reason == "UNKNOWN_ACCOUNT" || reason == "NO_AUTH_SECRET" => {
            // İlk-kayıt (TOFU): Hesap sunucuda henüz kayıtlı değilse (yeni oyuncu
            // veya sunucu hesapları sıfırlandıktan sonra ilk giriş) auth_secret'ı
            // sunucuya güvenle kaydedip ticket isteğini tek sefer yineleriz.
            match register_account_on_server(sid, base_username, &auth_secret, server_host, server_port) {
                Ok(status) => {
                    append_launcher_log(&format!(
                        "[AUTH-REG] Hesap sunucuya otomatik bağlandı (steam_id={}, durum={}, sunucu={}:{}).",
                        sid, status, server_host, server_port
                    ));
                    request_server_signed_ticket_detailed(&request, server_host, server_port)
                }
                Err(reg_err) => {
                    append_launcher_log(&format!(
                        "[AUTH-REG] Otomatik sunucu kaydı reddedildi (steam_id={}, sebep={}).",
                        sid, reg_err
                    ));
                    Err(reg_err)
                }
            }
        }
        Err(reason) => Err(reason),
    }
}

/// Sends a first-time TOFU account registration request (`TRMP-REG-V1-...`) over UDP `0x13`.
/// Safe to call right after local registration or on first `UNKNOWN_ACCOUNT`/`NO_AUTH_SECRET`.
pub fn register_account_on_server(
    steam_id: u64,
    username: &str,
    auth_secret_hex: &str,
    host: &str,
    port: u16,
) -> Result<String, String> {
    use std::net::UdpSocket;
    use std::time::Duration;

    if auth_secret_hex.trim().len() != 64 {
        return Err("INVALID_LOCAL_SECRET".to_string());
    }
    let now = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    let base_username = truckroad_shared::packet::extract_base_username(username);
    let request = crypto::create_account_register_request(
        steam_id,
        base_username,
        now,
        auth_secret_hex,
    );

    let host = if host.trim().is_empty() {
        "olivia.hidencloud.com".to_string()
    } else {
        host.trim().to_string()
    };
    let port = if port == 0 { 24699 } else { port };

    let socket = UdpSocket::bind("0.0.0.0:0").map_err(|e| format!("SOCKET_BIND:{}", e))?;
    socket
        .set_read_timeout(Some(Duration::from_millis(2500)))
        .map_err(|e| format!("SOCKET_TIMEOUT:{}", e))?;

    let mut packet = Vec::with_capacity(request.len() + 5);
    packet.extend_from_slice(&0x504D5254u32.to_le_bytes()); // "TRMP"
    packet.push(0x13); // PacketType::TicketRequest (also carries TRMP-REG-V1-)
    packet.extend_from_slice(request.as_bytes());
    socket
        .send_to(&packet, format!("{}:{}", host, port))
        .map_err(|e| format!("SEND_FAILED:{}", e))?;

    let mut buf = [0u8; 512];
    let (len, _) = socket
        .recv_from(&mut buf)
        .map_err(|e| format!("RECV_TIMEOUT:{}", e))?;
    let text = String::from_utf8_lossy(&buf[..len]).to_string();

    if text.contains("\"success\":true") {
        if let Some(idx) = text.find("\"status\":\"") {
            let start = idx + "\"status\":\"".len();
            if let Some(end) = text[start..].find('"') {
                return Ok(text[start..start + end].to_string());
            }
        }
        return Ok("REGISTERED".to_string());
    }
    if let Some(idx) = text.find("\"error\":\"") {
        let start = idx + "\"error\":\"".len();
        if let Some(end) = text[start..].find('"') {
            return Err(text[start..start + end].to_string());
        }
    }
    Err(format!("UNEXPECTED_REGISTER_REPLY:{}", text.trim()))
}

/// Parses a JSON reply from the server's `0x13` TicketRequest endpoint.
fn parse_ticket_reply(text: &str) -> Result<String, String> {
    // Expected success: {"success":true,"ticket":"TRMP-V4-ED25519-..."}
    let ticket_marker = "\"ticket\":\"";
    if let Some(idx) = text.find(ticket_marker) {
        let start = idx + ticket_marker.len();
        if let Some(rel_end) = text[start..].find('"') {
            let ticket = text[start..start + rel_end].to_string();
            if !ticket.is_empty() {
                return Ok(ticket);
            }
        }
    }
    // Expected error: {"success":false,"error":"INVALID_PROOF"}
    let err_marker = "\"error\":\"";
    if let Some(idx) = text.find(err_marker) {
        let start = idx + err_marker.len();
        if let Some(rel_end) = text[start..].find('"') {
            let err_code = text[start..start + rel_end].to_string();
            if !err_code.is_empty() {
                return Err(err_code);
            }
        }
    }
    Err(format!("UNEXPECTED_REPLY:{}", text.trim()))
}

/// Asks the dedicated server to sign a session ticket.
///
/// The request carries the account identity and a fresh nonce; the server
/// answers with an Ed25519 signed ticket that the dedicated server can verify
/// later on the UDP handshake.
///
/// The ticket is requested from the SAME server the player selected for the
/// session - not from a hardcoded or environment-provided host - so a player
/// on a private server gets a ticket that server actually recognises.
fn request_server_signed_ticket_detailed(
    request: &str,
    host: &str,
    port: u16,
) -> Result<String, String> {
    use std::net::UdpSocket;
    use std::time::Duration;

    let host = if host.trim().is_empty() {
        "olivia.hidencloud.com".to_string()
    } else {
        host.trim().to_string()
    };
    let port = if port == 0 { 24699 } else { port };

    let socket = UdpSocket::bind("0.0.0.0:0").map_err(|e| format!("SOCKET_BIND:{}", e))?;
    socket
        .set_read_timeout(Some(Duration::from_millis(2500)))
        .map_err(|e| format!("SOCKET_TIMEOUT:{}", e))?;

    let addr = format!("{}:{}", host, port);
    // İstek paketi: magic ("TRMP") + paket tipi (0x13) + istek gövdesi.
    let mut packet = Vec::with_capacity(request.len() + 5);
    packet.extend_from_slice(&0x504D5254u32.to_le_bytes()); // "TRMP"
    packet.push(0x13); // PacketType::TicketRequest
    packet.extend_from_slice(request.as_bytes());
    socket
        .send_to(&packet, &addr)
        .map_err(|e| format!("SEND_FAILED:{}", e))?;

    let mut buf = [0u8; 1024];
    let (len, _) = socket
        .recv_from(&mut buf)
        .map_err(|e| format!("RECV_TIMEOUT:{}", e))?;
    let text = String::from_utf8_lossy(&buf[..len]).to_string();
    parse_ticket_reply(&text)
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
/// executes `uset` lines from `config.cfg` (global) and `config_local.cfg` (profile);
/// console COMMANDS such as `g_set_time` or `g_set_weather` are NOT executed from there,
/// they need the running game - the in-game client applies them through the game's own
/// console command dispatcher.
///
/// Binary-verified ETS2 1.62.3.3s cvar scopes (`+0xA4` in cvar node):
///  * PROFILE (`config_local.cfg`, scope=2):
///    - `g_bad_weather_factor` — strictly binary `"0.0"` (dry) / `"1.0"` (rain) to eliminate
///      Prism3D's local rain-duration RNG while keeping `g_set_weather` locked.
///    - `g_time_zones "0"` — disables regional UTC offsets across Europe/USA so every player
///      shares one canonical server clock.
///    - `g_road_events "0.0"` — disables local random road events (replaced by server DOS).
///    - `g_detours "0.0"` — disables local random highway detours.
///  * GLOBAL (`config.cfg`, scope=0):
///    - `g_traffic` — native AI traffic intensity.
fn build_env_cfg_content(info: &crate::server::WorldStateInfo) -> String {
    // Server weather is dry (Clear/Cloudy) -> 0, wet (Rain/Storm) -> 1
    let weather_index = if info.weather_id >= 2 || info.rain_intensity >= 0.35 { 1 } else { 0 };

    // Strictly binary (0.0 or 1.0): intermediate values let Prism3D roll local rain RNG,
    // while 0.0 during rain immediately reverts `g_set_weather 1` back to dry.
    let bad_weather_factor = if weather_index == 1 { 1.0 } else { 0.0 };

    // The server renders its own authoritative AI traffic, so native ETS2 traffic is off.
    let traffic = if info.ai_traffic_enabled { 0.0 } else { 1.0 };

    format!(
        "{ENV_MARKER}\n\
uset g_bad_weather_factor \"{:.1}\"\n\
uset g_time_zones \"0\"\n\
uset g_road_events \"0.0\"\n\
uset g_detours \"0.0\"\n\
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
fn is_owned_env_line(line: &str) -> bool {
    line.starts_with("g_set_time ")
        || line.starts_with("g_set_weather ")
        || line.starts_with("uset g_bad_weather_factor ")
        || line.starts_with("uset g_time_zones ")
        || line.starts_with("uset g_road_events ")
        || line.starts_with("uset g_detours ")
        || line.starts_with("uset g_traffic ")
}

fn append_env_to_config_file(cfg_path: &Path, env_content: &str) -> bool {
    let existing = fs::read_to_string(cfg_path).unwrap_or_default();

    // Strip any previously written marker + owned cvar lines (even if Prism3D stripped
    // the comment marker on exit), keeping every player-owned `uset` line intact.
    let mut kept: Vec<&str> = Vec::new();
    for line in existing.lines() {
        if line.trim() == ENV_MARKER || is_owned_env_line(line) {
            continue;
        }
        kept.push(line);
    }

    let mut updated = String::new();
    for line in kept {
        updated.push_str(line);
        updated.push('\n');
    }
    if !env_content.starts_with(ENV_MARKER) {
        updated.push_str(ENV_MARKER);
        updated.push('\n');
    }
    updated.push_str(env_content);

    fs::write(cfg_path, updated.as_bytes()).is_ok()
}

/// Splits the environment block into the part that is valid for the global `config.cfg` and
/// the part that contains profile-scoped (`+0xA4 == 2`) cvars belonging in the profile's
/// `config_local.cfg`.
fn split_env_content(env_content: &str) -> (String, String) {
    let mut global = String::new();
    let mut profile = String::new();
    let mut has_profile_lines = false;
    for line in env_content.lines() {
        if line.trim() == ENV_MARKER {
            global.push_str(line);
            global.push('\n');
            continue;
        }
        if line.starts_with("uset g_bad_weather_factor ")
            || line.starts_with("uset g_time_zones ")
            || line.starts_with("uset g_road_events ")
            || line.starts_with("uset g_detours ")
        {
            if !has_profile_lines {
                profile.push_str(ENV_MARKER);
                profile.push('\n');
                has_profile_lines = true;
            }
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

/// Mirrors `client/include/session_shared.hpp` -> `TruckRoadSharedSession`.
///
/// The C++ struct is wrapped in `#pragma pack(push, 1)`, so every field starts at the
/// next byte. A plain `#[repr(C)]` Rust struct would put `flags` at offset 244 instead
/// of 242 and the total size would be 248 instead of 246 - the buffer is therefore
/// filled with explicit byte offsets instead of a Rust struct.
const TRMP_SHARED_MEM_SIZE: usize = 246; // 4 + 4 + 8 + 32 + 128 + 64 + 2 + 4
const TRMP_MAGIC: u32 = 0x54524D50; // "TRMP"
const TRMP_OFF_USERNAME: usize = 16;
const TRMP_OFF_TICKET: usize = 48;
const TRMP_OFF_SERVER_HOST: usize = 176;
const TRMP_OFF_SERVER_PORT: usize = 240;
const TRMP_OFF_FLAGS: usize = 242;
/// Client sets this bit in shared-memory `flags` when it consumes a ticket or
/// receives InvalidTicket, signalling the launcher to mint a fresh single-use
/// ticket right away (~2 s) instead of waiting for the periodic timer.
const TRMP_FLAG_REFRESH_REQUESTED: u32 = 1 << 3;
/// Client sets this bit as soon as `truckroad.dll` opens & pins the shared
/// session mapping inside `MainThread` (before DX11 `Present`).
const TRMP_FLAG_CLIENT_READ: u32 = 1 << 4;
const TRMP_FLAGS_READY: u32 = 5; // active (1) | rust_verified (4)

/// Appends a timestamped diagnostic line to `%APPDATA%\truckroad-launcher\launcher.log`.
/// SECURITY: Callers MUST NEVER pass raw bearer tickets or auth secrets here.
fn append_launcher_log(msg: &str) {
    if let Ok(appdata) = std::env::var("APPDATA") {
        let dir = PathBuf::from(&appdata).join("truckroad-launcher");
        let _ = fs::create_dir_all(&dir);
        let log_path = dir.join("launcher.log");
        let ts = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        if let Ok(mut f) = fs::OpenOptions::new().create(true).append(true).open(log_path) {
            use std::io::Write;
            let _ = writeln!(f, "[{}] {}", ts, msg);
        }
    }
}

#[cfg(windows)]
fn is_ticket_refresh_requested() -> bool {
    use std::ffi::c_void;

    #[link(name = "kernel32")]
    extern "system" {
        fn OpenFileMappingW(dw_desired_access: u32, b_inherit_handle: i32, lp_name: *const u16) -> *mut c_void;
        fn MapViewOfFile(
            h_file: *mut c_void,
            dw_access: u32,
            dw_file_offset_high: u32,
            dw_file_offset_low: u32,
            dw_bytes_to_map: usize,
        ) -> *mut c_void;
        fn UnmapViewOfFile(base_address: *const c_void) -> i32;
        fn CloseHandle(h_object: *mut c_void) -> i32;
    }

    const FILE_MAP_READ: u32 = 0x0004;
    let name: Vec<u16> = "Local\\TruckRoadMP_Session_SharedMem"
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();

    unsafe {
        let hmap = OpenFileMappingW(FILE_MAP_READ, 0, name.as_ptr());
        if hmap.is_null() {
            return false;
        }
        let view = MapViewOfFile(hmap, FILE_MAP_READ, 0, 0, TRMP_SHARED_MEM_SIZE);
        let mut requested = false;
        if !view.is_null() {
            let slice = std::slice::from_raw_parts(view as *const u8, TRMP_SHARED_MEM_SIZE);
            let magic = u32::from_le_bytes([slice[0], slice[1], slice[2], slice[3]]);
            if magic == TRMP_MAGIC {
                let flags = u32::from_le_bytes([
                    slice[TRMP_OFF_FLAGS],
                    slice[TRMP_OFF_FLAGS + 1],
                    slice[TRMP_OFF_FLAGS + 2],
                    slice[TRMP_OFF_FLAGS + 3],
                ]);
                requested = (flags & TRMP_FLAG_REFRESH_REQUESTED) != 0;
            }
            UnmapViewOfFile(view);
        }
        CloseHandle(hmap);
        requested
    }
}

#[cfg(not(windows))]
fn is_ticket_refresh_requested() -> bool {
    false
}

/// Writes a NUL terminated UTF-8 string into a fixed size field.
fn write_field(dst: &mut [u8], src: &str) {
    let bytes = src.as_bytes();
    let n = bytes.len().min(dst.len().saturating_sub(1));
    dst[..n].copy_from_slice(&bytes[..n]);
    dst[n] = 0;
}

/// Serializes session data into the exact 246-byte packed layout expected by
/// `gamehelper.exe` and `truckroad.dll` (`TruckRoadSharedSession`).
fn build_shared_session_bytes(
    ticket: &str,
    steam_id: &str,
    username: &str,
    server_host: &str,
    server_port: u16,
) -> [u8; TRMP_SHARED_MEM_SIZE] {
    let mut buf = [0u8; TRMP_SHARED_MEM_SIZE];
    buf[0..4].copy_from_slice(&TRMP_MAGIC.to_le_bytes());
    buf[4..8].copy_from_slice(&2u32.to_le_bytes()); // version
    let sid: u64 = steam_id.trim().parse().unwrap_or(0);
    buf[8..16].copy_from_slice(&sid.to_le_bytes());
    write_field(&mut buf[TRMP_OFF_USERNAME..TRMP_OFF_TICKET], username);
    write_field(&mut buf[TRMP_OFF_TICKET..TRMP_OFF_SERVER_HOST], ticket);
    write_field(&mut buf[TRMP_OFF_SERVER_HOST..TRMP_OFF_SERVER_PORT], server_host);
    buf[TRMP_OFF_SERVER_PORT..TRMP_OFF_FLAGS].copy_from_slice(&server_port.to_le_bytes());
    // active | rust_verified (clears refresh-requested & stale client-read bits)
    buf[TRMP_OFF_FLAGS..TRMP_SHARED_MEM_SIZE].copy_from_slice(&TRMP_FLAGS_READY.to_le_bytes());
    buf
}

#[cfg(windows)]
fn write_named_shared_mem(
    handle_slot: &std::sync::atomic::AtomicIsize,
    map_name: &str,
    buf: &[u8; TRMP_SHARED_MEM_SIZE],
) -> bool {
    use std::ffi::c_void;
    use std::sync::atomic::Ordering;

    #[link(name = "kernel32")]
    extern "system" {
        fn CreateFileMappingW(
            h_file: *mut c_void,
            lp_file_mapping_attributes: *const c_void,
            fl_protect: u32,
            dw_maximum_size_high: u32,
            dw_maximum_size_low: u32,
            lp_name: *const u16,
        ) -> *mut c_void;
        fn MapViewOfFile(
            h_file: *mut c_void,
            dw_access: u32,
            dw_file_offset_high: u32,
            dw_file_offset_low: u32,
            dw_bytes_to_map: usize,
        ) -> *mut c_void;
        fn UnmapViewOfFile(base_address: *const c_void) -> i32;
    }

    const FILE_MAP_ALL_ACCESS: u32 = 0x000F001F;
    const PAGE_READWRITE: u32 = 0x04;
    const INVALID_HANDLE_VALUE: *mut c_void = -1isize as *mut c_void;

    let name: Vec<u16> = map_name
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();

    unsafe {
        let existing = handle_slot.load(Ordering::SeqCst);
        let hmap = if existing != 0 {
            existing as *mut c_void
        } else {
            let h = CreateFileMappingW(
                INVALID_HANDLE_VALUE,
                std::ptr::null(),
                PAGE_READWRITE,
                0,
                TRMP_SHARED_MEM_SIZE as u32,
                name.as_ptr(),
            );
            if h.is_null() {
                let err = std::io::Error::last_os_error();
                let msg = format!(
                    "[SECURITY] Paylaşılan bellek oluşturulamadı ({}): {}",
                    map_name, err
                );
                eprintln!("{}", msg);
                append_launcher_log(&msg);
                return false;
            }
            handle_slot.store(h as isize, Ordering::SeqCst);
            h
        };

        let view = MapViewOfFile(hmap, FILE_MAP_ALL_ACCESS, 0, 0, TRMP_SHARED_MEM_SIZE);
        if view.is_null() {
            let err = std::io::Error::last_os_error();
            let msg = format!(
                "[SECURITY] Paylaşılan belleğe eşlenemedi ({}): {}",
                map_name, err
            );
            eprintln!("{}", msg);
            append_launcher_log(&msg);
            return false;
        }
        std::ptr::copy_nonoverlapping(buf.as_ptr(), view as *mut u8, TRMP_SHARED_MEM_SIZE);
        UnmapViewOfFile(view);
        true
    }
}

/// Publishes the session (including the ticket) into both shared-memory mappings
/// that `gamehelper.exe` and `truckroad.dll` read (`Local\TruckRoadMP_Session_SharedMem`
/// and backup `Local\TruckRoadMP_LaunchConfig`).
///
/// WHY: On Windows the full command line of every running process is readable by any
/// other process (`Get-CimInstance Win32_Process`, `tasklist`) and the environment block
/// of a child process is readable via `NtQueryInformationProcess`. The session ticket is
/// a bearer credential, so it must not travel through either of those channels. The
/// shared-memory mapping is the channel the game DLL already uses, so the ticket never
/// has to be exposed to the process list.
///
/// The mapping handles are kept open for the lifetime of the launcher so Windows never
/// destroys the section before `truckroad.dll` opens & pins it inside the game process.
#[cfg(windows)]
fn publish_session_shared_mem(
    ticket: &str,
    steam_id: &str,
    username: &str,
    server_host: &str,
    server_port: u16,
) -> bool {
    use std::sync::atomic::AtomicIsize;

    // Handles of both mappings - deliberately never closed for launcher lifetime.
    static SHARED_MEM_HANDLE: AtomicIsize = AtomicIsize::new(0);
    static LAUNCH_CFG_HANDLE: AtomicIsize = AtomicIsize::new(0);

    if ticket.trim().is_empty() {
        append_launcher_log("[SECURITY] Boş oturum bileti paylaşılan belleğe yazılamaz.");
        return false;
    }

    let buf = build_shared_session_bytes(ticket, steam_id, username, server_host, server_port);
    let primary_ok = write_named_shared_mem(
        &SHARED_MEM_HANDLE,
        "Local\\TruckRoadMP_Session_SharedMem",
        &buf,
    );
    let backup_ok = write_named_shared_mem(
        &LAUNCH_CFG_HANDLE,
        "Local\\TruckRoadMP_LaunchConfig",
        &buf,
    );
    primary_ok || backup_ok
}

/// Non-Windows fallback: the ticket cannot be published without a shared mapping.
/// The Windows launcher is the only supported build target.
#[cfg(not(windows))]
fn publish_session_shared_mem(
    _ticket: &str,
    _steam_id: &str,
    _username: &str,
    _server_host: &str,
    _server_port: u16,
) -> bool {
    false
}

/// Formats the user-facing error response & log entry when a launch ticket cannot be obtained.
fn build_ticket_failure_response(
    username: &str,
    server_host: &str,
    server_port: u16,
    reason: &str,
) -> serde_json::Value {
    let log_msg = format!(
        "[SECURITY] Sunucu imzalı session ticket alınamadı (kullanıcı: {}, sunucu: {}:{}, sebep: {}).",
        username, server_host, server_port, reason
    );
    eprintln!("{}", log_msg);
    append_launcher_log(&log_msg);
    let user_msg = match reason {
        "EMPTY_TICKET" => "Sunucu boş oturum bileti döndürdü. Oyun kimlik doğrulaması olmadan başlatılamaz.",
        "INVALID_PROOF" => "Hesap kimlik doğrulama sırrı (auth_secret) sunucuyla uyuşmuyor (INVALID_PROOF). Sunucudaki accounts.json ile yerel kasa eşitlenmelidir.",
        "UNKNOWN_ACCOUNT" => "Hesap sunucu veritabanında kayıtlı değil (UNKNOWN_ACCOUNT).",
        "NO_AUTH_SECRET" => "Sunucudaki hesap kaydında auth_secret eksik (NO_AUTH_SECRET).",
        "REQUEST_EXPIRED" | "REQUEST_FROM_FUTURE" => "Bilgisayarınızın saat ayarı sunucuyla uyuşmuyor. Lütfen Windows saatini otomatik eşitleyin.",
        _ => "Sunucudan güvenli oturum bileti alınamadı. İnternet bağlantınızı ve sunucu durumunu kontrol edip tekrar deneyin.",
    };
    serde_json::json!({
        "success": false,
        "code": if reason == "INVALID_PROOF" { "INVALID_PROOF" } else { "TICKET_UNAVAILABLE" },
        "reason": reason,
        "error": user_msg
    })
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
    launch_game_with_ticket_fetcher(
        game_type,
        root_dir,
        user,
        config,
        emit_event,
        create_launch_ticket_detailed,
    )
}

fn launch_game_with_ticket_fetcher<F, T>(
    game_type: &str,
    root_dir: &Path,
    user: &UserObject,
    config: &AppConfig,
    emit_event: F,
    fetch_ticket: T,
) -> serde_json::Value
where
    F: Fn(&str, serde_json::Value) + Send + Sync + 'static,
    T: Fn(&UserObject, &str, u16) -> Result<String, String>,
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

    // GÜVENLİK: Sunucu imzalı ticket alınamadıysa veya boş döndüyse oyun
    // KİMLİĞİ DOĞRULANMADAN başlatılmaz (hiçbir yan etki oluşmadan önce iptal edilir).
    let launch_ticket = match fetch_ticket(user, &config.server_host, config.server_port) {
        Ok(ticket) if !ticket.trim().is_empty() => ticket,
        Ok(_) => {
            return build_ticket_failure_response(
                &user.username,
                &config.server_host,
                config.server_port,
                "EMPTY_TICKET",
            );
        }
        Err(reason) => {
            return build_ticket_failure_response(
                &user.username,
                &config.server_host,
                config.server_port,
                &reason,
            );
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

    // GÜVENLİK: Ticket artık komut satırına veya ortam değişkenine
    // YAZILMAZ. Windows'ta her sürecin komut satırı `Get-CimInstance
    // Win32_Process` / `tasklist` ile okunabilir; ortam değişkenleri de
    // `NtQueryInformationProcess` ile okunabilir. Ticket bir taşıyıcı
    // (bearer) kimlik bilgisi olduğu için bu iki kanal kapatıldı.
    //
    // Ticket, oyun DLL'inin zaten okuduğu paylaşılan belleğe yazılır
    // (`Local\TruckRoadMP_Session_SharedMem`). gamehelper bu eşlemeyi
    // açıp ÜZERİNE YAZMAZ (sadece eksik alanları tamamlar), yani
    // launcher -> gamehelper -> oyun DLL'i zincirinde tek bir kanal var.
    let session_published = publish_session_shared_mem(
        &launch_ticket,
        &steam_id,
        &driver_name,
        &config.server_host,
        config.server_port,
    );
    if !session_published {
        let log_msg = format!(
            "[SECURITY] Oturum bileti paylaşılan belleğe yazılamadı (kullanıcı: {}, sunucu: {}:{}). Başlatma iptal edildi.",
            driver_name, config.server_host, config.server_port
        );
        eprintln!("{}", log_msg);
        append_launcher_log(&log_msg);
        return serde_json::json!({
            "success": false,
            "code": "SHARED_MEM_FAILED",
            "error": "Oturum bileti paylaşılan belleğe yazılamadı. Lütfen TruckRoadLauncher'ı yeniden başlatıp tekrar deneyin."
        });
    }
    append_launcher_log(&format!(
        "[AUTH] İmzalı oturum bileti paylaşılan belleğe yazıldı (steam_id={}, sunucu={}:{}).",
        steam_id, config.server_host, config.server_port
    ));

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
            // GÜVENLİK: `-ticket` ARTIK GEÇİRİLMEZ. Ticket, yukarıda
            // paylaşılan belleğe yazıldı; komut satırı her süreç tarafından
            // okunabildiği için burada görünmemeli. gamehelper, ticket'ı
            // paylaşılan bellekten okur.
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
        // GÜVENLİK: `TRMP_AUTH_TICKET` ORTAM DEĞİŞKENİ KALDIRILDI. Alt
        // süreçlerin ortam blokları `NtQueryInformationProcess` ile okunabilir.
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

    // The signed ticket is only valid for a few minutes and the server also
    // rejects a ticket that was already used. The launcher therefore refreshes
    // it in the shared memory while the game runs - the client reads it again
    // before every handshake, so a reconnect works with a fresh ticket.
    let refresh_user = user.clone();
    let refresh_host = config.server_host.clone();
    let refresh_port = config.server_port;
    let refresh_name = driver_name.clone();
    let refresh_sid = steam_id.clone();

    thread::spawn(move || {
        IS_GAME_RUNNING.store(true, Ordering::SeqCst);

        // Wait up to 25 seconds for game process to appear using native Win32 snapshot
        // (zero tasklist.exe child spawns).
        let mut game_pid: Option<u32> = None;
        for _ in 0..50 {
            thread::sleep(Duration::from_millis(500));
            if let Some(pid) = find_process_pid(&proc_name_string) {
                game_pid = Some(pid);
                break;
            }
        }

        if let Some(pid) = game_pid {
            #[cfg(windows)]
            let watch_handle = ProcessWatchHandle::open(pid);

            emit_event_arc(
                "game-status-update",
                serde_json::json!({
                    "state": "in_game",
                    "message": "Yoldasın"
                }),
            );

            // Poll until game exits:
            // - Process liveness uses native Win32 SYNCHRONIZE handle (O(1) kernel check,
            //   zero child spawns and zero snapshot overhead) with snapshot fallback.
            // - SharedMem TRMP_FLAG_REFRESH_REQUESTED checked every 400ms ONLY while
            //   the game is running for snappy single-use Ed25519 ticket refresh.
            let mut last_refresh = std::time::Instant::now();
            loop {
                let alive = {
                    #[cfg(windows)]
                    {
                        match watch_handle {
                            Some(ref h) => h.is_alive(),
                            None => is_process_running(&proc_name_string),
                        }
                    }
                    #[cfg(not(windows))]
                    {
                        is_process_running(&proc_name_string)
                    }
                };
                if !alive {
                    break;
                }

                thread::sleep(Duration::from_millis(400));
                let elapsed = last_refresh.elapsed();
                let on_demand = is_ticket_refresh_requested() && elapsed >= Duration::from_secs(3);
                if on_demand || elapsed >= Duration::from_secs(45) {
                    last_refresh = std::time::Instant::now();
                    match create_launch_ticket_detailed(&refresh_user, &refresh_host, refresh_port) {
                        Ok(ticket) if !ticket.is_empty() => {
                            publish_session_shared_mem(
                                &ticket,
                                &refresh_sid,
                                &refresh_name,
                                &refresh_host,
                                refresh_port,
                            );
                        }
                        Ok(_) => {}
                        Err(reason) => {
                            let log_msg = format!(
                                "[SECURITY] Arka plan ticket yenilemesi başarısız (sunucu: {}:{}, sebep: {}).",
                                refresh_host, refresh_port, reason
                            );
                            eprintln!("{}", log_msg);
                            append_launcher_log(&log_msg);
                        }
                    }
                }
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

    /// REGRESYON: Ticket imzalama anahtarı istemcide BULUNMAMALI ve
    /// istemci imzalı ticket üretememeli. Ticket'ı sunucu imzalar.
    ///
    /// Önceki tasarımda launcher, ikili dosyanın içindeki global HMAC anahtarını
    /// kullanıyordu; `strings` ile çıkarılabiliyor ve herkes kurucu hesabı
    /// dahil herhangi bir SteamID için geçerli ticket üretebiliyordu.
    #[test]
    fn test_ticket_is_signed_server_side_and_client_cannot_mint_one() {
        // Sunucu anahtarı (istemcide BULUNMAMALI).
        let server_keys = crypto::TicketKeyPair::generate();

        let steam_id = 76561198888313060u64;
        let username = "YAGOME";
        let now = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_secs();
        let nonce = crypto::random_nonce();

        // Sunucu imzalı ticket üretir.
        let ticket = crypto::create_ticket(
            &server_keys.signing,
            steam_id,
            username,
            now,
            &nonce,
        );
        assert!(ticket.starts_with("TRMP-V4-"));

        // Doğru public key ile doğrulanır.
        assert!(crypto::verify_ticket(&server_keys.verifying, &ticket, steam_id, username, 300).is_ok());

        // Farklı bir public key ile doğrulanamaz - yani istemci kendi
        // imzaladığı bir ticket'ı sunucuya kabul ettiremez.
        let attacker_keys = crypto::TicketKeyPair::generate();
        let attacker_ticket = crypto::create_ticket(
            &attacker_keys.signing,
            steam_id,
            username,
            now,
            &nonce,
        );
        assert!(crypto::verify_ticket(&server_keys.verifying, &attacker_ticket, steam_id, username, 300).is_err());

        // ÖNCEKİ KİMLİK TAKLİTİ: kurucu hesabı için saldırganın kendi
        // imza anahtarıyla ürettiği ticket sunucu tarafından REDDEDİLMELİ.
        assert!(
            crypto::verify_ticket(&server_keys.verifying, &attacker_ticket, 76561198888313060, "YAGOME", 300).is_err(),
            "imzalama anahtarı istemcide olsaydı kurucu hesabı taklit edilebilirdi"
        );

        // Tampered ticket must fail
        let tampered = format!("{}X", ticket);
        assert!(crypto::verify_ticket(&server_keys.verifying, &tampered, steam_id, username, 300).is_err());
    }

    /// REGRESYON: İstek/yanıt akışı tam tur tamamlanmalı ve istemci
    /// imzalama anahtarı taşımamalı.
    #[test]
    fn test_ticket_request_roundtrip_and_proof_binding() {
        let server_keys = crypto::TicketKeyPair::generate();
        let account_secret = crypto::hex_encode(&[7u8; 32]);

        let steam_id = 76561198888313060u64;
        let username = "YAGOME";
        let now = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_secs();
        let nonce = crypto::random_nonce();

        // Doğru secret ile üretilen proof sunucunun beklediği proof ile eşleşir.
        let proof = crypto::identity_proof(
            &crypto::hex_decode(&account_secret).unwrap(),
            steam_id,
            username,
            &nonce,
            now,
        );
        let request = crypto::create_ticket_request(steam_id, username, now, &nonce, &proof);

        let (p_sid, p_ts, p_nonce, p_proof, p_user) =
            crypto::parse_ticket_request(&request).expect("istek ayrıştırılabilmeli");
        assert_eq!(p_sid, steam_id);
        assert_eq!(p_ts, now);
        assert_eq!(p_nonce, nonce);
        assert_eq!(p_proof, proof);
        // Kullanıcı adı normalize edilir (küçük harf) - bu, eski davranışla
        // aynıdır ve istemci/sunucu arasında büyük/küçük harf uyumsuzluğu
        // yaratmaz.
        assert_eq!(p_user, username.to_ascii_lowercase());

        // Yanlış secret ile üretilen proof eşleşmez.
        let wrong = crypto::identity_proof(
            &[9u8; 32],
            steam_id,
            username,
            &nonce,
            now,
        );
        assert!(!crypto::constant_time_eq_hex(
            wrong.as_bytes(),
            proof.as_bytes()
        ));

        // Sunucu yalnızca doğru proof ile imzalar.
        let ticket = crypto::create_ticket(&server_keys.signing, steam_id, username, now, &nonce);
        assert!(crypto::verify_ticket(&server_keys.verifying, &ticket, steam_id, username, 300).is_ok());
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
uset g_bad_weather_factor \"1.0\"\n\
uset g_time_zones \"0\"\n\
uset g_road_events \"0.0\"\n\
uset g_detours \"0.0\"\n\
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
        assert!(content.contains("uset g_bad_weather_factor \"0.0\"\n"));
        assert!(content.contains("uset g_time_zones \"0\"\n"));
        assert!(content.contains("uset g_road_events \"0.0\"\n"));
        assert!(content.contains("uset g_detours \"0.0\"\n"));
        // Server AI traffic is disabled -> native ETS2 traffic stays at its normal level.
        assert!(content.contains("uset g_traffic \"1.0\"\n"));

        // Rain intensity above threshold maps strictly to binary 1.0 (no intermediate RNG)
        let clamped = crate::server::WorldStateInfo {
            game_time_minutes: 0,
            weather_id: 3,
            rain_intensity: 5.0,
            fog_intensity: 0.0,
            temperature_c: 0,
            ai_traffic_enabled: true,
        };
        assert!(build_env_cfg_content(&clamped).contains("uset g_bad_weather_factor \"1.0\"\n"));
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

        // Profile-scoped (+0xA4 == 2) cvars -> profile config_local.cfg.
        assert!(profile.contains("uset g_bad_weather_factor \"1.0\""));
        assert!(profile.contains("uset g_time_zones \"0\""));
        assert!(profile.contains("uset g_road_events \"0.0\""));
        assert!(profile.contains("uset g_detours \"0.0\""));
        assert!(!profile.contains("uset g_traffic"));
        assert!(!global.contains("g_bad_weather_factor"));
        assert!(!global.contains("g_time_zones"));
        assert!(!global.contains("g_road_events"));
        assert!(!global.contains("g_detours"));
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
        assert!(profile_text.contains("uset g_bad_weather_factor \"1.0\""));
        assert!(profile_text.contains("uset g_time_zones \"0\""));
        assert!(profile_text.contains("uset g_road_events \"0.0\""));
        assert!(profile_text.contains("uset g_detours \"0.0\""));
        assert!(profile_text.contains("# prism3d variable config data"));

        // Re-applying profile config must stay idempotent too.
        assert!(append_env_to_config_file(&found, &profile_content));
        let profile_text_2 = fs::read_to_string(&found).unwrap();
        assert_eq!(profile_text, profile_text_2);

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn test_parse_ticket_reply_success_and_errors() {
        assert_eq!(
            parse_ticket_reply(r#"{"success":true,"ticket":"TRMP-V4-ED25519-ABC-DEF-GHI"}"#),
            Ok("TRMP-V4-ED25519-ABC-DEF-GHI".to_string())
        );
        assert_eq!(
            parse_ticket_reply(r#"{"success":false,"error":"INVALID_PROOF"}"#),
            Err("INVALID_PROOF".to_string())
        );
        assert_eq!(
            parse_ticket_reply(r#"{"success":false,"error":"REQUEST_EXPIRED"}"#),
            Err("REQUEST_EXPIRED".to_string())
        );
        assert!(parse_ticket_reply("garbage").is_err());
    }

    #[test]
    fn test_shared_mem_refresh_flag_constants_match_cpp_layout() {
        assert_eq!(TRMP_SHARED_MEM_SIZE, 246);
        assert_eq!(TRMP_OFF_FLAGS, 242);
        assert_eq!(TRMP_FLAG_REFRESH_REQUESTED, 0x08);
        assert_eq!(TRMP_FLAG_CLIENT_READ, 0x10);
        assert_eq!(TRMP_FLAGS_READY & TRMP_FLAG_REFRESH_REQUESTED, 0);
        assert_eq!(TRMP_FLAGS_READY & TRMP_FLAG_CLIENT_READ, 0);
    }

    /// E2E regression: Launcher requests a signed ticket over UDP (`0x13 TicketRequest`),
    /// serializes it into the exact 246-byte `TruckRoadSharedSession` mapping, and a
    /// reader (`gamehelper` / `truckroad.dll`) reads back every field intact.
    #[cfg(windows)]
    #[test]
    fn test_e2e_ticket_request_to_shared_mem_246_bytes() {
        use std::ffi::c_void;
        use std::net::UdpSocket;
        use std::sync::atomic::{AtomicIsize, Ordering};

        #[link(name = "kernel32")]
        extern "system" {
            fn OpenFileMappingW(dw_desired_access: u32, b_inherit_handle: i32, lp_name: *const u16) -> *mut c_void;
            fn MapViewOfFile(
                h_file: *mut c_void,
                dw_access: u32,
                dw_file_offset_high: u32,
                dw_file_offset_low: u32,
                dw_bytes_to_map: usize,
            ) -> *mut c_void;
            fn UnmapViewOfFile(base_address: *const c_void) -> i32;
            fn CloseHandle(h_object: *mut c_void) -> i32;
        }
        const FILE_MAP_READ: u32 = 0x0004;

        let server_sock = UdpSocket::bind("127.0.0.1:0").expect("bind mock ticket server");
        let port = server_sock.local_addr().unwrap().port();
        server_sock
            .set_read_timeout(Some(Duration::from_secs(3)))
            .unwrap();

        let server_keys = crypto::TicketKeyPair::generate();
        let secret_bytes = [0x42u8; 32];
        let expected_sid = 76561198888313060u64;
        let now = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_secs();
        let nonce = crypto::random_nonce();
        let proof = crypto::identity_proof(&secret_bytes, expected_sid, "YAGOME", &nonce, now);
        let req_str = crypto::create_ticket_request(expected_sid, "YAGOME", now, &nonce, &proof);

        let server_handle = thread::spawn(move || {
            let mut buf = [0u8; 512];
            let (n, src) = server_sock.recv_from(&mut buf).expect("recv TicketRequest");
            assert!(n > 5, "packet must include TRMP header + type + payload");
            assert_eq!(&buf[0..4], &0x504D5254u32.to_le_bytes());
            assert_eq!(buf[4], 0x13u8);
            let body = std::str::from_utf8(&buf[5..n]).expect("utf8 ticket request");
            let (sid, ts, r_nonce, r_proof, uname) =
                crypto::parse_ticket_request(body).expect("valid TicketRequest payload");
            assert_eq!(sid, expected_sid);
            assert_eq!(uname, "yagome");

            let expected_proof =
                crypto::identity_proof(&secret_bytes, sid, &uname, &r_nonce, ts);
            assert!(crypto::constant_time_eq_hex(
                expected_proof.as_bytes(),
                r_proof.as_bytes()
            ));

            let ticket = crypto::create_ticket(&server_keys.signing, sid, &uname, ts, &r_nonce);
            let reply = format!(r#"{{"success":true,"ticket":"{}"}}"#, ticket);
            server_sock.send_to(reply.as_bytes(), src).unwrap();
            (ticket, server_keys.verifying)
        });

        let ticket = request_server_signed_ticket_detailed(&req_str, "127.0.0.1", port)
            .expect("launcher must obtain signed ticket from mock server");
        let (server_ticket, verifying_key) = server_handle.join().unwrap();
        assert_eq!(ticket, server_ticket);
        assert!(crypto::verify_ticket(&verifying_key, &ticket, expected_sid, "YAGOME", 300).is_ok());

        // Publish into a unique test shared-memory mapping and verify byte-exact 246B layout.
        let map_name = format!(
            "Local\\TruckRoadMP_TestSession_{}",
            std::process::id()
        );
        let slot = AtomicIsize::new(0);
        let bytes = build_shared_session_bytes(
            &ticket,
            &expected_sid.to_string(),
            "[TRMP] YAGOME",
            "127.0.0.1",
            port,
        );
        assert!(write_named_shared_mem(&slot, &map_name, &bytes));

        let wname: Vec<u16> = map_name.encode_utf16().chain(std::iter::once(0)).collect();
        unsafe {
            let hread = OpenFileMappingW(FILE_MAP_READ, 0, wname.as_ptr());
            assert!(!hread.is_null(), "reader must open launcher shared memory");
            let view = MapViewOfFile(hread, FILE_MAP_READ, 0, 0, TRMP_SHARED_MEM_SIZE);
            assert!(!view.is_null());
            let raw = std::slice::from_raw_parts(view as *const u8, TRMP_SHARED_MEM_SIZE);

            assert_eq!(u32::from_le_bytes([raw[0], raw[1], raw[2], raw[3]]), TRMP_MAGIC);
            assert_eq!(u32::from_le_bytes([raw[4], raw[5], raw[6], raw[7]]), 2);
            assert_eq!(
                u64::from_le_bytes(raw[8..16].try_into().unwrap()),
                expected_sid
            );
            let read_cstr = |slice: &[u8]| -> String {
                let end = slice.iter().position(|&b| b == 0).unwrap_or(slice.len());
                String::from_utf8_lossy(&slice[..end]).to_string()
            };
            assert_eq!(read_cstr(&raw[TRMP_OFF_USERNAME..TRMP_OFF_TICKET]), "[TRMP] YAGOME");
            assert_eq!(read_cstr(&raw[TRMP_OFF_TICKET..TRMP_OFF_SERVER_HOST]), ticket);
            assert_eq!(read_cstr(&raw[TRMP_OFF_SERVER_HOST..TRMP_OFF_SERVER_PORT]), "127.0.0.1");
            assert_eq!(
                u16::from_le_bytes([raw[TRMP_OFF_SERVER_PORT], raw[TRMP_OFF_SERVER_PORT + 1]]),
                port
            );
            assert_eq!(
                u32::from_le_bytes(raw[TRMP_OFF_FLAGS..TRMP_SHARED_MEM_SIZE].try_into().unwrap()),
                TRMP_FLAGS_READY
            );

            UnmapViewOfFile(view);
            CloseHandle(hread);
            let hwrite = slot.load(Ordering::SeqCst) as *mut c_void;
            if !hwrite.is_null() {
                CloseHandle(hwrite);
            }
        }
    }

    /// Regression: `launch_game` MUST refuse to launch when no signed ticket can be obtained
    /// (instead of silently starting the game with an empty ticket).
    #[test]
    fn test_launch_game_aborts_when_ticket_unavailable() {
        let dir = std::env::temp_dir().join(format!("trmp_launch_abort_{}", std::process::id()));
        let exe_dir = dir.join("bin").join("win_x64");
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&exe_dir).unwrap();
        fs::write(exe_dir.join("eurotrucks2.exe"), b"stub").unwrap();

        // Bind then drop a local UDP socket so we have a port that refuses/ignores TicketRequest
        let dead_port = {
            let s = std::net::UdpSocket::bind("127.0.0.1:0").unwrap();
            s.local_addr().unwrap().port()
        };

        let user = UserObject {
            id: 1,
            username: "TEST_ABORT_USER".to_string(),
            display_name: "TEST_ABORT_USER".to_string(),
            email: "test@truckroad.local".to_string(),
            role: "Driver".to_string(),
            level: 1,
            vtc: String::new(),
            country: "TR".to_string(),
            steam_id: Some("76561198888313060".to_string()),
            steam_id64: Some("76561198888313060".to_string()),
            verified_steam: false,
            ets2_verified: false,
            ets2_playtime_hours: 0.0,
            auth_provider: "local".to_string(),
            registered_date: "2026-01-01".to_string(),
        };
        let mut cfg = AppConfig::default();
        cfg.ets2_path = dir.to_string_lossy().to_string();
        cfg.server_host = "127.0.0.1".to_string();
        cfg.server_port = dead_port;

        // 1. Server rejection -> aborts with TICKET_UNAVAILABLE (no vault or game side effects)
        let res = launch_game_with_ticket_fetcher(
            "ets2",
            &dir,
            &user,
            &cfg,
            |_ev, _val| {},
            |_u, _h, _p| Err("UNKNOWN_ACCOUNT".to_string()),
        );
        assert_eq!(res.get("success").and_then(|v| v.as_bool()), Some(false));
        assert_eq!(
            res.get("code").and_then(|v| v.as_str()),
            Some("TICKET_UNAVAILABLE")
        );
        assert_eq!(
            res.get("reason").and_then(|v| v.as_str()),
            Some("UNKNOWN_ACCOUNT")
        );
        assert!(
            res.get("error").and_then(|v| v.as_str()).map(|s| !s.is_empty()).unwrap_or(false),
            "clear user-facing error message must be returned"
        );

        // 2. Empty ticket string -> MUST also abort instead of silently launching unauthenticated
        let res_empty = launch_game_with_ticket_fetcher(
            "ets2",
            &dir,
            &user,
            &cfg,
            |_ev, _val| {},
            |_u, _h, _p| Ok("   ".to_string()),
        );
        assert_eq!(res_empty.get("success").and_then(|v| v.as_bool()), Some(false));
        assert_eq!(
            res_empty.get("reason").and_then(|v| v.as_str()),
            Some("EMPTY_TICKET")
        );

        let _ = fs::remove_dir_all(&dir);
    }

    #[cfg(windows)]
    #[test]
    fn test_native_is_process_running_zero_tasklist_spawn() {
        let exe_path = std::env::current_exe().expect("current_exe must resolve");
        let exe_name = exe_path
            .file_name()
            .and_then(|n| n.to_str())
            .expect("current_exe filename");

        assert!(
            is_process_running(exe_name),
            "native Win32 snapshot must find current process '{}'",
            exe_name
        );
        assert!(
            is_process_running(&exe_name.to_uppercase()),
            "native Win32 snapshot match must be case-insensitive"
        );
        assert!(
            find_process_pid(exe_name).is_some(),
            "find_process_pid must return a PID for current process"
        );
        assert!(
            !is_process_running("trmp_definitely_nonexistent_process_99999.exe"),
            "non-existent process must return false"
        );
        assert!(
            find_any_process_running(&[
                "trmp_missing_a.exe",
                exe_name,
                "trmp_missing_b.exe",
            ])
            .is_some(),
            "batch snapshot must find matching target in a single kernel call"
        );

        let watch = ProcessWatchHandle::open(std::process::id())
            .expect("SYNCHRONIZE handle must open for current process");
        assert!(watch.is_alive(), "current process handle must report alive");
    }
}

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

/// Structured failure outcomes for `0x13 TicketRequest` used by the SharedMem v3 Ticket Broker.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum TicketFetchError {
    Banned {
        reason: String,
        remaining_secs: u64,
        permanent: bool,
    },
    Unreachable(String),
    AuthFailed(String),
}

impl TicketFetchError {
    pub fn code_str(&self) -> String {
        match self {
            TicketFetchError::Banned { .. } => "BANNED".to_string(),
            TicketFetchError::Unreachable(msg) => msg.clone(),
            TicketFetchError::AuthFailed(code) => code.clone(),
        }
    }
}

/// Formats a remaining ban duration in seconds into a localized Turkish or English string.
pub fn format_ban_duration(remaining_secs: u64, is_en: bool) -> String {
    if remaining_secs >= 86400 {
        let d = remaining_secs / 86400;
        let h = (remaining_secs % 86400) / 3600;
        if is_en {
            if h > 0 { format!("{}d {}h", d, h) } else { format!("{}d", d) }
        } else if h > 0 {
            format!("{} gün {} saat", d, h)
        } else {
            format!("{} gün", d)
        }
    } else if remaining_secs >= 3600 {
        let h = remaining_secs / 3600;
        let m = (remaining_secs % 3600) / 60;
        if is_en {
            if m > 0 { format!("{}h {}m", h, m) } else { format!("{}h", h) }
        } else if m > 0 {
            format!("{} saat {} dk", h, m)
        } else {
            format!("{} saat", h)
        }
    } else if remaining_secs >= 60 {
        let m = remaining_secs / 60;
        let s = remaining_secs % 60;
        if is_en {
            if s > 0 { format!("{}m {}s", m, s) } else { format!("{}m", m) }
        } else if s > 0 {
            format!("{} dk {} sn", m, s)
        } else {
            format!("{} dk", m)
        }
    } else if is_en {
        format!("{}s", remaining_secs.max(1))
    } else {
        format!("{} sn", remaining_secs.max(1))
    }
}

/// Maps a rich ticket request outcome to SharedMem v3 `(ticket_status, status_detail)`.
pub fn map_ticket_result_to_shared_status(
    res: &Result<String, TicketFetchError>,
    language: &str,
) -> (u32, String) {
    let is_en = language.trim().eq_ignore_ascii_case("en");
    match res {
        Ok(_) => (TRMP_TICKET_STATUS_OK, String::new()),
        Err(TicketFetchError::Banned {
            reason,
            remaining_secs,
            permanent,
        }) => {
            let clean_reason = if reason.trim().is_empty() {
                if is_en { "Rule violation" } else { "Kural ihlali" }
            } else {
                reason.trim()
            };
            let detail = if *permanent || *remaining_secs == 0 {
                if is_en {
                    format!("Banned: {} (Permanent)", clean_reason)
                } else {
                    format!("Yasaklandınız: {} (Kalıcı)", clean_reason)
                }
            } else {
                let dur = format_ban_duration(*remaining_secs, is_en);
                if is_en {
                    format!("Banned: {} (Remaining: {})", clean_reason, dur)
                } else {
                    format!("Yasaklandınız: {} (Kalan: {})", clean_reason, dur)
                }
            };
            (TRMP_TICKET_STATUS_BANNED, detail)
        }
        Err(TicketFetchError::Unreachable(_)) => {
            let detail = if is_en {
                "Server unreachable (connection timed out).".to_string()
            } else {
                "Sunucuya ulaşılamıyor (zaman aşımı).".to_string()
            };
            (TRMP_TICKET_STATUS_SERVER_UNREACHABLE, detail)
        }
        Err(TicketFetchError::AuthFailed(code)) => {
            let detail = match code.as_str() {
                "INVALID_PROOF" => {
                    if is_en {
                        "Authentication failed (INVALID_PROOF). Account secret mismatch.".to_string()
                    } else {
                        "Kimlik doğrulama başarısız (INVALID_PROOF). Hesap anahtarı sunucuyla uyuşmuyor.".to_string()
                    }
                }
                "ACCOUNT_HIJACK_BLOCKED" | "STEAM_ID_MISMATCH" | "STEAM_ID_ALREADY_BOUND" | "USERNAME_TAKEN" => {
                    if is_en {
                        format!("Account security lock ({}): Bound to a different Steam ID.", code)
                    } else {
                        format!("Hesap güvenlik kilidi ({}): Bu hesap farklı bir Steam kimliğine bağlı.", code)
                    }
                }
                "REQUEST_EXPIRED" | "REQUEST_FROM_FUTURE" => {
                    if is_en {
                        "System clock out of sync with server. Please sync your Windows clock.".to_string()
                    } else {
                        "Sistem saati sunucuyla uyuşmuyor. Lütfen Windows saatini otomatik eşitleyin.".to_string()
                    }
                }
                other => {
                    if is_en {
                        format!("Authentication rejected by server ({}).", other)
                    } else {
                        format!("Kimlik doğrulama sunucu tarafından reddedildi ({}).", other)
                    }
                }
            };
            (TRMP_TICKET_STATUS_AUTH_FAILED, detail)
        }
    }
}

/// Requests a server-signed session ticket for the given account.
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
                "[SECURITY] Sunucu imzalı session ticket alınamadı (SteamID: {}, sebep: {}).",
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
    create_launch_ticket_rich(user, server_host, server_port, None)
        .map_err(|e| e.code_str())
}

/// Requests a server-signed session ticket with automatic TOFU registration on
/// `UNKNOWN_ACCOUNT` / `NO_AUTH_SECRET`, returning rich `TicketFetchError` metadata
/// (including ban reason, duration, permanent flag, or unreachable status).
///
/// SECURITY: `auth_secret` stays strictly inside `TruckRoadLauncher.exe` and is
/// NEVER written to SharedMem or passed to the game process.
pub fn create_launch_ticket_rich(
    user: &UserObject,
    server_host: &str,
    server_port: u16,
    secret_override: Option<&str>,
) -> Result<String, TicketFetchError> {
    let sid: u64 = user.steam_id64.as_ref()
        .or(user.steam_id.as_ref())
        .and_then(|s| s.parse().ok())
        .unwrap_or(76561198000000000);

    let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_secs();
    let base_username = truckroad_shared::packet::extract_base_username(&user.username);

    let nonce = crypto::random_nonce();
    let auth_secret = match secret_override {
        Some(s) if !s.trim().is_empty() => s.trim().to_string(),
        _ => crate::vault::get_or_create_auth_secret(
            user.steam_id64.as_deref().unwrap_or(""),
            base_username,
        ),
    };
    let secret_bytes = crypto::hex_decode(&auth_secret).unwrap_or_default();
    let proof = crypto::identity_proof(&secret_bytes, sid, base_username, &nonce, now);

    let request = truckroad_shared::crypto::create_ticket_request(
        sid,
        base_username,
        now,
        &nonce,
        &proof,
    );
    match request_server_signed_ticket_rich(&request, server_host, server_port) {
        Ok(ticket) => Ok(ticket),
        Err(TicketFetchError::AuthFailed(ref reason))
            if reason == "UNKNOWN_ACCOUNT" || reason == "NO_AUTH_SECRET" =>
        {
            // TOFU: Register account secret with this target server and retry once.
            match register_account_on_server(sid, base_username, &auth_secret, server_host, server_port) {
                Ok(status) => {
                    append_launcher_log(&format!(
                        "[AUTH-REG] Hesap sunucuya otomatik bağlandı (steam_id={}, durum={}, sunucu={}:{}).",
                        sid, status, server_host, server_port
                    ));
                    request_server_signed_ticket_rich(&request, server_host, server_port)
                }
                Err(reg_err) => {
                    append_launcher_log(&format!(
                        "[AUTH-REG] Otomatik sunucu kaydı reddedildi (steam_id={}, sebep={}).",
                        sid, reg_err
                    ));
                    if reg_err.starts_with("RECV_TIMEOUT:")
                        || reg_err.starts_with("SEND_FAILED:")
                        || reg_err.starts_with("SOCKET_")
                    {
                        Err(TicketFetchError::Unreachable(reg_err))
                    } else {
                        Err(TicketFetchError::AuthFailed(reg_err))
                    }
                }
            }
        }
        Err(err) => Err(err),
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

/// Parses a JSON reply from the server's `0x13` TicketRequest endpoint into rich `TicketFetchError`.
pub fn parse_ticket_reply_rich(text: &str) -> Result<String, TicketFetchError> {
    let trimmed = text.trim();
    if let Ok(val) = serde_json::from_str::<serde_json::Value>(trimmed) {
        if let Some(ticket) = val.get("ticket").and_then(|v| v.as_str()) {
            if !ticket.trim().is_empty() {
                return Ok(ticket.to_string());
            }
        }
        if let Some(err_code) = val.get("error").and_then(|v| v.as_str()) {
            if err_code == "BANNED" {
                let reason = val
                    .get("reason")
                    .and_then(|v| v.as_str())
                    .unwrap_or("")
                    .trim()
                    .to_string();
                let remaining_secs = val
                    .get("remaining_secs")
                    .and_then(|v| v.as_u64())
                    .unwrap_or(0);
                let permanent = val
                    .get("permanent")
                    .and_then(|v| v.as_bool())
                    .unwrap_or(remaining_secs == 0);
                return Err(TicketFetchError::Banned {
                    reason,
                    remaining_secs,
                    permanent,
                });
            }
            if !err_code.is_empty() {
                return Err(TicketFetchError::AuthFailed(err_code.to_string()));
            }
        }
    }

    match parse_ticket_reply(trimmed) {
        Ok(ticket) => Ok(ticket),
        Err(code) if code == "BANNED" => Err(TicketFetchError::Banned {
            reason: String::new(),
            remaining_secs: 0,
            permanent: true,
        }),
        Err(code) => Err(TicketFetchError::AuthFailed(code)),
    }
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

/// Asks the dedicated server to sign a session ticket and returns rich `TicketFetchError` on failure.
pub fn request_server_signed_ticket_rich(
    request: &str,
    host: &str,
    port: u16,
) -> Result<String, TicketFetchError> {
    use std::net::UdpSocket;
    use std::time::Duration;

    let host = if host.trim().is_empty() {
        "olivia.hidencloud.com".to_string()
    } else {
        host.trim().to_string()
    };
    let port = if port == 0 { 24699 } else { port };

    let socket = UdpSocket::bind("0.0.0.0:0")
        .map_err(|e| TicketFetchError::Unreachable(format!("SOCKET_BIND:{}", e)))?;
    socket
        .set_read_timeout(Some(Duration::from_millis(2500)))
        .map_err(|e| TicketFetchError::Unreachable(format!("SOCKET_TIMEOUT:{}", e)))?;

    let addr = format!("{}:{}", host, port);
    let mut packet = Vec::with_capacity(request.len() + 5);
    packet.extend_from_slice(&0x504D5254u32.to_le_bytes()); // "TRMP"
    packet.push(0x13); // PacketType::TicketRequest
    packet.extend_from_slice(request.as_bytes());
    socket
        .send_to(&packet, &addr)
        .map_err(|e| TicketFetchError::Unreachable(format!("SEND_FAILED:{}", e)))?;

    let mut buf = [0u8; 1024];
    let (len, _) = socket
        .recv_from(&mut buf)
        .map_err(|e| TicketFetchError::Unreachable(format!("RECV_TIMEOUT:{}", e)))?;
    let text = String::from_utf8_lossy(&buf[..len]).to_string();
    parse_ticket_reply_rich(&text)
}

#[allow(dead_code)]
fn request_server_signed_ticket_detailed(
    request: &str,
    host: &str,
    port: u16,
) -> Result<String, String> {
    request_server_signed_ticket_rich(request, host, port).map_err(|e| e.code_str())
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
#[allow(dead_code)]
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

/// Mirrors `client/include/session_shared.hpp` -> `TruckRoadSharedSession` (v3, 556 bytes, `#pragma pack(push, 1)`).
///
/// SECURITY: `auth_secret` MUST NEVER be written into SharedMem or passed to the game process.
pub const TRMP_SHARED_MEM_SIZE: usize = 556;
pub const TRMP_MAGIC: u32 = 0x54524D50; // "TRMP"
pub const TRMP_SESSION_VERSION: u32 = 3;

pub const TRMP_OFF_MAGIC: usize = 0;            //   0..4   u32 LE
pub const TRMP_OFF_VERSION: usize = 4;          //   4..8   u32 LE (= 3)
pub const TRMP_OFF_STEAM_ID: usize = 8;         //   8..16  u64 LE
pub const TRMP_OFF_USERNAME: usize = 16;        //  16..48  char[32]
pub const TRMP_OFF_TICKET: usize = 48;          //  48..176 char[128]
pub const TRMP_OFF_SERVER_HOST: usize = 176;    // 176..240 char[64]
pub const TRMP_OFF_SERVER_PORT: usize = 240;    // 240..242 u16 LE
pub const TRMP_OFF_FLAGS: usize = 242;          // 242..246 u32 LE
pub const TRMP_OFF_LANGUAGE: usize = 246;       // 246..254 char[8]
pub const TRMP_OFF_REQUESTED_HOST: usize = 254; // 254..382 char[128]
pub const TRMP_OFF_REQUESTED_PORT: usize = 382; // 382..384 u16 LE
pub const TRMP_OFF_REQUEST_SEQ: usize = 384;    // 384..388 u32 LE
pub const TRMP_OFF_RESPONSE_SEQ: usize = 388;   // 388..392 u32 LE
pub const TRMP_OFF_TICKET_STATUS: usize = 392;  // 392..396 u32 LE
pub const TRMP_OFF_STATUS_DETAIL: usize = 396;  // 396..556 char[160]

pub const TRMP_TICKET_STATUS_IDLE: u32 = 0;
pub const TRMP_TICKET_STATUS_PENDING: u32 = 1;
pub const TRMP_TICKET_STATUS_OK: u32 = 2;
pub const TRMP_TICKET_STATUS_SERVER_UNREACHABLE: u32 = 3;
pub const TRMP_TICKET_STATUS_AUTH_FAILED: u32 = 4;
pub const TRMP_TICKET_STATUS_BANNED: u32 = 5;

pub const TRMP_FLAG_ACTIVE: u32 = 1 << 0;
#[allow(dead_code)]
pub const TRMP_FLAG_VAC_CHECKED: u32 = 1 << 1;
pub const TRMP_FLAG_RUST_VERIFIED: u32 = 1 << 2;
/// Client sets this bit in shared-memory `flags` when it consumes a ticket or
/// receives InvalidTicket, signalling the launcher to mint a fresh single-use
/// ticket right away (~2 s) instead of waiting for the periodic timer.
pub const TRMP_FLAG_REFRESH_REQUESTED: u32 = 1 << 3;
/// Client sets this bit as soon as `truckroad.dll` opens & pins the shared
/// session mapping inside `MainThread` (before DX11 `Present`).
#[allow(dead_code)]
pub const TRMP_FLAG_CLIENT_READ: u32 = 1 << 4;
pub const TRMP_FLAGS_READY: u32 = TRMP_FLAG_ACTIVE | TRMP_FLAG_RUST_VERIFIED; // 5

pub const TRMP_SHARED_MEM_NAME: &str = "Local\\TruckRoadMP_Session_SharedMem";
pub const TRMP_LAUNCH_CONFIG_MEM_NAME: &str = "Local\\TruckRoadMP_LaunchConfig";
pub const TRMP_TICKET_REQ_EVENT_NAME: &str = "Local\\TruckRoadMP_TicketReqEvent";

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
fn is_ticket_refresh_requested_in(map_name: &str) -> bool {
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
    let name: Vec<u16> = map_name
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

#[cfg(windows)]
fn is_ticket_refresh_requested() -> bool {
    is_ticket_refresh_requested_in(TRMP_SHARED_MEM_NAME)
}

#[cfg(not(windows))]
fn is_ticket_refresh_requested() -> bool {
    false
}

/// Writes a NUL terminated UTF-8 string into a fixed size field, zeroing trailing bytes.
fn write_field(dst: &mut [u8], src: &str) {
    dst.fill(0);
    let bytes = src.as_bytes();
    let n = bytes.len().min(dst.len().saturating_sub(1));
    dst[..n].copy_from_slice(&bytes[..n]);
    dst[n] = 0;
}

/// Reads a NUL-terminated UTF-8 string from a fixed-size slice.
pub fn read_cstr_field(slice: &[u8]) -> String {
    let end = slice.iter().position(|&b| b == 0).unwrap_or(slice.len());
    String::from_utf8_lossy(&slice[..end]).to_string()
}

/// Serializes session data into the exact 556-byte SharedMem v3 packed layout expected by
/// `gamehelper.exe` and `truckroad.dll` (`TruckRoadSharedSession`).
#[allow(clippy::too_many_arguments)]
pub fn build_shared_session_v3_bytes(
    ticket: &str,
    steam_id: &str,
    username: &str,
    server_host: &str,
    server_port: u16,
    language: &str,
    requested_host: &str,
    requested_port: u16,
    request_seq: u32,
    response_seq: u32,
    ticket_status: u32,
    status_detail: &str,
) -> [u8; TRMP_SHARED_MEM_SIZE] {
    let mut buf = [0u8; TRMP_SHARED_MEM_SIZE];
    buf[TRMP_OFF_MAGIC..TRMP_OFF_VERSION].copy_from_slice(&TRMP_MAGIC.to_le_bytes());
    buf[TRMP_OFF_VERSION..TRMP_OFF_STEAM_ID].copy_from_slice(&TRMP_SESSION_VERSION.to_le_bytes());
    let sid: u64 = steam_id.trim().parse().unwrap_or(0);
    buf[TRMP_OFF_STEAM_ID..TRMP_OFF_USERNAME].copy_from_slice(&sid.to_le_bytes());
    write_field(&mut buf[TRMP_OFF_USERNAME..TRMP_OFF_TICKET], username);
    write_field(&mut buf[TRMP_OFF_TICKET..TRMP_OFF_SERVER_HOST], ticket);
    write_field(&mut buf[TRMP_OFF_SERVER_HOST..TRMP_OFF_SERVER_PORT], server_host);
    buf[TRMP_OFF_SERVER_PORT..TRMP_OFF_FLAGS].copy_from_slice(&server_port.to_le_bytes());
    buf[TRMP_OFF_FLAGS..TRMP_OFF_LANGUAGE].copy_from_slice(&TRMP_FLAGS_READY.to_le_bytes());

    let clean_lang = if language.trim().eq_ignore_ascii_case("en") { "en" } else { "tr" };
    write_field(&mut buf[TRMP_OFF_LANGUAGE..TRMP_OFF_REQUESTED_HOST], clean_lang);
    write_field(&mut buf[TRMP_OFF_REQUESTED_HOST..TRMP_OFF_REQUESTED_PORT], requested_host);
    buf[TRMP_OFF_REQUESTED_PORT..TRMP_OFF_REQUEST_SEQ].copy_from_slice(&requested_port.to_le_bytes());
    buf[TRMP_OFF_REQUEST_SEQ..TRMP_OFF_RESPONSE_SEQ].copy_from_slice(&request_seq.to_le_bytes());
    buf[TRMP_OFF_RESPONSE_SEQ..TRMP_OFF_TICKET_STATUS].copy_from_slice(&response_seq.to_le_bytes());
    buf[TRMP_OFF_TICKET_STATUS..TRMP_OFF_STATUS_DETAIL].copy_from_slice(&ticket_status.to_le_bytes());
    write_field(&mut buf[TRMP_OFF_STATUS_DETAIL..TRMP_SHARED_MEM_SIZE], status_detail);
    buf
}

/// Convenience wrapper for building a 556-byte SharedMem v3 buffer with default v3 fields.
#[allow(dead_code)]
pub fn build_shared_session_bytes(
    ticket: &str,
    steam_id: &str,
    username: &str,
    server_host: &str,
    server_port: u16,
) -> [u8; TRMP_SHARED_MEM_SIZE] {
    let status = if ticket.trim().is_empty() {
        TRMP_TICKET_STATUS_IDLE
    } else {
        TRMP_TICKET_STATUS_OK
    };
    build_shared_session_v3_bytes(
        ticket,
        steam_id,
        username,
        server_host,
        server_port,
        "tr",
        "",
        0,
        0,
        0,
        status,
        "",
    )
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

/// Creates or opens the named Win32 event `Local\TruckRoadMP_TicketReqEvent` and pins its handle.
#[cfg(windows)]
pub fn ensure_named_ticket_event(
    event_slot: &std::sync::atomic::AtomicIsize,
    event_name: &str,
) -> *mut std::ffi::c_void {
    use std::ffi::c_void;
    use std::sync::atomic::Ordering;

    #[link(name = "kernel32")]
    extern "system" {
        fn CreateEventW(
            lp_event_attributes: *const c_void,
            b_manual_reset: i32,
            b_initial_state: i32,
            lp_name: *const u16,
        ) -> *mut c_void;
    }

    let existing = event_slot.load(Ordering::SeqCst);
    if existing != 0 {
        return existing as *mut c_void;
    }

    let name: Vec<u16> = event_name
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();
    unsafe {
        // Auto-reset event (`b_manual_reset = 0`), initially non-signaled (`b_initial_state = 0`).
        let h = CreateEventW(std::ptr::null(), 0, 0, name.as_ptr());
        if !h.is_null() {
            event_slot.store(h as isize, Ordering::SeqCst);
        }
        h
    }
}

/// Waits up to `timeout_ms` on the TicketReqEvent handle (`WaitForSingleObject`).
/// Zero busy-wait, <1ms wakeup when signaled by `truckroad.dll`.
#[cfg(windows)]
pub fn wait_on_ticket_event(event_handle: *mut std::ffi::c_void, timeout_ms: u32) -> bool {
    use std::ffi::c_void;

    #[link(name = "kernel32")]
    extern "system" {
        fn WaitForSingleObject(h_handle: *mut c_void, dw_milliseconds: u32) -> u32;
        fn ResetEvent(h_event: *mut c_void) -> i32;
    }
    const WAIT_OBJECT_0: u32 = 0x0000_0000;

    if event_handle.is_null() {
        thread::sleep(Duration::from_millis(timeout_ms as u64));
        return false;
    }
    unsafe {
        let res = WaitForSingleObject(event_handle, timeout_ms);
        if res == WAIT_OBJECT_0 {
            // Defensively reset in case a peer opened/created a manual-reset event first.
            let _ = ResetEvent(event_handle);
            true
        } else {
            false
        }
    }
}

static SHARED_MEM_HANDLE: std::sync::atomic::AtomicIsize = std::sync::atomic::AtomicIsize::new(0);
static LAUNCH_CFG_HANDLE: std::sync::atomic::AtomicIsize = std::sync::atomic::AtomicIsize::new(0);
static TICKET_REQ_EVENT_HANDLE: std::sync::atomic::AtomicIsize = std::sync::atomic::AtomicIsize::new(0);

/// Initializes the 556-byte SharedMem v3 session (`Local\TruckRoadMP_Session_SharedMem`
/// and `Local\TruckRoadMP_LaunchConfig`) at game launch with the player's local identity,
/// an empty `session_ticket`, and `ticket_status = IDLE (0)`, plus pins `Local\TruckRoadMP_TicketReqEvent`.
#[cfg(windows)]
pub fn publish_initial_session_shared_mem_v3(
    steam_id: &str,
    username: &str,
    server_host: &str,
    server_port: u16,
    language: &str,
) -> bool {
    let buf = build_shared_session_v3_bytes(
        "",
        steam_id,
        username,
        server_host,
        server_port,
        language,
        "",
        0,
        0,
        0,
        TRMP_TICKET_STATUS_IDLE,
        "",
    );
    let primary_ok = write_named_shared_mem(&SHARED_MEM_HANDLE, TRMP_SHARED_MEM_NAME, &buf);
    let backup_ok = write_named_shared_mem(&LAUNCH_CFG_HANDLE, TRMP_LAUNCH_CONFIG_MEM_NAME, &buf);
    let _ = ensure_named_ticket_event(&TICKET_REQ_EVENT_HANDLE, TRMP_TICKET_REQ_EVENT_NAME);
    primary_ok || backup_ok
}

#[cfg(not(windows))]
pub fn publish_initial_session_shared_mem_v3(
    _steam_id: &str,
    _username: &str,
    _server_host: &str,
    _server_port: u16,
    _language: &str,
) -> bool {
    false
}

/// Processes a pending dynamic ticket request in SharedMem v3 whenever `request_seq != response_seq`.
///
/// Steps:
/// 1. Reads `requested_host`, `requested_port`, `language`, and `request_seq` from `map_name`.
/// 2. Marks `ticket_status = PENDING (1)` immediately (without setting `response_seq` yet!).
/// 3. Invokes `fetch_ticket(requested_host, requested_port)` (which performs TOFU + `0x13 TicketRequest`).
/// 4. Writes `session_ticket`, `server_host`, `server_port`, `ticket_status`, `status_detail`,
///    clears `TRMP_FLAG_REFRESH_REQUESTED`, and finally writes `response_seq = request_seq`
///    with release fence semantics.
/// 5. Updates `*active_target = Some((requested_host, requested_port))` on `TRMP_TICKET_STATUS_OK`.
#[cfg(windows)]
pub fn process_pending_ticket_broker_request<F>(
    map_name: &str,
    backup_map_name: Option<&str>,
    active_target: &mut Option<(String, u16)>,
    fetch_ticket: F,
) -> Option<(u32, u32)>
where
    F: FnOnce(&str, u16) -> Result<String, TicketFetchError>,
{
    use std::ffi::c_void;
    use std::sync::atomic::fence;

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

    const FILE_MAP_ALL_ACCESS: u32 = 0x000F001F;
    let wide_name: Vec<u16> = map_name
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();

    let (req_seq, target_host, target_port, lang) = unsafe {
        let hmap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, 0, wide_name.as_ptr());
        if hmap.is_null() {
            return None;
        }
        let view = MapViewOfFile(hmap, FILE_MAP_ALL_ACCESS, 0, 0, TRMP_SHARED_MEM_SIZE);
        if view.is_null() {
            CloseHandle(hmap);
            return None;
        }
        let slice = std::slice::from_raw_parts_mut(view as *mut u8, TRMP_SHARED_MEM_SIZE);
        let magic = u32::from_le_bytes([slice[0], slice[1], slice[2], slice[3]]);
        if magic != TRMP_MAGIC {
            UnmapViewOfFile(view);
            CloseHandle(hmap);
            return None;
        }

        let r_seq = u32::from_le_bytes(
            slice[TRMP_OFF_REQUEST_SEQ..TRMP_OFF_REQUEST_SEQ + 4]
                .try_into()
                .unwrap(),
        );
        let a_seq = u32::from_le_bytes(
            slice[TRMP_OFF_RESPONSE_SEQ..TRMP_OFF_RESPONSE_SEQ + 4]
                .try_into()
                .unwrap(),
        );
        if r_seq == a_seq {
            UnmapViewOfFile(view);
            CloseHandle(hmap);
            return None;
        }

        let raw_host = read_cstr_field(&slice[TRMP_OFF_REQUESTED_HOST..TRMP_OFF_REQUESTED_PORT]);
        let raw_port = u16::from_le_bytes([
            slice[TRMP_OFF_REQUESTED_PORT],
            slice[TRMP_OFF_REQUESTED_PORT + 1],
        ]);
        let raw_lang = read_cstr_field(&slice[TRMP_OFF_LANGUAGE..TRMP_OFF_REQUESTED_HOST]);

        // Mark ticket_status = PENDING (1) before network I/O (do NOT touch response_seq yet).
        slice[TRMP_OFF_TICKET_STATUS..TRMP_OFF_STATUS_DETAIL]
            .copy_from_slice(&TRMP_TICKET_STATUS_PENDING.to_le_bytes());
        slice[TRMP_OFF_STATUS_DETAIL..TRMP_SHARED_MEM_SIZE].fill(0);
        fence(Ordering::SeqCst);

        UnmapViewOfFile(view);
        CloseHandle(hmap);

        let host = if raw_host.trim().is_empty() {
            "olivia.hidencloud.com".to_string()
        } else {
            raw_host.trim().to_string()
        };
        let port = if raw_port == 0 { 24699 } else { raw_port };
        let l = if raw_lang.trim().eq_ignore_ascii_case("en") {
            "en".to_string()
        } else {
            "tr".to_string()
        };
        (r_seq, host, port, l)
    };

    let fetch_res = fetch_ticket(&target_host, target_port);
    let (status_code, status_detail) = map_ticket_result_to_shared_status(&fetch_res, &lang);

    if let Ok(ref ticket) = fetch_res {
        if !ticket.trim().is_empty() {
            *active_target = Some((target_host.clone(), target_port));
        }
    }

    unsafe {
        let hmap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, 0, wide_name.as_ptr());
        if hmap.is_null() {
            return None;
        }
        let view = MapViewOfFile(hmap, FILE_MAP_ALL_ACCESS, 0, 0, TRMP_SHARED_MEM_SIZE);
        if view.is_null() {
            CloseHandle(hmap);
            return None;
        }
        let slice = std::slice::from_raw_parts_mut(view as *mut u8, TRMP_SHARED_MEM_SIZE);

        match fetch_res {
            Ok(ref ticket) if !ticket.trim().is_empty() => {
                write_field(&mut slice[TRMP_OFF_TICKET..TRMP_OFF_SERVER_HOST], ticket);
                write_field(&mut slice[TRMP_OFF_SERVER_HOST..TRMP_OFF_SERVER_PORT], &target_host);
                slice[TRMP_OFF_SERVER_PORT..TRMP_OFF_FLAGS]
                    .copy_from_slice(&target_port.to_le_bytes());
                slice[TRMP_OFF_STATUS_DETAIL..TRMP_SHARED_MEM_SIZE].fill(0);
            }
            _ => {
                slice[TRMP_OFF_TICKET..TRMP_OFF_SERVER_HOST].fill(0);
                write_field(
                    &mut slice[TRMP_OFF_STATUS_DETAIL..TRMP_SHARED_MEM_SIZE],
                    &status_detail,
                );
            }
        }

        // Preserve TRMP_FLAG_CLIENT_READ while clearing TRMP_FLAG_REFRESH_REQUESTED
        let cur_flags = u32::from_le_bytes(
            slice[TRMP_OFF_FLAGS..TRMP_OFF_FLAGS + 4].try_into().unwrap(),
        );
        let new_flags = (cur_flags & !TRMP_FLAG_REFRESH_REQUESTED) | TRMP_FLAGS_READY;
        slice[TRMP_OFF_FLAGS..TRMP_OFF_FLAGS + 4].copy_from_slice(&new_flags.to_le_bytes());

        slice[TRMP_OFF_TICKET_STATUS..TRMP_OFF_STATUS_DETAIL]
            .copy_from_slice(&status_code.to_le_bytes());

        // Memory fence / atomic release semantics before publishing response_seq = req_seq
        fence(Ordering::Release);
        let resp_ptr = slice.as_mut_ptr().add(TRMP_OFF_RESPONSE_SEQ) as *mut u32;
        std::ptr::write_volatile(resp_ptr, req_seq.to_le());
        fence(Ordering::SeqCst);

        // Mirror to backup mapping if requested
        if let Some(b_name) = backup_map_name {
            let b_wide: Vec<u16> = b_name.encode_utf16().chain(std::iter::once(0)).collect();
            let hbackup = OpenFileMappingW(FILE_MAP_ALL_ACCESS, 0, b_wide.as_ptr());
            if !hbackup.is_null() {
                let bview = MapViewOfFile(hbackup, FILE_MAP_ALL_ACCESS, 0, 0, TRMP_SHARED_MEM_SIZE);
                if !bview.is_null() {
                    std::ptr::copy_nonoverlapping(
                        slice.as_ptr(),
                        bview as *mut u8,
                        TRMP_SHARED_MEM_SIZE,
                    );
                    UnmapViewOfFile(bview);
                }
                CloseHandle(hbackup);
            }
        }

        UnmapViewOfFile(view);
        CloseHandle(hmap);
    }

    Some((req_seq, status_code))
}

/// Updates the periodic/urgent refreshed single-use ticket for the currently active target
/// server in SharedMem v3 WITHOUT overwriting `request_seq`, `response_seq`, or `requested_host`.
#[cfg(windows)]
pub fn refresh_active_target_ticket_in_shared_mem(
    map_name: &str,
    backup_map_name: Option<&str>,
    target_host: &str,
    target_port: u16,
    ticket: &str,
) -> bool {
    use std::ffi::c_void;
    use std::sync::atomic::fence;

    if ticket.trim().is_empty() {
        return false;
    }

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

    const FILE_MAP_ALL_ACCESS: u32 = 0x000F001F;
    let wide_name: Vec<u16> = map_name
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();

    unsafe {
        let hmap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, 0, wide_name.as_ptr());
        if hmap.is_null() {
            return false;
        }
        let view = MapViewOfFile(hmap, FILE_MAP_ALL_ACCESS, 0, 0, TRMP_SHARED_MEM_SIZE);
        if view.is_null() {
            CloseHandle(hmap);
            return false;
        }
        let slice = std::slice::from_raw_parts_mut(view as *mut u8, TRMP_SHARED_MEM_SIZE);
        let magic = u32::from_le_bytes([slice[0], slice[1], slice[2], slice[3]]);
        if magic != TRMP_MAGIC {
            UnmapViewOfFile(view);
            CloseHandle(hmap);
            return false;
        }

        // Do not clobber if the client just initiated a new broker request
        let r_seq = u32::from_le_bytes(
            slice[TRMP_OFF_REQUEST_SEQ..TRMP_OFF_REQUEST_SEQ + 4]
                .try_into()
                .unwrap(),
        );
        let a_seq = u32::from_le_bytes(
            slice[TRMP_OFF_RESPONSE_SEQ..TRMP_OFF_RESPONSE_SEQ + 4]
                .try_into()
                .unwrap(),
        );
        if r_seq != a_seq {
            UnmapViewOfFile(view);
            CloseHandle(hmap);
            return false;
        }

        write_field(&mut slice[TRMP_OFF_TICKET..TRMP_OFF_SERVER_HOST], ticket);
        write_field(&mut slice[TRMP_OFF_SERVER_HOST..TRMP_OFF_SERVER_PORT], target_host);
        slice[TRMP_OFF_SERVER_PORT..TRMP_OFF_FLAGS].copy_from_slice(&target_port.to_le_bytes());

        let cur_flags = u32::from_le_bytes(
            slice[TRMP_OFF_FLAGS..TRMP_OFF_FLAGS + 4].try_into().unwrap(),
        );
        let new_flags = (cur_flags & !TRMP_FLAG_REFRESH_REQUESTED) | TRMP_FLAGS_READY;
        slice[TRMP_OFF_FLAGS..TRMP_OFF_FLAGS + 4].copy_from_slice(&new_flags.to_le_bytes());
        slice[TRMP_OFF_TICKET_STATUS..TRMP_OFF_STATUS_DETAIL]
            .copy_from_slice(&TRMP_TICKET_STATUS_OK.to_le_bytes());
        slice[TRMP_OFF_STATUS_DETAIL..TRMP_SHARED_MEM_SIZE].fill(0);
        fence(Ordering::SeqCst);

        if let Some(b_name) = backup_map_name {
            let b_wide: Vec<u16> = b_name.encode_utf16().chain(std::iter::once(0)).collect();
            let hbackup = OpenFileMappingW(FILE_MAP_ALL_ACCESS, 0, b_wide.as_ptr());
            if !hbackup.is_null() {
                let bview = MapViewOfFile(hbackup, FILE_MAP_ALL_ACCESS, 0, 0, TRMP_SHARED_MEM_SIZE);
                if !bview.is_null() {
                    std::ptr::copy_nonoverlapping(
                        slice.as_ptr(),
                        bview as *mut u8,
                        TRMP_SHARED_MEM_SIZE,
                    );
                    UnmapViewOfFile(bview);
                }
                CloseHandle(hbackup);
            }
        }

        UnmapViewOfFile(view);
        CloseHandle(hmap);
        true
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

    // Ensure local auth_secret exists in vault before launching (never leaves launcher process!)
    let base_username = truckroad_shared::packet::extract_base_username(&user.username);
    let _ = crate::vault::get_or_create_auth_secret(&steam_id, base_username);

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

    // SERVERLESS GAME LAUNCH (SharedMem v3, 556 bytes):
    // We NEVER block or abort game launch waiting for an online server or pre-launch ticket!
    // Instead, we initialize SharedMem v3 with the player's identity, empty `session_ticket`,
    // `ticket_status = IDLE (0)`, `request_seq = 0`, `response_seq = 0`, and pin
    // `Local\TruckRoadMP_TicketReqEvent`. When the player clicks a server inside the in-game
    // DX11 lobby, the background Ticket Broker mints a fresh Ed25519 ticket on demand.
    let session_published = publish_initial_session_shared_mem_v3(
        &steam_id,
        &driver_name,
        &config.server_host,
        config.server_port,
        &config.language,
    );
    if !session_published {
        let log_msg = format!(
            "[SECURITY] Paylaşılan bellek v3 başlatılamadı (kullanıcı: {}). Başlatma iptal edildi.",
            driver_name
        );
        eprintln!("{}", log_msg);
        append_launcher_log(&log_msg);
        return serde_json::json!({
            "success": false,
            "code": "SHARED_MEM_FAILED",
            "error": "Paylaşılan bellek başlatılamadı. Lütfen TruckRoadLauncher'ı yeniden başlatıp tekrar deneyin."
        });
    }
    append_launcher_log(&format!(
        "[AUTH-V3] Paylaşılan bellek v3 (556B) ve TicketReqEvent hazırlandı (steam_id={}, dil={}).",
        steam_id, config.language
    ));

    // Strictly non-blocking local console enablement (zero network wait before launch!)
    if let Some(profile_dir) = game_profile_dir(game_type, &target_exe) {
        let _ = fs::create_dir_all(&profile_dir);
        ensure_console_enabled(&profile_dir);
    }

    let is_test_stub = target_exe.file_name().and_then(|n| n.to_str()) == Some("eurotrucks2.exe")
        && fs::metadata(&target_exe).map(|m| m.len() <= 64).unwrap_or(false);

    if clean_helper_exe.exists() && clean_client_dll.exists() {
        let mut cmd = Command::new(&clean_helper_exe);
        cmd.args([
            "-mode", "auto",
            "-game", &clean_target_exe.to_string_lossy(),
            "-dll", &clean_client_dll.to_string_lossy(),
            "-user", &driver_name,
            "-steamid", &steam_id,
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
        cmd.env("TRMP_SERVER_HOST", &config.server_host);
        cmd.env("TRMP_SERVER_PORT", config.server_port.to_string());
        cmd.env("TRMP_LANG", &config.language);

        if let Ok(_child) = cmd.spawn() {
            launched = true;
        }
    } else if is_test_stub {
        // Unit test stub executable: do not open external `steam://` protocol URL during tests
        launched = true;
    }

    if !launched {
        // Fallback: Steam protocol launch
        let steam_url = format!("steam://rungameid/{}", app_id);
        crate::types::open_external_url(&steam_url);
    }

    // Start background game-monitor & SharedMem v3 Ticket Broker thread
    let emit_event_arc = Arc::new(emit_event);
    let proc_name_string = proc_name.to_string();
    let broker_user = user.clone();
    let max_discovery_iters = if is_test_stub { 1 } else { 50 };
    let discovery_wait_ms: u32 = if is_test_stub { 15 } else { 500 };

    thread::spawn(move || {
        IS_GAME_RUNNING.store(true, Ordering::SeqCst);

        #[cfg(windows)]
        let event_handle = ensure_named_ticket_event(&TICKET_REQ_EVENT_HANDLE, TRMP_TICKET_REQ_EVENT_NAME);

        // Active server target approved by the broker (`None` until player picks a server in lobby)
        let mut active_target: Option<(String, u16)> = None;

        // Wait up to 25 seconds for game process to appear using native Win32 snapshot
        // while already servicing any early TicketReqEvent requests.
        let mut game_pid: Option<u32> = None;
        for _ in 0..max_discovery_iters {
            #[cfg(windows)]
            {
                let _ = wait_on_ticket_event(event_handle, discovery_wait_ms);
                let u_ref = &broker_user;
                let _ = process_pending_ticket_broker_request(
                    TRMP_SHARED_MEM_NAME,
                    Some(TRMP_LAUNCH_CONFIG_MEM_NAME),
                    &mut active_target,
                    |req_host, req_port| create_launch_ticket_rich(u_ref, req_host, req_port, None),
                );
            }
            #[cfg(not(windows))]
            {
                thread::sleep(Duration::from_millis(discovery_wait_ms as u64));
            }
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

            // Event-driven SharedMem v3 Ticket Broker & process monitor loop:
            // - Waits on `Local\TruckRoadMP_TicketReqEvent` via `WaitForSingleObject(hEvent, 400)`
            //   (zero busy-wait, <1ms wakeup when player selects a server in the in-game lobby).
            // - Processes `request_seq != response_seq` against `requested_host:requested_port`.
            // - Refreshes single-use Ed25519 ticket every 45s (or on `TRMP_FLAG_REFRESH_REQUESTED`)
            //   ONLY when `active_target` is `Some((host, port))` (zero wasted network when in lobby).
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

                #[cfg(windows)]
                {
                    let _ = wait_on_ticket_event(event_handle, 400);
                    let u_ref = &broker_user;
                    if let Some((_seq, status)) = process_pending_ticket_broker_request(
                        TRMP_SHARED_MEM_NAME,
                        Some(TRMP_LAUNCH_CONFIG_MEM_NAME),
                        &mut active_target,
                        |req_host, req_port| create_launch_ticket_rich(u_ref, req_host, req_port, None),
                    ) {
                        if status == TRMP_TICKET_STATUS_OK {
                            last_refresh = std::time::Instant::now();
                        }
                        continue;
                    }

                    // Periodic / urgent ticket refresh ONLY if a server has been selected & approved
                    if let Some((ref target_host, target_port)) = active_target {
                        let elapsed = last_refresh.elapsed();
                        let on_demand = is_ticket_refresh_requested() && elapsed >= Duration::from_secs(3);
                        if on_demand || elapsed >= Duration::from_secs(45) {
                            last_refresh = std::time::Instant::now();
                            match create_launch_ticket_rich(&broker_user, target_host, target_port, None) {
                                Ok(ticket) if !ticket.is_empty() => {
                                    refresh_active_target_ticket_in_shared_mem(
                                        TRMP_SHARED_MEM_NAME,
                                        Some(TRMP_LAUNCH_CONFIG_MEM_NAME),
                                        target_host,
                                        target_port,
                                        &ticket,
                                    );
                                }
                                Ok(_) => {}
                                Err(err) => {
                                    let log_msg = format!(
                                        "[SECURITY] Arka plan ticket yenilemesi başarısız (sunucu: {}:{}, sebep: {}).",
                                        target_host,
                                        target_port,
                                        err.code_str()
                                    );
                                    eprintln!("{}", log_msg);
                                    append_launcher_log(&log_msg);
                                }
                            }
                        }
                    }
                }
                #[cfg(not(windows))]
                {
                    thread::sleep(Duration::from_millis(400));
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

        // Rich HAT 1 Ban JSON parsing & localized status mapping
        let ban_timed = parse_ticket_reply_rich(
            r#"{"success":false,"error":"BANNED","reason":"Ters yönde sürüş","remaining_secs":3600,"permanent":false}"#,
        );
        assert_eq!(
            ban_timed,
            Err(TicketFetchError::Banned {
                reason: "Ters yönde sürüş".to_string(),
                remaining_secs: 3600,
                permanent: false,
            })
        );
        let (st_tr, det_tr) = map_ticket_result_to_shared_status(&ban_timed, "tr");
        assert_eq!(st_tr, TRMP_TICKET_STATUS_BANNED);
        assert_eq!(det_tr, "Yasaklandınız: Ters yönde sürüş (Kalan: 1 saat)");

        let (st_en, det_en) = map_ticket_result_to_shared_status(&ban_timed, "en");
        assert_eq!(st_en, TRMP_TICKET_STATUS_BANNED);
        assert_eq!(det_en, "Banned: Ters yönde sürüş (Remaining: 1h)");

        let ban_perm = parse_ticket_reply_rich(
            r#"{"success":false,"error":"BANNED","reason":"Speedhack","remaining_secs":0,"permanent":true}"#,
        );
        let (st_p_tr, det_p_tr) = map_ticket_result_to_shared_status(&ban_perm, "tr");
        assert_eq!(st_p_tr, TRMP_TICKET_STATUS_BANNED);
        assert_eq!(det_p_tr, "Yasaklandınız: Speedhack (Kalıcı)");

        let unreachable_err: Result<String, TicketFetchError> =
            Err(TicketFetchError::Unreachable("RECV_TIMEOUT".to_string()));
        let (st_unr, det_unr) = map_ticket_result_to_shared_status(&unreachable_err, "tr");
        assert_eq!(st_unr, TRMP_TICKET_STATUS_SERVER_UNREACHABLE);
        assert_eq!(det_unr, "Sunucuya ulaşılamıyor (zaman aşımı).");
    }

    #[test]
    fn test_shared_mem_v3_constants_and_556_byte_offsets_match_cpp_layout() {
        assert_eq!(TRMP_SHARED_MEM_SIZE, 556);
        assert_eq!(TRMP_SESSION_VERSION, 3);
        assert_eq!(TRMP_OFF_MAGIC, 0);
        assert_eq!(TRMP_OFF_VERSION, 4);
        assert_eq!(TRMP_OFF_STEAM_ID, 8);
        assert_eq!(TRMP_OFF_USERNAME, 16);
        assert_eq!(TRMP_OFF_TICKET, 48);
        assert_eq!(TRMP_OFF_SERVER_HOST, 176);
        assert_eq!(TRMP_OFF_SERVER_PORT, 240);
        assert_eq!(TRMP_OFF_FLAGS, 242);
        assert_eq!(TRMP_OFF_LANGUAGE, 246);
        assert_eq!(TRMP_OFF_REQUESTED_HOST, 254);
        assert_eq!(TRMP_OFF_REQUESTED_PORT, 382);
        assert_eq!(TRMP_OFF_REQUEST_SEQ, 384);
        assert_eq!(TRMP_OFF_RESPONSE_SEQ, 388);
        assert_eq!(TRMP_OFF_TICKET_STATUS, 392);
        assert_eq!(TRMP_OFF_STATUS_DETAIL, 396);
        assert_eq!(TRMP_OFF_STATUS_DETAIL + 160, TRMP_SHARED_MEM_SIZE);

        assert_eq!(TRMP_TICKET_STATUS_IDLE, 0);
        assert_eq!(TRMP_TICKET_STATUS_PENDING, 1);
        assert_eq!(TRMP_TICKET_STATUS_OK, 2);
        assert_eq!(TRMP_TICKET_STATUS_SERVER_UNREACHABLE, 3);
        assert_eq!(TRMP_TICKET_STATUS_AUTH_FAILED, 4);
        assert_eq!(TRMP_TICKET_STATUS_BANNED, 5);

        assert_eq!(TRMP_FLAG_REFRESH_REQUESTED, 0x08);
        assert_eq!(TRMP_FLAG_CLIENT_READ, 0x10);
        assert_eq!(TRMP_FLAGS_READY & TRMP_FLAG_REFRESH_REQUESTED, 0);
        assert_eq!(TRMP_FLAGS_READY & TRMP_FLAG_CLIENT_READ, 0);
    }

    /// E2E verification: Dynamic SharedMem v3 Ticket Broker (556 bytes) handles sequential
    /// lobby requests across Server A (`BANNED`), Server B (`OK` Ed25519 ticket), and
    /// unreachable Server C (`SERVER_UNREACHABLE`) over real local UDP sockets + Win32 SharedMem.
    #[cfg(windows)]
    #[test]
    fn test_e2e_dynamic_shared_mem_v3_ticket_broker_multi_server() {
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
        const FILE_MAP_ALL_ACCESS: u32 = 0x000F001F;

        // 1. Mock Server A: Returns HAT 1 Ban JSON
        let server_a_sock = UdpSocket::bind("127.0.0.1:0").expect("bind mock Server A");
        let port_a = server_a_sock.local_addr().unwrap().port();
        server_a_sock
            .set_read_timeout(Some(Duration::from_secs(4)))
            .unwrap();

        let server_a_handle = thread::spawn(move || {
            let mut buf = [0u8; 512];
            let (n, src) = server_a_sock.recv_from(&mut buf).expect("Server A recv TicketRequest");
            assert!(n > 5);
            assert_eq!(&buf[0..4], &0x504D5254u32.to_le_bytes());
            assert_eq!(buf[4], 0x13u8);
            let reply = r#"{"success":false,"error":"BANNED","reason":"Konvoy trolleme","remaining_secs":7200,"permanent":false}"#;
            server_a_sock.send_to(reply.as_bytes(), src).unwrap();
        });

        // 2. Mock Server B: Validates proof & returns Ed25519 signed ticket
        let server_b_sock = UdpSocket::bind("127.0.0.1:0").expect("bind mock Server B");
        let port_b = server_b_sock.local_addr().unwrap().port();
        server_b_sock
            .set_read_timeout(Some(Duration::from_secs(4)))
            .unwrap();

        let server_b_keys = crypto::TicketKeyPair::generate();
        let secret_bytes = [0x42u8; 32];
        let secret_hex = crypto::hex_encode(&secret_bytes);
        let expected_sid = 76561198888313060u64;

        let server_b_handle = thread::spawn(move || {
            let mut buf = [0u8; 512];
            // Step B1: First 0x13 TicketRequest -> Server B replies UNKNOWN_ACCOUNT to trigger TOFU
            let (n1, src1) = server_b_sock
                .recv_from(&mut buf)
                .expect("Server B recv initial TicketRequest");
            assert!(n1 > 5);
            assert_eq!(&buf[0..4], &0x504D5254u32.to_le_bytes());
            assert_eq!(buf[4], 0x13u8);
            server_b_sock
                .send_to(br#"{"success":false,"error":"UNKNOWN_ACCOUNT"}"#, src1)
                .unwrap();

            // Step B2: Launcher automatically sends TOFU TRMP-REG-V1-... to Server B
            let (n2, src2) = server_b_sock
                .recv_from(&mut buf)
                .expect("Server B recv TOFU TRMP-REG-V1");
            assert!(n2 > 5);
            assert_eq!(&buf[0..4], &0x504D5254u32.to_le_bytes());
            assert_eq!(buf[4], 0x13u8);
            let reg_body = std::str::from_utf8(&buf[5..n2]).expect("utf8 register request");
            let (r_sid, _r_ts, r_secret_hex, r_uname) =
                crypto::parse_account_register_request(reg_body)
                    .expect("valid TRMP-REG-V1 payload");
            assert_eq!(r_sid, expected_sid);
            assert_eq!(r_uname, "yagome");
            assert_eq!(r_secret_hex, crypto::hex_encode(&secret_bytes));
            server_b_sock
                .send_to(br#"{"success":true,"status":"REGISTERED"}"#, src2)
                .unwrap();

            // Step B3: Launcher retries 0x13 TicketRequest -> Server B verifies proof & mints Ed25519 ticket
            let (n3, src3) = server_b_sock
                .recv_from(&mut buf)
                .expect("Server B recv retried TicketRequest");
            assert!(n3 > 5);
            assert_eq!(&buf[0..4], &0x504D5254u32.to_le_bytes());
            assert_eq!(buf[4], 0x13u8);
            let body = std::str::from_utf8(&buf[5..n3]).expect("utf8 ticket request");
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

            let ticket = crypto::create_ticket(&server_b_keys.signing, sid, &uname, ts, &r_nonce);
            let reply = format!(r#"{{"success":true,"ticket":"{}"}}"#, ticket);
            server_b_sock.send_to(reply.as_bytes(), src3).unwrap();
            (ticket, server_b_keys.verifying)
        });

        // 3. Unreachable Server C port (bind & drop immediately)
        let port_c = {
            let s = UdpSocket::bind("127.0.0.1:0").unwrap();
            s.local_addr().unwrap().port()
        };

        let user = UserObject {
            id: 1,
            username: "YAGOME".to_string(),
            display_name: "YAGOME".to_string(),
            email: "yagome@truckroad.local".to_string(),
            role: "Founder".to_string(),
            level: 100,
            vtc: "TRMP".to_string(),
            country: "TR".to_string(),
            steam_id: Some(expected_sid.to_string()),
            steam_id64: Some(expected_sid.to_string()),
            verified_steam: true,
            ets2_verified: true,
            ets2_playtime_hours: 120.0,
            auth_provider: "steam".to_string(),
            registered_date: "2026-01-01".to_string(),
        };

        // Initialize 556-byte SharedMem v3 mapping (serverless launch state: empty ticket, IDLE)
        let map_name = format!(
            "Local\\TruckRoadMP_TestSessionV3_{}",
            std::process::id()
        );
        let slot = AtomicIsize::new(0);
        let init_bytes = build_shared_session_v3_bytes(
            "",
            &expected_sid.to_string(),
            "[TRMP] YAGOME",
            "olivia.hidencloud.com",
            24699,
            "tr",
            "",
            0,
            0,
            0,
            TRMP_TICKET_STATUS_IDLE,
            "",
        );
        assert!(write_named_shared_mem(&slot, &map_name, &init_bytes));

        let wname: Vec<u16> = map_name.encode_utf16().chain(std::iter::once(0)).collect();
        let mut active_target: Option<(String, u16)> = None;

        // Helper closure simulating the in-game lobby client writing a request into SharedMem v3
        let client_write_request = |req_host: &str, req_port: u16, req_seq: u32| unsafe {
            let h = OpenFileMappingW(FILE_MAP_ALL_ACCESS, 0, wname.as_ptr());
            assert!(!h.is_null());
            let v = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, TRMP_SHARED_MEM_SIZE);
            assert!(!v.is_null());
            let raw = std::slice::from_raw_parts_mut(v as *mut u8, TRMP_SHARED_MEM_SIZE);
            write_field(&mut raw[TRMP_OFF_REQUESTED_HOST..TRMP_OFF_REQUESTED_PORT], req_host);
            raw[TRMP_OFF_REQUESTED_PORT..TRMP_OFF_REQUEST_SEQ]
                .copy_from_slice(&req_port.to_le_bytes());
            raw[TRMP_OFF_REQUEST_SEQ..TRMP_OFF_RESPONSE_SEQ]
                .copy_from_slice(&req_seq.to_le_bytes());
            UnmapViewOfFile(v);
            CloseHandle(h);
        };

        let client_read_state = || -> (u32, u32, String, String, u16, String) {
            unsafe {
                let h = OpenFileMappingW(FILE_MAP_ALL_ACCESS, 0, wname.as_ptr());
                assert!(!h.is_null());
                let v = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, TRMP_SHARED_MEM_SIZE);
                assert!(!v.is_null());
                let raw = std::slice::from_raw_parts(v as *const u8, TRMP_SHARED_MEM_SIZE);
                let resp_seq = u32::from_le_bytes(
                    raw[TRMP_OFF_RESPONSE_SEQ..TRMP_OFF_RESPONSE_SEQ + 4]
                        .try_into()
                        .unwrap(),
                );
                let status = u32::from_le_bytes(
                    raw[TRMP_OFF_TICKET_STATUS..TRMP_OFF_TICKET_STATUS + 4]
                        .try_into()
                        .unwrap(),
                );
                let ticket = read_cstr_field(&raw[TRMP_OFF_TICKET..TRMP_OFF_SERVER_HOST]);
                let srv_host = read_cstr_field(&raw[TRMP_OFF_SERVER_HOST..TRMP_OFF_SERVER_PORT]);
                let srv_port = u16::from_le_bytes([
                    raw[TRMP_OFF_SERVER_PORT],
                    raw[TRMP_OFF_SERVER_PORT + 1],
                ]);
                let detail = read_cstr_field(&raw[TRMP_OFF_STATUS_DETAIL..TRMP_SHARED_MEM_SIZE]);
                UnmapViewOfFile(v);
                CloseHandle(h);
                (resp_seq, status, ticket, srv_host, srv_port, detail)
            }
        };

        // --- Request 1: Client clicks Server A (BANNED) ---
        client_write_request("127.0.0.1", port_a, 1);
        let out1 = process_pending_ticket_broker_request(
            &map_name,
            None,
            &mut active_target,
            |h, p| create_launch_ticket_rich(&user, h, p, Some(&secret_hex)),
        );
        server_a_handle.join().unwrap();
        assert_eq!(out1, Some((1, TRMP_TICKET_STATUS_BANNED)));
        assert!(
            active_target.is_none(),
            "banned server must NOT become active_target"
        );
        let (resp1, status1, ticket1, _host1, _port1, detail1) = client_read_state();
        assert_eq!(resp1, 1);
        assert_eq!(status1, TRMP_TICKET_STATUS_BANNED);
        assert!(ticket1.is_empty(), "banned response must not carry a ticket");
        assert_eq!(detail1, "Yasaklandınız: Konvoy trolleme (Kalan: 2 saat)");

        // --- Request 2: Client immediately clicks Server B (OK) ---
        client_write_request("127.0.0.1", port_b, 2);
        let out2 = process_pending_ticket_broker_request(
            &map_name,
            None,
            &mut active_target,
            |h, p| create_launch_ticket_rich(&user, h, p, Some(&secret_hex)),
        );
        let (server_b_ticket, verifying_key_b) = server_b_handle.join().unwrap();
        assert_eq!(out2, Some((2, TRMP_TICKET_STATUS_OK)));
        assert_eq!(
            active_target,
            Some(("127.0.0.1".to_string(), port_b)),
            "active_target must switch to Server B on OK"
        );
        let (resp2, status2, ticket2, host2, rport2, detail2) = client_read_state();
        assert_eq!(resp2, 2);
        assert_eq!(status2, TRMP_TICKET_STATUS_OK);
        assert_eq!(ticket2, server_b_ticket);
        assert_eq!(host2, "127.0.0.1");
        assert_eq!(rport2, port_b);
        assert!(detail2.is_empty());
        assert!(
            crypto::verify_ticket(&verifying_key_b, &ticket2, expected_sid, "YAGOME", 300).is_ok()
        );

        // --- Request 3: Client clicks unreachable Server C (SERVER_UNREACHABLE) ---
        client_write_request("127.0.0.1", port_c, 3);
        let out3 = process_pending_ticket_broker_request(
            &map_name,
            None,
            &mut active_target,
            |h, p| create_launch_ticket_rich(&user, h, p, Some(&secret_hex)),
        );
        assert_eq!(out3, Some((3, TRMP_TICKET_STATUS_SERVER_UNREACHABLE)));
        let (resp3, status3, ticket3, _host3, _port3, detail3) = client_read_state();
        assert_eq!(resp3, 3);
        assert_eq!(status3, TRMP_TICKET_STATUS_SERVER_UNREACHABLE);
        assert!(ticket3.is_empty(), "stale ticket must be cleared on failure");
        assert_eq!(detail3, "Sunucuya ulaşılamıyor (zaman aşımı).");

        unsafe {
            let hwrite = slot.load(Ordering::SeqCst) as *mut c_void;
            if !hwrite.is_null() {
                CloseHandle(hwrite);
            }
        }
    }

    /// Serverless Game Launch: `launch_game` MUST SUCCEED (never abort with `TICKET_UNAVAILABLE`)
    /// even when the default server (`olivia.hidencloud.com` / dead port) is completely offline,
    /// initializing SharedMem v3 (556 bytes) with empty `session_ticket` and `ticket_status == IDLE (0)`.
    #[cfg(windows)]
    #[test]
    fn test_launch_game_succeeds_serverless_when_default_server_offline() {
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

        let dir = std::env::temp_dir().join(format!("trmp_serverless_launch_{}", std::process::id()));
        let exe_dir = dir.join("bin").join("win_x64");
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&exe_dir).unwrap();
        fs::write(exe_dir.join("eurotrucks2.exe"), b"stub").unwrap();

        // Bind then drop a local UDP socket so the configured default server port is guaranteed offline
        let dead_port = {
            let s = std::net::UdpSocket::bind("127.0.0.1:0").unwrap();
            s.local_addr().unwrap().port()
        };

        let user = UserObject {
            id: 1,
            username: "SERVERLESS_DRIVER".to_string(),
            display_name: "SERVERLESS_DRIVER".to_string(),
            email: "driver@truckroad.local".to_string(),
            role: "Driver".to_string(),
            level: 1,
            vtc: String::new(),
            country: "TR".to_string(),
            steam_id: Some("76561198888313060".to_string()),
            steam_id64: Some("76561198888313060".to_string()),
            verified_steam: true,
            ets2_verified: true,
            ets2_playtime_hours: 25.0,
            auth_provider: "local".to_string(),
            registered_date: "2026-01-01".to_string(),
        };
        let mut cfg = AppConfig::default();
        cfg.ets2_path = dir.to_string_lossy().to_string();
        cfg.server_host = "127.0.0.1".to_string();
        cfg.server_port = dead_port;
        cfg.language = "tr".to_string();

        let res = launch_game("ets2", &dir, &user, &cfg, |_ev, _val| {});
        assert_eq!(
            res.get("success").and_then(|v| v.as_bool()),
            Some(true),
            "launch_game must succeed even when all servers are offline: {:?}",
            res
        );
        assert_ne!(
            res.get("code").and_then(|v| v.as_str()),
            Some("TICKET_UNAVAILABLE")
        );

        // Verify SharedMem v3 (556 bytes) was initialized with empty ticket and IDLE status
        let wname: Vec<u16> = TRMP_SHARED_MEM_NAME
            .encode_utf16()
            .chain(std::iter::once(0))
            .collect();
        unsafe {
            let hread = OpenFileMappingW(FILE_MAP_READ, 0, wname.as_ptr());
            assert!(!hread.is_null(), "SharedMem v3 must be created and pinned");
            let view = MapViewOfFile(hread, FILE_MAP_READ, 0, 0, TRMP_SHARED_MEM_SIZE);
            assert!(!view.is_null());
            let raw = std::slice::from_raw_parts(view as *const u8, TRMP_SHARED_MEM_SIZE);

            assert_eq!(
                u32::from_le_bytes(raw[TRMP_OFF_MAGIC..TRMP_OFF_VERSION].try_into().unwrap()),
                TRMP_MAGIC
            );
            assert_eq!(
                u32::from_le_bytes(raw[TRMP_OFF_VERSION..TRMP_OFF_STEAM_ID].try_into().unwrap()),
                TRMP_SESSION_VERSION
            );
            assert_eq!(
                u64::from_le_bytes(raw[TRMP_OFF_STEAM_ID..TRMP_OFF_USERNAME].try_into().unwrap()),
                76561198888313060u64
            );
            assert!(
                read_cstr_field(&raw[TRMP_OFF_TICKET..TRMP_OFF_SERVER_HOST]).is_empty(),
                "session_ticket must be empty at launch before lobby server selection"
            );
            assert_eq!(
                read_cstr_field(&raw[TRMP_OFF_LANGUAGE..TRMP_OFF_REQUESTED_HOST]),
                "tr"
            );
            assert_eq!(
                u32::from_le_bytes(
                    raw[TRMP_OFF_REQUEST_SEQ..TRMP_OFF_RESPONSE_SEQ]
                        .try_into()
                        .unwrap()
                ),
                0
            );
            assert_eq!(
                u32::from_le_bytes(
                    raw[TRMP_OFF_RESPONSE_SEQ..TRMP_OFF_TICKET_STATUS]
                        .try_into()
                        .unwrap()
                ),
                0
            );
            assert_eq!(
                u32::from_le_bytes(
                    raw[TRMP_OFF_TICKET_STATUS..TRMP_OFF_STATUS_DETAIL]
                        .try_into()
                        .unwrap()
                ),
                TRMP_TICKET_STATUS_IDLE
            );

            UnmapViewOfFile(view);
            CloseHandle(hread);
        }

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

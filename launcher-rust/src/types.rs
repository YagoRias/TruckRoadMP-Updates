use serde::{Deserialize, Serialize};
use std::collections::HashMap;

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct UserObject {
    pub id: u64,
    pub username: String,
    #[serde(rename = "displayName")]
    pub display_name: String,
    pub email: String,
    pub role: String,
    pub level: u32,
    pub vtc: String,
    pub country: String,
    #[serde(rename = "steamId", skip_serializing_if = "Option::is_none")]
    pub steam_id: Option<String>,
    #[serde(rename = "steamId64", skip_serializing_if = "Option::is_none")]
    pub steam_id64: Option<String>,
    #[serde(rename = "verifiedSteam", default)]
    pub verified_steam: bool,
    #[serde(rename = "ets2Verified", default)]
    pub ets2_verified: bool,
    #[serde(rename = "ets2PlaytimeHours", default)]
    pub ets2_playtime_hours: f64,
    #[serde(rename = "authProvider", default = "default_auth_provider")]
    pub auth_provider: String,
    #[serde(rename = "registeredDate")]
    pub registered_date: String,
}

fn default_auth_provider() -> String {
    "local".to_string()
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SessionPayload {
    pub token: String,
    pub user: UserObject,
    #[serde(rename = "loginDate")]
    pub login_date: String,
    #[serde(rename = "expiresAt")]
    pub expires_at: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[allow(dead_code)]
pub struct ClientSessionView {
    pub authenticated: bool,
    pub user: UserObject,
    #[serde(rename = "loginDate")]
    pub login_date: String,
    #[serde(rename = "expiresAt")]
    pub expires_at: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct AccountRecord {
    pub salt_hex: String,
    pub hash_hex: String,
    /// Account identity secret (hex). Used to prove ownership of the account
    /// when requesting a server-signed session ticket. The server holds the
    /// same value, so no signing key ever has to exist on the client side.
    #[serde(default)]
    pub auth_secret: String,
    pub user: UserObject,
}

#[derive(Debug, Clone, Serialize, Deserialize, Default)]
pub struct AccountVault {
    pub users: HashMap<String, AccountRecord>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SteamDetectResult {
    pub detected: bool,
    #[serde(default)]
    pub reason: String,
    #[serde(rename = "steamId64", default)]
    pub steam_id64: String,
    #[serde(rename = "personaName", default)]
    pub persona_name: String,
    #[serde(rename = "accountName", default)]
    pub account_name: String,
    #[serde(rename = "ets2Owned", default)]
    pub ets2_owned: bool,
    #[serde(rename = "ets2Installed", default)]
    pub ets2_installed: bool,
    #[serde(rename = "ets2PlaytimeMinutes", default)]
    pub ets2_playtime_minutes: u64,
    #[serde(rename = "ets2PlaytimeHours", default)]
    pub ets2_playtime_hours: f64,
    #[serde(rename = "hasMinPlaytime", default)]
    pub has_min_playtime: bool,
    #[serde(rename = "isGenuine", default = "default_true")]
    pub is_genuine: bool,
    #[serde(rename = "crackReason", default)]
    pub crack_reason: String,
    #[serde(default)]
    pub hwid: String,
    #[serde(rename = "steamDir", default)]
    pub steam_dir: String,
}

fn default_true() -> bool {
    true
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct AppConfig {
    #[serde(rename = "ets2Path", default = "default_ets2_path")]
    pub ets2_path: String,
    #[serde(rename = "atsPath", skip_serializing_if = "Option::is_none")]
    pub ats_path: Option<String>,
    #[serde(rename = "autoLaunchServer", default = "default_true")]
    pub auto_launch_server: bool,
    #[serde(rename = "selectedGame", default = "default_selected_game")]
    pub selected_game: String,
    #[serde(rename = "launchArgs", default = "default_launch_args")]
    pub launch_args: String,
    #[serde(rename = "atsLaunchArgs", default = "default_ats_launch_args")]
    pub ats_launch_args: String,
    #[serde(rename = "steamValidation", default = "default_true")]
    pub steam_validation: bool,
    #[serde(rename = "soundEffects", default = "default_true")]
    pub sound_effects: bool,
    #[serde(default = "default_sound_volume", rename = "soundVolume")]
    pub sound_volume: f32,
    #[serde(rename = "discordRpc", default = "default_true")]
    pub discord_rpc: bool,
    #[serde(rename = "theme", default = "default_theme")]
    pub theme: String,
    #[serde(rename = "language", default = "default_language")]
    pub language: String,
    #[serde(rename = "closeOnLaunch", default = "default_true")]
    pub close_on_launch: bool,
    #[serde(rename = "seasonEffects", default = "default_true")]
    pub season_effects: bool,
    #[serde(rename = "startWithWindows", default)]
    pub start_with_windows: bool,
    #[serde(rename = "launcherPath", skip_serializing_if = "Option::is_none")]
    pub launcher_path: Option<String>,
    #[serde(rename = "vtcTag", skip_serializing_if = "Option::is_none")]
    pub vtc_tag: Option<String>,
    #[serde(rename = "vtcColor", skip_serializing_if = "Option::is_none")]
    pub vtc_color: Option<String>,
    #[serde(rename = "serverHost", default = "default_server_host")]
    pub server_host: String,
    #[serde(rename = "serverPort", default = "default_server_port")]
    pub server_port: u16,
    #[serde(rename = "authApiUrl", default = "default_auth_api_url")]
    pub auth_api_url: String,
    #[serde(rename = "allowOfflineDevAuth", default = "default_true")]
    pub allow_offline_dev_auth: bool,
}

fn default_theme() -> String {
    "dark".to_string()
}
fn default_ats_launch_args() -> String {
    "-nointro -64bit".to_string()
}

fn default_ets2_path() -> String {
    "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Euro Truck Simulator 2".to_string()
}
fn default_selected_game() -> String {
    "ets2".to_string()
}
fn default_launch_args() -> String {
    "-nointro -unlimitedlog -64bit -mm_max_resource_size 50".to_string()
}
fn default_language() -> String {
    "tr".to_string()
}
fn default_server_host() -> String {
    "olivia.hidencloud.com".to_string()
}
fn default_server_port() -> u16 {
    24699
}
fn default_auth_api_url() -> String {
    "https://api.truckroadmp.com/v1".to_string()
}
fn default_sound_volume() -> f32 {
    0.30
}

impl Default for AppConfig {
    fn default() -> Self {
        Self {
            ets2_path: default_ets2_path(),
            ats_path: None,
            auto_launch_server: true,
            selected_game: default_selected_game(),
            launch_args: default_launch_args(),
            ats_launch_args: default_ats_launch_args(),
            steam_validation: true,
            sound_effects: true,
            sound_volume: default_sound_volume(),
            discord_rpc: true,
            theme: default_theme(),
            language: default_language(),
            close_on_launch: true,
            season_effects: true,
            start_with_windows: false,
            launcher_path: Some("D:\\TruckRoadMP".to_string()),
            vtc_tag: Some("[TRMP]".to_string()),
            vtc_color: Some("#38bdf8".to_string()),
            server_host: default_server_host(),
            server_port: default_server_port(),
            auth_api_url: default_auth_api_url(),
            allow_offline_dev_auth: true,
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DriverStats {
    #[serde(rename = "todaySeconds", default)]
    pub today_seconds: u64,
    #[serde(rename = "weekSeconds", default)]
    pub week_seconds: u64,
    #[serde(rename = "monthSeconds", default)]
    pub month_seconds: u64,
    #[serde(rename = "totalSeconds", default)]
    pub total_seconds: u64,
    #[serde(rename = "sessionDistanceKm", default)]
    pub session_distance_km: f64,
    #[serde(rename = "monthDistanceKm", default)]
    pub month_distance_km: f64,
    #[serde(rename = "totalDistanceKm", default)]
    pub total_distance_km: f64,
    #[serde(rename = "completedDeliveries", default)]
    pub completed_deliveries: u64,
    #[serde(rename = "totalEarningsEuro", default)]
    pub total_earnings_euro: f64,
    #[serde(rename = "totalIncomeEur", default)]
    pub total_income_eur: f64,
    #[serde(rename = "isDriving", default)]
    pub is_driving: bool,
    #[serde(rename = "lastDay", default)]
    pub last_day: String,
    #[serde(rename = "lastWeek", default)]
    pub last_week: String,
    #[serde(rename = "lastMonth", default)]
    pub last_month: String,
}

impl Default for DriverStats {
    fn default() -> Self {
        Self {
            today_seconds: 0,
            week_seconds: 0,
            month_seconds: 0,
            total_seconds: 0,
            session_distance_km: 0.0,
            month_distance_km: 0.0,
            total_distance_km: 0.0,
            completed_deliveries: 0,
            total_earnings_euro: 0.0,
            total_income_eur: 0.0,
            is_driving: false,
            last_day: String::new(),
            last_week: String::new(),
            last_month: String::new(),
        }
    }
}

pub fn get_driver_stats_path() -> std::path::PathBuf {
    if let Ok(appdata) = std::env::var("APPDATA") {
        let p1 = std::path::PathBuf::from(&appdata).join("truckroad-launcher").join("truckroad_driver_stats.json");
        if p1.exists() {
            return p1;
        }
        let p2 = std::path::PathBuf::from(&appdata).join("TruckRoadMP").join("truckroad_driver_stats.json");
        if p2.exists() {
            return p2;
        }
        return p1;
    }
    std::path::PathBuf::from("truckroad_driver_stats.json")
}

/// Local date keys for the day / week / month rollover of the takograph.
/// Returns (day, week, month). The week key is the epoch day of the week's
/// Monday, the month key is "YYYY-MM".
#[cfg(windows)]
#[repr(C)]
struct WinSystemTime {
    w_year: u16,
    w_month: u16,
    w_day_of_week: u16,
    w_day: u16,
    w_hour: u16,
    w_minute: u16,
    w_second: u16,
    w_milliseconds: u16,
}

#[cfg(windows)]
extern "system" {
    fn GetLocalTime(lp_system_time: *mut WinSystemTime);
}

/// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm).
fn days_from_civil(y: i64, m: i64, d: i64) -> i64 {
    let y = if m <= 2 { y - 1 } else { y };
    let era = if y >= 0 { y } else { y - 399 } / 400;
    let yoe = y - era * 400; // [0, 399]
    let mp = (m + 9) % 12; // [0, 11]
    let doy = (153 * mp + 2) / 5 + d - 1; // [0, 365]
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    era * 146097 + doe - 719468
}

/// Civil date for a day count since 1970-01-01 (inverse of days_from_civil).
fn civil_from_days(z: i64) -> (i64, i64, i64) {
    let z = z + 719468;
    let era = if z >= 0 { z } else { z - 146096 } / 146097;
    let doe = z - era * 146097; // [0, 146096]
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; // [0, 399]
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100); // [0, 365]
    let mp = (5 * doy + 2) / 153; // [0, 11]
    let d = doy - (153 * mp + 2) / 5 + 1; // [1, 31]
    let m = if mp < 10 { mp + 3 } else { mp - 9 }; // [1, 12]
    let y = if m <= 2 { y + 1 } else { y };
    (y, m, d)
}

/// ISO weekday of an epoch day (1 = Monday .. 7 = Sunday). 1970-01-01 was a Thursday.
fn iso_weekday_from_epoch_day(epoch_day: i64) -> i64 {
    ((epoch_day + 3).rem_euclid(7)) + 1
}

/// (day, week, month) keys of the current local date.
///
/// The week key uses the "YYYY-Www" format of the Electron launcher so both
/// launcher variants can share the same statistics file.
pub fn local_date_keys() -> (String, String, String) {
    #[cfg(windows)]
    unsafe {
        let mut st = WinSystemTime {
            w_year: 0,
            w_month: 0,
            w_day_of_week: 0,
            w_day: 0,
            w_hour: 0,
            w_minute: 0,
            w_second: 0,
            w_milliseconds: 0,
        };
        GetLocalTime(&mut st);
        let y = st.w_year as i64;
        let m = st.w_month as i64;
        let d = st.w_day as i64;
        let epoch_day = days_from_civil(y, m, d);
        let iso = iso_weekday_from_epoch_day(epoch_day); // 1 = Monday .. 7 = Sunday

        // The Thursday of the current week decides the week number.
        let thursday = epoch_day + (4 - iso);
        let (ty, _, _) = civil_from_days(thursday);
        let jan4 = days_from_civil(ty, 1, 4);
        let jan4_iso = iso_weekday_from_epoch_day(jan4);
        let week = (thursday - jan4 - 3 + (jan4_iso - 1)) / 7;

        (
            format!("{:04}-{:02}-{:02}", y, m, d),
            format!("{}-W{:02}", ty, week),
            format!("{:04}-{:02}", y, m),
        )
    }
    #[cfg(not(windows))]
    {
        ("1970-01-01".to_string(), "1970-W01".to_string(), "1970-01".to_string())
    }
}

pub fn load_driver_stats() -> DriverStats {
    let path = get_driver_stats_path();
    let mut stats = DriverStats::default();
    if path.exists() {
        if let Ok(content) = std::fs::read_to_string(&path) {
            if let Ok(loaded) = serde_json::from_str::<DriverStats>(&content) {
                stats = loaded;
            }
        }
    }

    // Rollover: today / week / month counters are per period. Without this the
    // values kept growing forever and the takograph showed wrong numbers.
    let (day, week, month) = local_date_keys();
    if stats.last_day != day {
        stats.last_day = day;
        stats.today_seconds = 0;
    }
    if stats.last_week != week {
        stats.last_week = week;
        stats.week_seconds = 0;
    }
    if stats.last_month != month {
        stats.last_month = month;
        stats.month_seconds = 0;
        stats.month_distance_km = 0.0;
    }

    stats
}

pub fn save_driver_stats(stats: &DriverStats) {
    let path = get_driver_stats_path();
    if let Some(parent) = path.parent() {
        let _ = std::fs::create_dir_all(parent);
    }
    if let Ok(json) = serde_json::to_string_pretty(stats) {
        let _ = std::fs::write(&path, json);
    }
}

#[cfg(windows)]
pub fn open_external_url(url: &str) {
    #[link(name = "shell32")]
    extern "system" {
        fn ShellExecuteW(
            hwnd: *mut std::ffi::c_void,
            lpOperation: *const u16,
            lpFile: *const u16,
            lpParameters: *const u16,
            lpDirectory: *const u16,
            nShowCmd: i32,
        ) -> *mut std::ffi::c_void;
    }
    let op: Vec<u16> = "open\0".encode_utf16().collect();
    let target: Vec<u16> = format!("{}\0", url).encode_utf16().collect();
    unsafe {
        ShellExecuteW(
            std::ptr::null_mut(),
            op.as_ptr(),
            target.as_ptr(),
            std::ptr::null(),
            std::ptr::null(),
            1,
        );
    }
}

#[cfg(not(windows))]
pub fn open_external_url(url: &str) {
    let _ = std::process::Command::new("xdg-open").arg(url).spawn();
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ModClassification {
    pub label: String,
    pub status: String, // "safe", "warning", "banned"
    #[serde(rename = "isBanned")]
    pub is_banned: bool,
    pub desc: String,
    #[serde(rename = "isMandatory", default)]
    pub is_mandatory: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct InstalledModInfo {
    pub name: String,
    pub filename: String,
    #[serde(rename = "sizeBytes")]
    pub size_bytes: u64,
    #[serde(rename = "modifiedTime")]
    pub modified_time: String,
    pub path: String,
    pub classification: ModClassification,
    #[serde(rename = "isDisabled", default)]
    pub is_disabled: bool,
}

#[derive(Debug, Deserialize)]
pub struct IpcEnvelope {
    #[serde(default)]
    pub id: u64,
    pub cmd: String,
    #[serde(default)]
    pub args: serde_json::Value,
}

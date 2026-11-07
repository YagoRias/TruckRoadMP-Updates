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
    #[serde(rename = "steamValidation", default = "default_true")]
    pub steam_validation: bool,
    #[serde(rename = "soundEffects", default = "default_true")]
    pub sound_effects: bool,
    #[serde(rename = "discordRpc", default = "default_true")]
    pub discord_rpc: bool,
    #[serde(rename = "language", default = "default_language")]
    pub language: String,
    #[serde(rename = "serverHost", default = "default_server_host")]
    pub server_host: String,
    #[serde(rename = "serverPort", default = "default_server_port")]
    pub server_port: u16,
    #[serde(rename = "authApiUrl", default = "default_auth_api_url")]
    pub auth_api_url: String,
    #[serde(rename = "allowOfflineDevAuth", default = "default_true")]
    pub allow_offline_dev_auth: bool,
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

impl Default for AppConfig {
    fn default() -> Self {
        Self {
            ets2_path: default_ets2_path(),
            ats_path: None,
            auto_launch_server: true,
            selected_game: default_selected_game(),
            launch_args: default_launch_args(),
            steam_validation: true,
            sound_effects: true,
            discord_rpc: true,
            language: default_language(),
            server_host: default_server_host(),
            server_port: default_server_port(),
            auth_api_url: default_auth_api_url(),
            allow_offline_dev_auth: true,
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DriverStats {
    #[serde(rename = "sessionDistanceKm")]
    pub session_distance_km: f64,
    #[serde(rename = "totalDistanceKm")]
    pub total_distance_km: f64,
    #[serde(rename = "completedDeliveries")]
    pub completed_deliveries: u64,
    #[serde(rename = "totalIncomeEur")]
    pub total_income_eur: f64,
    #[serde(rename = "isDriving")]
    pub is_driving: bool,
}

impl Default for DriverStats {
    fn default() -> Self {
        Self {
            session_distance_km: 0.0,
            total_distance_km: 12450.5,
            completed_deliveries: 48,
            total_income_eur: 185400.0,
            is_driving: false,
        }
    }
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
}

#[derive(Debug, Deserialize)]
pub struct IpcEnvelope {
    #[serde(default)]
    pub id: u64,
    pub cmd: String,
    #[serde(default)]
    pub args: serde_json::Value,
}

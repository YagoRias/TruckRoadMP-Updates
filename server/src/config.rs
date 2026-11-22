use std::path::{Path, PathBuf};

#[derive(Debug, Clone)]
pub struct ServerConfig {
    pub bind_address: String,
    pub server_name: String,
    pub max_players: usize,
    pub tick_rate_hz: u8,
    pub max_speed_kph: f64,
    pub aoi_radius_m: f32,
    pub aoi_ring1_radius_m: f32,
    pub aoi_ring2_radius_m: f32,
    pub aoi_ring2_hz: u8,
    pub aoi_ring3_hz: u8,
    pub timeout_seconds: u64,
    pub data_dir: PathBuf,
    pub ai_traffic_enabled: bool,
}

pub fn parse_ai_traffic_flag(raw: &str) -> Option<bool> {
    match raw.trim().to_ascii_lowercase().as_str() {
        "0" | "false" | "no" | "off" => Some(false),
        "1" | "true" | "yes" | "on" => Some(true),
        _ => None,
    }
}

impl ServerConfig {
    pub fn from_env_and_args() -> Self {
        let mut cfg = Self::default();

        let args: Vec<String> = std::env::args().collect();
        if args.len() > 1 {
            cfg.apply_args(&args[1..]);
        }

        cfg
    }

    pub fn apply_args<S: AsRef<str>>(&mut self, args: &[S]) {
        let mut i = 0;
        while i < args.len() {
            let arg = args[i].as_ref();
            match arg {
                "--port" | "-p" if i + 1 < args.len() => {
                    self.bind_address = format!("0.0.0.0:{}", args[i + 1].as_ref());
                    i += 1;
                }
                "--bind" | "-b" if i + 1 < args.len() => {
                    self.bind_address = args[i + 1].as_ref().to_string();
                    i += 1;
                }
                "--name" | "-n" if i + 1 < args.len() => {
                    self.server_name = args[i + 1].as_ref().to_string();
                    i += 1;
                }
                "--tick-rate" | "-t" if i + 1 < args.len() => {
                    if let Ok(hz) = args[i + 1].as_ref().parse::<u8>() {
                        if hz >= 10 && hz <= 128 {
                            self.tick_rate_hz = hz;
                        }
                    }
                    i += 1;
                }
                "--speed-limit" | "--max-speed" | "-s" if i + 1 < args.len() => {
                    if let Ok(spd) = args[i + 1].as_ref().parse::<f64>() {
                        if spd >= 50.0 && spd <= 300.0 {
                            self.max_speed_kph = spd;
                        }
                    }
                    i += 1;
                }
                "--aoi" | "--aoi-radius" if i + 1 < args.len() => {
                    if let Ok(r) = args[i + 1].as_ref().parse::<f32>() {
                        if r >= 100.0 && r <= 2000.0 {
                            self.aoi_radius_m = r;
                        }
                    }
                    i += 1;
                }
                "--data-dir" | "-d" if i + 1 < args.len() => {
                    let dir = args[i + 1].as_ref().trim();
                    if !dir.is_empty() {
                        self.data_dir = PathBuf::from(dir);
                    }
                    i += 1;
                }
                s if s.starts_with("--data-dir=") => {
                    let dir = s["--data-dir=".len()..].trim();
                    if !dir.is_empty() {
                        self.data_dir = PathBuf::from(dir);
                    }
                }
                "--no-ai" => {
                    self.ai_traffic_enabled = false;
                }
                "--ai" => {
                    self.ai_traffic_enabled = true;
                }
                _ => {}
            }
            i += 1;
        }
    }

    pub fn ensure_data_dir(&self) -> std::io::Result<()> {
        if !self.data_dir.as_os_str().is_empty() {
            std::fs::create_dir_all(&self.data_dir)?;
        }
        Ok(())
    }

    pub fn data_file_path(&self, file_name: &str) -> PathBuf {
        if self.data_dir.as_os_str().is_empty() || self.data_dir == Path::new(".") {
            PathBuf::from(file_name)
        } else {
            self.data_dir.join(file_name)
        }
    }

    pub fn server_key_path(&self) -> PathBuf {
        if let Ok(env_key) = std::env::var("TRMP_SERVER_KEY_FILE") {
            let trimmed = env_key.trim();
            if !trimmed.is_empty() {
                let p = PathBuf::from(trimmed);
                if p.is_absolute() {
                    return p;
                }
                return self.data_file_path(trimmed);
            }
        }
        self.data_file_path("trump_server.key")
    }
}

pub const DEFAULT_SERVER_PORT: &str = "24699";

pub fn resolve_bind_address(
    server_port: Option<&str>,
    port: Option<&str>,
    bind_address: Option<&str>,
) -> String {
    if let Some(addr) = bind_address.map(str::trim).filter(|s| !s.is_empty()) {
        return addr.to_string();
    }
    let chosen_port = server_port
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .or_else(|| port.map(str::trim).filter(|s| !s.is_empty()))
        .unwrap_or(DEFAULT_SERVER_PORT);
    format!("0.0.0.0:{}", chosen_port)
}

impl Default for ServerConfig {
    fn default() -> Self {
        let env_server_port = std::env::var("SERVER_PORT").ok();
        let env_port = std::env::var("PORT").ok();
        let env_bind_address = std::env::var("BIND_ADDRESS").ok();
        let bind_address = resolve_bind_address(
            env_server_port.as_deref(),
            env_port.as_deref(),
            env_bind_address.as_deref(),
        );

        let server_name = std::env::var("SERVER_NAME")
            .unwrap_or_else(|_| "TruckRoadMP Dedicated Server #1".to_string());

        let tick_rate_hz = std::env::var("TICK_RATE")
            .ok()
            .and_then(|s| s.parse::<u8>().ok())
            .filter(|&hz| hz >= 10 && hz <= 128)
            .unwrap_or(60); // 60 ticks per second (16.6ms - E-Sport ultra-smooth simulation)

        let max_speed_kph = std::env::var("SPEED_LIMIT")
            .or_else(|_| std::env::var("MAX_SPEED_KPH"))
            .ok()
            .and_then(|s| s.parse::<f64>().ok())
            .filter(|&spd| spd >= 50.0 && spd <= 300.0)
            .unwrap_or(130.0); // 130 km/s speed limit

        let aoi_radius_m = std::env::var("AOI_RADIUS")
            .ok()
            .and_then(|s| s.parse::<f32>().ok())
            .filter(|&r| r >= 100.0 && r <= 2000.0)
            .unwrap_or(500.0); // 500 meters simulation bubble (TruckersMP standard)

        let aoi_ring1_radius_m = std::env::var("AOI_RING1_RADIUS")
            .ok()
            .and_then(|s| s.parse::<f32>().ok())
            .filter(|&r| r >= 25.0 && r <= aoi_radius_m)
            .unwrap_or(150.0f32.min(aoi_radius_m));

        let aoi_ring2_radius_m = std::env::var("AOI_RING2_RADIUS")
            .ok()
            .and_then(|s| s.parse::<f32>().ok())
            .filter(|&r| r >= aoi_ring1_radius_m && r <= aoi_radius_m)
            .unwrap_or(350.0f32.min(aoi_radius_m).max(aoi_ring1_radius_m));

        let aoi_ring2_hz = std::env::var("AOI_RING2_HZ")
            .ok()
            .and_then(|s| s.parse::<u8>().ok())
            .filter(|&hz| hz >= 1 && hz <= tick_rate_hz)
            .unwrap_or(15);

        let aoi_ring3_hz = std::env::var("AOI_RING3_HZ")
            .ok()
            .and_then(|s| s.parse::<u8>().ok())
            .filter(|&hz| hz >= 1 && hz <= aoi_ring2_hz)
            .unwrap_or(5);

        let data_dir = std::env::var("TRMP_DATA_DIR")
            .ok()
            .map(|s| s.trim().to_string())
            .filter(|s| !s.is_empty())
            .map(PathBuf::from)
            .unwrap_or_else(|| PathBuf::from("."));

        let ai_traffic_enabled = std::env::var("TRMP_AI_TRAFFIC")
            .ok()
            .and_then(|s| parse_ai_traffic_flag(&s))
            .unwrap_or(true);

        Self {
            bind_address,
            server_name,
            max_players: 128,
            tick_rate_hz,
            max_speed_kph,
            aoi_radius_m,
            aoi_ring1_radius_m,
            aoi_ring2_radius_m,
            aoi_ring2_hz,
            aoi_ring3_hz,
            timeout_seconds: 60,
            data_dir,
            ai_traffic_enabled,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_default_aoi_radius_is_500m() {
        let cfg = ServerConfig::default();
        assert_eq!(cfg.aoi_radius_m, 500.0);
        assert_eq!(cfg.aoi_ring1_radius_m, 150.0);
        assert_eq!(cfg.aoi_ring2_radius_m, 350.0);
        assert_eq!(cfg.aoi_ring2_hz, 15);
        assert_eq!(cfg.aoi_ring3_hz, 5);
    }

    #[test]
    fn test_proximity_threshold_500m() {
        let max_dist = 500.0f64;
        let max_sq = max_dist * max_dist;

        // Player at 499m is within 500m
        let dx_close = 499.0f64;
        let dz_close = 0.0f64;
        assert!(dx_close * dx_close + dz_close * dz_close <= max_sq);

        // Player at 500.0m is within 500m
        let dx_exact = 500.0f64;
        let dz_exact = 0.0f64;
        assert!(dx_exact * dx_exact + dz_exact * dz_exact <= max_sq);

        // Player at 501m is outside 500m
        let dx_far = 501.0f64;
        let dz_far = 0.0f64;
        assert!(dx_far * dx_far + dz_far * dz_far > max_sq);
    }

    #[test]
    fn test_data_dir_and_ai_traffic_cli_and_env_parsing() {
        assert_eq!(parse_ai_traffic_flag("0"), Some(false));
        assert_eq!(parse_ai_traffic_flag("false"), Some(false));
        assert_eq!(parse_ai_traffic_flag("NO"), Some(false));
        assert_eq!(parse_ai_traffic_flag("Off"), Some(false));
        assert_eq!(parse_ai_traffic_flag("1"), Some(true));
        assert_eq!(parse_ai_traffic_flag("true"), Some(true));
        assert_eq!(parse_ai_traffic_flag("YES"), Some(true));
        assert_eq!(parse_ai_traffic_flag("on"), Some(true));
        assert_eq!(parse_ai_traffic_flag("invalid"), None);

        let mut cfg = ServerConfig::default();
        assert!(cfg.ai_traffic_enabled);
        assert_eq!(cfg.data_file_path("accounts.json"), PathBuf::from("accounts.json"));

        cfg.apply_args(&["--data-dir", "instances/s1", "--no-ai", "--port", "24701", "--name", "Europe 1"]);
        assert_eq!(cfg.data_dir, PathBuf::from("instances/s1"));
        assert!(!cfg.ai_traffic_enabled);
        assert_eq!(cfg.bind_address, "0.0.0.0:24701");
        assert_eq!(cfg.server_name, "Europe 1");
        assert_eq!(
            cfg.data_file_path("accounts.json"),
            PathBuf::from("instances/s1").join("accounts.json")
        );
        assert_eq!(
            cfg.data_file_path("bans_and_roles.json"),
            PathBuf::from("instances/s1").join("bans_and_roles.json")
        );

        // Short flag -d and --ai override back to true
        cfg.apply_args(&["-d", "instances/s2", "--ai"]);
        assert_eq!(cfg.data_dir, PathBuf::from("instances/s2"));
        assert!(cfg.ai_traffic_enabled);

        // --data-dir=<path> equals syntax
        cfg.apply_args(&["--data-dir=instances/s3", "--no-ai"]);
        assert_eq!(cfg.data_dir, PathBuf::from("instances/s3"));
        assert!(!cfg.ai_traffic_enabled);
    }

    #[test]
    fn test_default_bind_address_is_24699_and_overrides_work() {
        // Pure env/default resolution checks (immune to parallel test env races)
        assert_eq!(resolve_bind_address(None, None, None), "0.0.0.0:24699");
        assert_eq!(resolve_bind_address(Some(""), Some("  "), None), "0.0.0.0:24699");
        assert_eq!(resolve_bind_address(Some("7777"), None, None), "0.0.0.0:7777");
        assert_eq!(resolve_bind_address(None, Some("24700"), None), "0.0.0.0:24700");
        assert_eq!(resolve_bind_address(Some("24701"), Some("7777"), None), "0.0.0.0:24701");
        assert_eq!(
            resolve_bind_address(Some("24701"), Some("7777"), Some("127.0.0.1:24800")),
            "127.0.0.1:24800"
        );

        // Default config binds 0.0.0.0:24699 when no env override is active
        let mut cfg = ServerConfig::default();
        if std::env::var("SERVER_PORT").is_err()
            && std::env::var("PORT").is_err()
            && std::env::var("BIND_ADDRESS").is_err()
        {
            assert_eq!(cfg.bind_address, "0.0.0.0:24699");
        }

        // CLI --port / -p / --bind overrides still work cleanly
        cfg.apply_args(&["--port", "7777"]);
        assert_eq!(cfg.bind_address, "0.0.0.0:7777");

        cfg.apply_args(&["-p", "24705"]);
        assert_eq!(cfg.bind_address, "0.0.0.0:24705");

        cfg.apply_args(&["--bind", "127.0.0.1:24699"]);
        assert_eq!(cfg.bind_address, "127.0.0.1:24699");
    }
}

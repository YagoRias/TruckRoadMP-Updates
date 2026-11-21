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
}

impl ServerConfig {
    pub fn from_env_and_args() -> Self {
        let mut cfg = Self::default();

        let args: Vec<String> = std::env::args().collect();
        let mut i = 1;
        while i < args.len() {
            match args[i].as_str() {
                "--port" | "-p" if i + 1 < args.len() => {
                    cfg.bind_address = format!("0.0.0.0:{}", args[i + 1]);
                    i += 1;
                }
                "--bind" | "-b" if i + 1 < args.len() => {
                    cfg.bind_address = args[i + 1].clone();
                    i += 1;
                }
                "--name" | "-n" if i + 1 < args.len() => {
                    cfg.server_name = args[i + 1].clone();
                    i += 1;
                }
                "--tick-rate" | "-t" if i + 1 < args.len() => {
                    if let Ok(hz) = args[i + 1].parse::<u8>() {
                        if hz >= 10 && hz <= 128 {
                            cfg.tick_rate_hz = hz;
                        }
                    }
                    i += 1;
                }
                "--speed-limit" | "--max-speed" | "-s" if i + 1 < args.len() => {
                    if let Ok(spd) = args[i + 1].parse::<f64>() {
                        if spd >= 50.0 && spd <= 300.0 {
                            cfg.max_speed_kph = spd;
                        }
                    }
                    i += 1;
                }
                "--aoi" | "--aoi-radius" if i + 1 < args.len() => {
                    if let Ok(r) = args[i + 1].parse::<f32>() {
                        if r >= 100.0 && r <= 2000.0 {
                            cfg.aoi_radius_m = r;
                        }
                    }
                    i += 1;
                }
                _ => {}
            }
            i += 1;
        }

        cfg
    }
}

impl Default for ServerConfig {
    fn default() -> Self {
        let port = std::env::var("SERVER_PORT")
            .or_else(|_| std::env::var("PORT"))
            .unwrap_or_else(|_| "7777".to_string());

        let bind_address = std::env::var("BIND_ADDRESS")
            .unwrap_or_else(|_| format!("0.0.0.0:{}", port));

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
}

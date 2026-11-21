//! server/src/regional_weather.rs
//!
//! Server-Authoritative 2D Deterministic Regional Weather (Moving Storm Cells).
//! Implements `docs/ROAD_EVENTS_DESIGN.md` §6.1–§6.3 and broadcasts `0x16 RegionalWeatherSync`.

use std::f64::consts::PI;

use truckroad_shared::{
    PacketType, RegionalWeatherSyncPacket, StormCellNet, MAGIC_HEADER, MAX_ACTIVE_STORM_CELLS,
    REGIONAL_WEATHER_FLAG_ACTIVE,
};

/// Smooth fade-in at spawn and fade-out before expiry (60 seconds).
pub const STORM_FADE_MS: u64 = 60_000;

/// Default minimum wet-road traction floor (68% => 0.68).
pub const DEFAULT_WET_GRIP_FLOOR: u8 = 68;

/// Default ambient storm cells maintained across the map when auto-spawn is active.
pub const DEFAULT_AMBIENT_STORM_CELLS: usize = 3;

/// Default manual `/storm spawn` parameters.
pub const DEFAULT_MANUAL_RADIUS_M: f32 = 12_000.0;
pub const DEFAULT_MANUAL_INTENSITY: f32 = 0.85;
pub const DEFAULT_MANUAL_TTL_SEC: u32 = 900;

/// Evaluates the temporal fade-in / fade-out envelope `E_i(t) in [0, 1]` for a storm cell.
pub fn evaluate_cell_envelope(spawn_epoch_ms: u64, lifetime_ms: u32, t_ms: u64) -> f64 {
    if lifetime_ms == 0 || t_ms < spawn_epoch_ms {
        return 0.0;
    }
    let age_ms = t_ms - spawn_epoch_ms;
    let life_u64 = lifetime_ms as u64;
    if age_ms >= life_u64 {
        return 0.0;
    }
    let fade = (STORM_FADE_MS as f64).min((life_u64 as f64) * 0.5).max(1.0);
    let ramp_in = ((age_ms as f64) / fade).clamp(0.0, 1.0);
    let rem_ms = life_u64 - age_ms;
    let ramp_out = ((rem_ms as f64) / fade).clamp(0.0, 1.0);
    ramp_in.min(ramp_out)
}

/// Evaluates the instantaneous 2D center `(cx, cz)` of a storm cell at `t_ms`.
pub fn evaluate_cell_center(cell: &StormCellNet, t_ms: u64) -> (f64, f64) {
    let spawn = cell.spawn_epoch_ms;
    let dt_s = if t_ms >= spawn {
        (t_ms - spawn) as f64 / 1000.0
    } else {
        0.0
    };
    let ox = cell.origin_x;
    let oz = cell.origin_z;
    let vx = cell.vel_x_mps as f64;
    let vz = cell.vel_z_mps as f64;
    (ox + vx * dt_s, oz + vz * dt_s)
}

/// Evaluates the C1-smooth raised-cosine radial kernel `K_i(d)` from ROAD_EVENTS_DESIGN.md §6.1.
pub fn evaluate_raised_cosine_kernel(dist_m: f64, core_radius_m: f64, outer_radius_m: f64) -> f64 {
    if !dist_m.is_finite() || !core_radius_m.is_finite() || !outer_radius_m.is_finite() {
        return 0.0;
    }
    if outer_radius_m <= 0.0 || core_radius_m <= 0.0 {
        return 0.0;
    }
    if dist_m <= core_radius_m {
        return 1.0;
    }
    if dist_m >= outer_radius_m || outer_radius_m <= core_radius_m {
        return 0.0;
    }
    let u = (dist_m - core_radius_m) / (outer_radius_m - core_radius_m);
    0.5 * (1.0 + (PI * u).cos())
}

/// Evaluates the deterministic contribution of a single storm cell at `(px, pz, t_ms)`.
pub fn evaluate_storm_cell_intensity(cell: &StormCellNet, px: f64, pz: f64, t_ms: u64) -> f64 {
    if !cell.is_valid() || !px.is_finite() || !pz.is_finite() {
        return 0.0;
    }
    let spawn = cell.spawn_epoch_ms;
    let life = cell.lifetime_ms;
    let env = evaluate_cell_envelope(spawn, life, t_ms);
    if env <= 0.0 {
        return 0.0;
    }
    let (cx, cz) = evaluate_cell_center(cell, t_ms);
    let dx = px - cx;
    let dz = pz - cz;
    let dist = (dx * dx + dz * dz).sqrt();
    let r_core = cell.core_radius_m as f64;
    let r_outer = cell.radius_m as f64;
    let peak = (cell.peak_intensity as f64).clamp(0.0, 1.0);
    let k = evaluate_raised_cosine_kernel(dist, r_core, r_outer);
    peak * env * k
}

/// Evaluates the total deterministic regional rain intensity `I(p, t) in [0.0, 1.0]`.
pub fn evaluate_regional_rain_intensity(cells: &[StormCellNet], px: f64, pz: f64, t_ms: u64) -> f32 {
    let mut total = 0.0f64;
    for cell in cells.iter().take(MAX_ACTIVE_STORM_CELLS) {
        total += evaluate_storm_cell_intensity(cell, px, pz, t_ms);
    }
    total.clamp(0.0, 1.0) as f32
}

/// Computes fair wet-road grip fraction (`[floor/100, 1.0]`) from surface wetness `W in [0, 1]`.
#[allow(dead_code)]
pub fn compute_wet_grip(surface_wetness: f32, wet_grip_floor_pct: u8) -> f32 {
    let w = surface_wetness.clamp(0.0, 1.0);
    let floor = (wet_grip_floor_pct.min(100) as f32) / 100.0;
    (1.0 - 0.32 * w).clamp(floor, 1.0)
}

#[derive(Debug, Clone, PartialEq)]
pub enum StormCommand {
    Spawn {
        explicit_xz: Option<(f64, f64)>,
        radius_m: f32,
        intensity: f32,
        ttl_sec: u32,
    },
    ClearAll,
    ClearId(u32),
    List,
    Auto(bool),
}

/// Parses `/storm` chat commands:
/// - `/storm spawn [radius_m] [intensity] [ttl_sec]`
/// - `/storm spawn <x> <z> [radius_m] [intensity] [ttl_sec]`
/// - `/storm clear [cell_id|all]`
/// - `/storm list`
/// - `/storm auto <on|off>`
pub fn parse_storm_command(input: &str) -> Option<StormCommand> {
    let trimmed = input.trim();
    let mut parts = trimmed.split_whitespace();
    let head = parts.next()?.to_ascii_lowercase();
    if head != "/storm" && head != "/firtina" {
        return None;
    }

    let sub = parts.next().unwrap_or("list").to_ascii_lowercase();
    match sub.as_str() {
        "list" | "ls" | "status" => Some(StormCommand::List),
        "clear" | "temizle" | "stop" => {
            match parts.next() {
                None => Some(StormCommand::ClearAll),
                Some(arg) if arg.eq_ignore_ascii_case("all") || arg.eq_ignore_ascii_case("hepsi") => {
                    Some(StormCommand::ClearAll)
                }
                Some(arg) => arg.parse::<u32>().ok().map(StormCommand::ClearId),
            }
        }
        "auto" => {
            let arg = parts.next()?.to_ascii_lowercase();
            let enable = matches!(arg.as_str(), "1" | "on" | "ac" | "true" | "aktif");
            Some(StormCommand::Auto(enable))
        }
        "spawn" | "add" | "olustur" => {
            let args: Vec<&str> = parts.collect();
            let mut explicit_xz = None;
            let mut radius_m = DEFAULT_MANUAL_RADIUS_M;
            let mut intensity = DEFAULT_MANUAL_INTENSITY;
            let mut ttl_sec = DEFAULT_MANUAL_TTL_SEC;

            // Optional `<x> <z>` if >= 2 args and 2nd arg looks like a coordinate (abs > 1.5)
            // OR explicit `here` keyword skipped cleanly.
            let mut idx = 0usize;
            if args.first().map(|s| s.eq_ignore_ascii_case("here")).unwrap_or(false) {
                idx = 1;
            } else if args.len() >= 2 {
                if let (Ok(a0), Ok(a1)) = (args[0].parse::<f64>(), args[1].parse::<f64>()) {
                    // Heuristic: if second number is outside (0..=1.0] intensity range, treat as (x, z) coords
                    if a1 < 0.0 || a1 > 1.0 {
                        if a0.is_finite() && a1.is_finite() && a0.abs() <= 2_000_000.0 && a1.abs() <= 2_000_000.0 {
                            explicit_xz = Some((a0, a1));
                            idx = 2;
                        }
                    }
                }
            }

            if idx < args.len() {
                if let Ok(r) = args[idx].parse::<f32>() {
                    if r.is_finite() {
                        radius_m = r.clamp(1_000.0, 50_000.0);
                    }
                }
                idx += 1;
            }
            if idx < args.len() {
                if let Ok(inten) = args[idx].parse::<f32>() {
                    if inten.is_finite() {
                        intensity = inten.clamp(0.1, 1.0);
                    }
                }
                idx += 1;
            }
            if idx < args.len() {
                if let Ok(ttl) = args[idx].parse::<u32>() {
                    ttl_sec = ttl.clamp(30, 7200);
                }
            }

            Some(StormCommand::Spawn {
                explicit_xz,
                radius_m,
                intensity,
                ttl_sec,
            })
        }
        _ => None,
    }
}

pub struct RegionalWeatherManager {
    cells: Vec<StormCellNet>,
    next_cell_id: u32,
    sequence: u32,
    prng_state: u64,
    enabled: bool,
    auto_spawn_enabled: bool,
    target_ambient_cells: usize,
    auto_spawn_paused_until_ms: u64,
    global_override_until_ms: u64,
    wet_grip_floor: u8,
    dirty: bool,
}

impl RegionalWeatherManager {
    pub fn new(seed: u64) -> Self {
        Self {
            cells: Vec::with_capacity(MAX_ACTIVE_STORM_CELLS),
            next_cell_id: 1,
            sequence: 0,
            prng_state: if seed == 0 { 0x5452_4D50_5758_0001 } else { seed },
            enabled: true,
            auto_spawn_enabled: true,
            target_ambient_cells: DEFAULT_AMBIENT_STORM_CELLS,
            auto_spawn_paused_until_ms: 0,
            global_override_until_ms: 0,
            wet_grip_floor: DEFAULT_WET_GRIP_FLOOR,
            dirty: true,
        }
    }

    fn next_u64(&mut self) -> u64 {
        let mut x = self.prng_state;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        self.prng_state = x;
        x
    }

    fn next_f64_unit(&mut self) -> f64 {
        ((self.next_u64() >> 11) as f64) / ((1u64 << 53) as f64)
    }

    fn next_range(&mut self, lo: f64, hi: f64) -> f64 {
        lo + (hi - lo) * self.next_f64_unit()
    }

    pub fn is_regional_active(&self, now_ms: u64) -> bool {
        self.enabled && now_ms >= self.global_override_until_ms
    }

    pub fn set_global_weather_override(&mut self, now_ms: u64, duration_ms: u64) {
        self.global_override_until_ms = now_ms.saturating_add(duration_ms);
        self.dirty = true;
    }

    pub fn clear_global_weather_override(&mut self) {
        self.global_override_until_ms = 0;
        self.enabled = true;
        self.dirty = true;
    }

    pub fn set_auto_spawn(&mut self, enabled: bool) {
        self.auto_spawn_enabled = enabled;
        if enabled {
            self.auto_spawn_paused_until_ms = 0;
            self.clear_global_weather_override();
        }
    }

    #[allow(dead_code)]
    pub fn cells(&self) -> &[StormCellNet] {
        &self.cells
    }

    pub fn take_dirty(&mut self) -> bool {
        let was = self.dirty;
        self.dirty = false;
        was
    }

    /// Manually spawns a storm cell (e.g., via `/storm spawn`). Replaces the oldest cell if at cap (8).
    #[allow(clippy::too_many_arguments)]
    pub fn spawn_cell(
        &mut self,
        now_ms: u64,
        origin_x: f64,
        origin_z: f64,
        vel_x_mps: f32,
        vel_z_mps: f32,
        radius_m: f32,
        core_radius_m: f32,
        peak_intensity: f32,
        lifetime_ms: u32,
    ) -> Option<u32> {
        if !origin_x.is_finite()
            || !origin_z.is_finite()
            || origin_x.abs() > 2_000_000.0
            || origin_z.abs() > 2_000_000.0
            || !radius_m.is_finite()
            || radius_m <= 0.0
        {
            return None;
        }
        let clamped_radius = radius_m.clamp(500.0, 50_000.0);
        let clamped_core = core_radius_m.clamp(200.0, clamped_radius);
        let clamped_peak = peak_intensity.clamp(0.05, 1.0);
        let clamped_life = lifetime_ms.max(10_000);
        let cell_id = self.next_cell_id;
        self.next_cell_id = self.next_cell_id.wrapping_add(1).max(1);

        let seed = (self.next_u64() & 0xFFFF_FFFF) as u32;
        let cell = StormCellNet {
            cell_id,
            origin_x,
            origin_z,
            vel_x_mps: vel_x_mps.clamp(-50.0, 50.0),
            vel_z_mps: vel_z_mps.clamp(-50.0, 50.0),
            radius_m: clamped_radius,
            core_radius_m: clamped_core,
            peak_intensity: clamped_peak,
            spawn_epoch_ms: now_ms,
            lifetime_ms: clamped_life,
            prng_seed: seed,
        };

        if self.cells.len() >= MAX_ACTIVE_STORM_CELLS {
            self.cells.remove(0);
        }
        self.cells.push(cell);
        self.clear_global_weather_override();
        self.dirty = true;
        Some(cell_id)
    }

    pub fn clear_cell(&mut self, cell_id: u32) -> bool {
        let before = self.cells.len();
        self.cells.retain(|c| {
            let id = c.cell_id;
            id != cell_id
        });
        let removed = self.cells.len() != before;
        if removed {
            self.dirty = true;
        }
        removed
    }

    /// Clears all active storm cells and pauses ambient auto-spawn for 15 minutes so admins/testers
    /// get guaranteed clear regional weather.
    pub fn clear_all(&mut self, now_ms: u64) -> usize {
        let count = self.cells.len();
        self.cells.clear();
        self.auto_spawn_paused_until_ms = now_ms.saturating_add(900_000);
        self.clear_global_weather_override();
        self.dirty = true;
        count
    }

    /// Expires finished storm cells and maintains ambient storm cells across Europe.
    /// Returns `true` when the active cell list changed (caller should immediately broadcast `0x16`).
    pub fn step(&mut self, now_ms: u64) -> bool {
        let before = self.cells.len();
        self.cells.retain(|cell| {
            let end_ms = cell.spawn_epoch_ms.saturating_add(cell.lifetime_ms as u64);
            now_ms < end_ms
        });
        let mut changed = self.cells.len() != before;

        if self.enabled
            && self.auto_spawn_enabled
            && now_ms >= self.auto_spawn_paused_until_ms
            && now_ms >= self.global_override_until_ms
        {
            while self.cells.len() < self.target_ambient_cells.min(MAX_ACTIVE_STORM_CELLS) {
                // Realistic European base-map bounding box (Calais-Duisburg-Germany-France-Italy-Poland)
                let ox = self.next_range(-42_000.0, 42_000.0);
                let oz = self.next_range(-52_000.0, 32_000.0);
                let angle = self.next_range(0.0, std::f64::consts::TAU);
                let speed = self.next_range(4.0, 13.0);
                let vx = (angle.cos() * speed) as f32;
                let vz = (angle.sin() * speed) as f32;
                let radius = self.next_range(8_000.0, 22_000.0) as f32;
                let core = radius * (self.next_range(0.35, 0.55) as f32);
                let peak = self.next_range(0.55, 0.98) as f32;
                let life_ms = (self.next_range(900.0, 2400.0) * 1000.0) as u32;

                self.spawn_cell(now_ms, ox, oz, vx, vz, radius, core, peak, life_ms);
                changed = true;
            }
        }

        if changed {
            self.dirty = true;
        }
        changed
    }

    #[allow(dead_code)]
    pub fn evaluate_intensity(&self, px: f64, pz: f64, now_ms: u64) -> f32 {
        if !self.is_regional_active(now_ms) {
            return 0.0;
        }
        evaluate_regional_rain_intensity(&self.cells, px, pz, now_ms)
    }

    pub fn build_packet(&mut self, now_ms: u64, ambient_temp_c: i8) -> RegionalWeatherSyncPacket {
        self.sequence = self.sequence.wrapping_add(1);
        let mut cells_arr = [StormCellNet::zeroed(); MAX_ACTIVE_STORM_CELLS];
        let count = self.cells.len().min(MAX_ACTIVE_STORM_CELLS);
        for (i, cell) in self.cells.iter().take(count).enumerate() {
            cells_arr[i] = *cell;
        }
        let flags = if self.is_regional_active(now_ms) {
            REGIONAL_WEATHER_FLAG_ACTIVE
        } else {
            0
        };
        RegionalWeatherSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::RegionalWeatherSync as u8,
            sequence: self.sequence,
            server_epoch_ms: now_ms,
            ambient_temp_c,
            cell_count: count as u8,
            wet_grip_floor: self.wet_grip_floor,
            flags,
            cells: cells_arr,
        }
    }

    pub fn format_list_summary(&self, now_ms: u64) -> String {
        if self.cells.is_empty() {
            return format!(
                "[Storm] Aktif firtina hucresi yok (auto={}, regional={}).",
                if self.auto_spawn_enabled { "on" } else { "off" },
                if self.is_regional_active(now_ms) { "on" } else { "off" }
            );
        }
        let mut items = Vec::with_capacity(self.cells.len());
        for c in &self.cells {
            let id = c.cell_id;
            let (cx, cz) = evaluate_cell_center(c, now_ms);
            let r = c.radius_m;
            let peak = c.peak_intensity;
            let end_ms = c.spawn_epoch_ms.saturating_add(c.lifetime_ms as u64);
            let rem_s = end_ms.saturating_sub(now_ms) / 1000;
            items.push(format!(
                "#{}({:.0},{:.0} r={:.0}m I={:.2} {}s)",
                id, cx, cz, r, peak, rem_s
            ));
        }
        format!("[Storm] {} aktif hucre: {}", self.cells.len(), items.join(" | "))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_raised_cosine_kernel_exact_boundaries() {
        assert!((evaluate_raised_cosine_kernel(0.0, 4000.0, 12000.0) - 1.0).abs() < 1e-12);
        assert!((evaluate_raised_cosine_kernel(4000.0, 4000.0, 12000.0) - 1.0).abs() < 1e-12);
        // Midpoint between core (4000) and outer (12000) is 8000 -> cos(pi/2)=0 -> 0.5
        assert!((evaluate_raised_cosine_kernel(8000.0, 4000.0, 12000.0) - 0.5).abs() < 1e-12);
        assert!((evaluate_raised_cosine_kernel(12000.0, 4000.0, 12000.0) - 0.0).abs() < 1e-12);
        assert!((evaluate_raised_cosine_kernel(15000.0, 4000.0, 12000.0) - 0.0).abs() < 1e-12);
    }

    #[test]
    fn test_advection_and_ttl_fade_in_out_envelope() {
        let cell = StormCellNet {
            cell_id: 1,
            origin_x: 1000.0,
            origin_z: -2000.0,
            vel_x_mps: 10.0,
            vel_z_mps: -5.0,
            radius_m: 10_000.0,
            core_radius_m: 4_000.0,
            peak_intensity: 0.8,
            spawn_epoch_ms: 100_000,
            lifetime_ms: 300_000, // 300s total: 60s fade-in, 180s plateau, 60s fade-out
            prng_seed: 42,
        };

        // At spawn (t=100_000): envelope = 0.0
        assert_eq!(evaluate_storm_cell_intensity(&cell, 1000.0, -2000.0, 100_000), 0.0);

        // Halfway through 60s fade-in (t=130_000, dt=30s): center=(1300, -2150), env=0.5 -> 0.4
        let i_in = evaluate_storm_cell_intensity(&cell, 1300.0, -2150.0, 130_000);
        assert!((i_in - 0.4).abs() < 1e-6, "got {}", i_in);

        // Full plateau (t=200_000, dt=100s): center=(2000, -2500), env=1.0 -> 0.8
        let (cx, cz) = evaluate_cell_center(&cell, 200_000);
        assert!((cx - 2000.0).abs() < 1e-6);
        assert!((cz - (-2500.0)).abs() < 1e-6);
        let i_mid = evaluate_storm_cell_intensity(&cell, cx, cz, 200_000);
        assert!((i_mid - 0.8).abs() < 1e-6);

        // Halfway through 60s fade-out (t=370_000, rem=30s): env=0.5 -> 0.4
        let (cx_out, cz_out) = evaluate_cell_center(&cell, 370_000);
        let i_out = evaluate_storm_cell_intensity(&cell, cx_out, cz_out, 370_000);
        assert!((i_out - 0.4).abs() < 1e-6);

        // At / past expiry (t=400_000): 0.0
        assert_eq!(evaluate_storm_cell_intensity(&cell, cx_out, cz_out, 400_000), 0.0);
    }

    #[test]
    fn test_deterministic_golden_parity_vector() {
        // Golden test vector shared identically with C++ `tools/test_world_events.cpp`!
        let cell = StormCellNet {
            cell_id: 7,
            origin_x: 10_000.0,
            origin_z: -20_000.0,
            vel_x_mps: 10.0,
            vel_z_mps: -5.0,
            radius_m: 12_000.0,
            core_radius_m: 4_000.0,
            peak_intensity: 0.90,
            spawn_epoch_ms: 100_000,
            lifetime_ms: 600_000,
            prng_seed: 12345,
        };
        // At t = 200_000 ms (dt = 100s, plateau env = 1.0): center = (11_000, -20_500).
        // Point (17_000, -20_500) -> dist = 6_000 m -> u = (6000-4000)/8000 = 0.25
        // K = 0.5 * (1 + cos(pi/4)) = 0.8535533905932737
        // I = 0.90 * 0.8535533905932737 = 0.7681980515339464
        let intensity = evaluate_regional_rain_intensity(&[cell], 17_000.0, -20_500.0, 200_000);
        assert!((intensity - 0.76819805).abs() < 1e-5, "golden parity got {}", intensity);

        // Multi-cell superposition clamps cleanly at 1.0
        let clamped = evaluate_regional_rain_intensity(&[cell, cell], 11_000.0, -20_500.0, 200_000);
        assert!((clamped - 1.0).abs() < 1e-6);

        // Wet grip floor check
        assert!((compute_wet_grip(0.0, 68) - 1.0).abs() < 1e-6);
        assert!((compute_wet_grip(1.0, 68) - 0.68).abs() < 1e-6);
    }

    #[test]
    fn test_manager_auto_spawn_expiry_and_storm_commands() {
        let mut mgr = RegionalWeatherManager::new(0x12345678);
        assert!(mgr.step(10_000));
        assert_eq!(mgr.cells().len(), DEFAULT_AMBIENT_STORM_CELLS);

        // Clear all pauses auto-spawn temporarily
        let cleared = mgr.clear_all(10_000);
        assert_eq!(cleared, DEFAULT_AMBIENT_STORM_CELLS);
        assert!(mgr.cells().is_empty());
        assert!(!mgr.step(20_000));
        assert!(mgr.cells().is_empty());

        // Manual spawn works immediately and caps at 8
        for i in 0..10 {
            let id = mgr.spawn_cell(
                20_000,
                1000.0 * i as f64,
                -5000.0,
                5.0,
                0.0,
                10_000.0,
                4_000.0,
                0.85,
                120_000,
            );
            assert!(id.is_some());
        }
        assert_eq!(mgr.cells().len(), MAX_ACTIVE_STORM_CELLS);

        let pkt = mgr.build_packet(20_000, 15);
        let bytes = pkt.to_bytes();
        let parsed = RegionalWeatherSyncPacket::from_bytes(&bytes).expect("packet must validate");
        assert_eq!(parsed.cell_count as usize, MAX_ACTIVE_STORM_CELLS);
        assert_eq!(parsed.flags & REGIONAL_WEATHER_FLAG_ACTIVE, REGIONAL_WEATHER_FLAG_ACTIVE);

        // Command parser tests
        assert_eq!(
            parse_storm_command("/storm spawn 15000 0.9 300"),
            Some(StormCommand::Spawn {
                explicit_xz: None,
                radius_m: 15000.0,
                intensity: 0.9,
                ttl_sec: 300,
            })
        );
        assert_eq!(
            parse_storm_command("/storm spawn 12500 -38850 10000 0.75 600"),
            Some(StormCommand::Spawn {
                explicit_xz: Some((12500.0, -38850.0)),
                radius_m: 10000.0,
                intensity: 0.75,
                ttl_sec: 600,
            })
        );
        assert_eq!(parse_storm_command("/storm clear all"), Some(StormCommand::ClearAll));
        assert_eq!(parse_storm_command("/storm clear 5"), Some(StormCommand::ClearId(5)));
        assert_eq!(parse_storm_command("/storm list"), Some(StormCommand::List));
        assert_eq!(parse_storm_command("/storm auto off"), Some(StormCommand::Auto(false)));
    }
}

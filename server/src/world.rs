//! server/src/world.rs
//!
//! Server-Authoritative Environment (Game Time, Weather/Rain) & Real-Road AI Traffic Simulation Engine.
//!
//! When `roads.bin` is loaded via `ServerWorld::load_roads_auto()` / `with_road_graph()`, AI
//! vehicles (`0x0D AiTrafficSync`) drive along real ETS2/ATS road segments with:
//! - Right-hand lane lateral offset (`+3.5 m` from road centerline)
//! - Smooth curvature tangent heading & junction lookahead blending
//! - Real road elevation (`Y` linearly interpolated along segment points / learned terrain)
//! - Smooth junction & prefab-gap bridging transitions (no random teleporting or U-turns)
//! - Following-distance headway spacing & brake light flag (`0x02`)
//! - Preserved crowded-zone (>15 real players within 500 m) gradual AI damping
//!
//! If `roads.bin` is missing or a player is outside the road network, the engine falls back
//! safely to the legacy synthetic corridor system without panicking.

use std::collections::HashMap;
use std::time::Instant;

use truckroad_shared::{
    AiTrafficSyncPacket, AiTrafficVehicleEntry, PacketType, PlayerSyncPacket, WorldStateSyncPacket,
    MAGIC_HEADER, MAX_AI_TRAFFIC_PER_PACKET,
};

use crate::roads::{
    blend_heading_deg, heading_deg_from_tangent, shortest_angle_diff_deg, NextSegmentChoice,
    RoadGraph, DEFAULT_LANE_OFFSET_M, JUNCTION_EXACT_TOL_M,
};

pub const AI_ID_BASE: u32 = 900_000;
const ROAD_AI_ID_BASE: u32 = 950_000;
const SLOTS_PER_CORRIDOR: usize = 6; // 3 forward, 3 oncoming
const TARGET_ROAD_AI_PER_PLAYER: usize = 10;
const ROAD_AI_SPAWN_QUERY_RADIUS_M: f64 = 420.0;
const ROAD_AI_KEEP_RADIUS_M: f64 = 560.0;

/// Minimum number of real players within 500 m before AI traffic damping begins.
pub const CROWD_AI_DAMPING_THRESHOLD: usize = 15;
/// Radius (metres) used to evaluate real-player crowd density for AI traffic damping.
pub const CROWD_AI_RADIUS_M: f64 = 500.0;

/// Crowd-aware AI traffic broadcast cap based on real players within 500 m:
/// - `< 15` players: 100% normal AI (`MAX_AI_TRAFFIC_PER_PACKET` = 16)
/// - `15 – 19` players: 50% cap (8)
/// - `20 – 24` players: 25% cap (4)
/// - `>= 25` players: 0 AI vehicles (pure player traffic)
#[inline]
pub fn crowd_ai_limit(nearby_real_players: usize) -> usize {
    match nearby_real_players {
        0..=14 => MAX_AI_TRAFFIC_PER_PACKET,
        15..=19 => MAX_AI_TRAFFIC_PER_PACKET / 2,
        20..=24 => MAX_AI_TRAFFIC_PER_PACKET / 4,
        _ => 0,
    }
}

/// Active vehicle slots per AI corridor given nearby real-player crowd density.
#[inline]
pub fn crowd_corridor_slots(nearby_real_players: usize) -> usize {
    match nearby_real_players {
        0..=14 => SLOTS_PER_CORRIDOR,      // 6 (100%)
        15..=19 => SLOTS_PER_CORRIDOR / 2, // 3 (50%)
        20..=24 => 2,                      // ~25-33% (capped to 4 total per packet)
        _ => 0,                            // 0% (suppress/prune corridor)
    }
}

/// Counts real players in `active_syncs` within horizontal `radius_m` of `(x, z)`.
#[inline]
pub fn count_nearby_real_players(
    x: f64,
    z: f64,
    radius_m: f64,
    active_syncs: &[PlayerSyncPacket],
) -> usize {
    if !x.is_finite() || !z.is_finite() || !radius_m.is_finite() || radius_m <= 0.0 {
        return 0;
    }
    let r_sq = radius_m * radius_m;
    active_syncs
        .iter()
        .filter(|p| {
            let dx = p.pos_x - x;
            let dz = p.pos_z - z;
            dx * dx + dz * dz <= r_sq
        })
        .count()
}

#[derive(Debug, Clone)]
struct AiCorridor {
    anchor_x: f64,
    anchor_y: f64,
    anchor_z: f64,
    heading_deg: f32,
    last_active: Instant,
    active_slots: usize,
    vehicles: [AiVehicleSim; SLOTS_PER_CORRIDOR],
}

#[derive(Debug, Clone, Copy)]
struct AiVehicleSim {
    ai_id: u32,
    vehicle_type: u8, // 0=Car, 1=Truck, 2=Bus, 3=Van
    s_offset: f64,    // Longitudinal offset along corridor (-240..+240m)
    lane_offset: f64, // Lateral offset (+4.2m right lane, -4.2m oncoming left lane)
    direction: f64,   // +1.0 forward, -1.0 oncoming
    base_speed_kph: f32,
    current_speed_kph: f32,
    flags: u8, // Bit 0: headlights, Bit 1: brake, Bit 2: blinker_l, Bit 3: blinker_r
}

/// Smooth prefab-intersection bridge between two road endpoints (`2..35 m`).
#[derive(Debug, Clone, Copy)]
struct RoadBridge {
    start_x: f64,
    start_y: f64,
    start_z: f64,
    end_x: f64,
    end_y: f64,
    end_z: f64,
    length: f64,
    traveled: f64,
    target_seg: usize,
    target_forward: bool,
}

#[derive(Debug, Clone)]
struct RoadAiVehicle {
    ai_id: u32,
    vehicle_type: u8, // 0=Car, 1=Truck, 2=Bus, 3=Van
    seg_idx: usize,
    forward: bool, // true: p1 -> p2, false: p2 -> p1
    s_along: f64,  // metres traveled from entry endpoint along `seg_idx`
    lane_offset_m: f64,
    base_speed_kph: f32,
    current_speed_kph: f32,
    pos_x: f64,
    pos_y: f64,
    pos_z: f64,
    heading_deg: f32,
    flags: u8, // Bit 0: headlights, Bit 1: brake, Bit 2: blinker_l, Bit 3: blinker_r
    last_active: Instant,
    next_choice: Option<NextSegmentChoice>,
    bridge: Option<RoadBridge>,
    rng_state: u64,
    dead_ended: bool,
}

#[derive(Debug, Clone, Copy)]
struct RoadAiSnapshot {
    ai_id: u32,
    pos_x: f64,
    pos_z: f64,
    heading_deg: f32,
    current_speed_kph: f32,
    seg_idx: usize,
    forward: bool,
    s_along: f64,
    in_bridge: bool,
}

#[inline]
fn lcg_next(state: &mut u64) -> u64 {
    *state = state
        .wrapping_mul(6364136223846793005)
        .wrapping_add(1442695040888963407);
    *state
}

pub struct ServerWorld {
    pub server_tick: u32,
    pub game_time_accum_minutes: f64,
    pub time_scale: f32, // e.g., 6.0x (1 real minute = 6 game minutes)
    pub weather_id: u8,  // 0=Clear, 1=Cloudy, 2=Rain, 3=Storm
    pub rain_intensity: f32,
    pub target_rain: f32,
    pub fog_intensity: f32,
    pub temperature_c: i8,
    pub ai_traffic_enabled: bool,
    pub weather_override_until_sec: f64,
    weather_phase_sec: f64,
    corridors: HashMap<(i32, i32), AiCorridor>,
    next_corridor_seq: u32,
    road_graph: Option<RoadGraph>,
    road_vehicles: Vec<RoadAiVehicle>,
    next_road_ai_seq: u32,
}

impl ServerWorld {
    pub fn new() -> Self {
        Self {
            server_tick: 0,
            game_time_accum_minutes: 810.0, // Start at 13:30 (1:30 PM)
            time_scale: 6.0,
            weather_id: 0,
            rain_intensity: 0.0,
            target_rain: 0.0,
            fog_intensity: 0.05,
            temperature_c: 19,
            ai_traffic_enabled: true,
            weather_override_until_sec: 0.0,
            weather_phase_sec: 0.0,
            corridors: HashMap::new(),
            next_corridor_seq: 1,
            road_graph: None,
            road_vehicles: Vec::new(),
            next_road_ai_seq: 0,
        }
    }

    /// Creates a `ServerWorld` pre-configured with an explicit `RoadGraph` (or `None` for fallback).
    #[allow(dead_code)]
    pub fn with_road_graph(road_graph: Option<RoadGraph>) -> Self {
        let mut world = Self::new();
        world.road_graph = road_graph;
        world
    }

    /// Discovers and loads `roads.bin` from standard server paths.
    /// Returns `Some((segment_count, source_path))` on success, or `None` when falling back.
    #[allow(dead_code)]
    pub fn load_roads_auto(&mut self) -> Option<(usize, String)> {
        let graph = RoadGraph::discover_and_load()?;
        let count = graph.segment_count();
        let src = graph.source_path().unwrap_or("roads.bin").to_string();
        self.road_graph = Some(graph);
        Some((count, src))
    }

    /// Discovers and loads `roads.bin`, checking `data_dir` first before falling back
    /// to standard working directory / executable directory deployment paths.
    pub fn load_roads_auto_with_data_dir(&mut self, data_dir: &std::path::Path) -> Option<(usize, String)> {
        let graph = RoadGraph::discover_and_load_with_data_dir(Some(data_dir))?;
        let count = graph.segment_count();
        let src = graph.source_path().unwrap_or("roads.bin").to_string();
        self.road_graph = Some(graph);
        Some((count, src))
    }

    /// Installs or clears the road graph at runtime.
    #[allow(dead_code)]
    pub fn set_road_graph(&mut self, road_graph: Option<RoadGraph>) {
        self.road_graph = road_graph;
        self.road_vehicles.clear();
    }

    #[allow(dead_code)]
    pub fn has_road_graph(&self) -> bool {
        self.road_graph.as_ref().map_or(false, |g| !g.is_empty())
    }

    #[allow(dead_code)]
    pub fn road_segment_count(&self) -> usize {
        self.road_graph.as_ref().map_or(0, |g| g.segment_count())
    }

    #[allow(dead_code)]
    pub fn active_road_ai_count(&self) -> usize {
        self.road_vehicles.len()
    }

    pub fn game_time_minutes(&self) -> u32 {
        (self.game_time_accum_minutes.floor() as u32) % 1440
    }

    /// Set weather explicitly (e.g. from admin chat command)
    pub fn set_weather(&mut self, weather_id: u8) {
        self.weather_id = weather_id.min(3);
        self.weather_override_until_sec = self.weather_phase_sec + 900.0; // Hold manual override for 15 real minutes
        match self.weather_id {
            0 => {
                self.target_rain = 0.0;
                self.rain_intensity = 0.0;
                self.fog_intensity = 0.03;
            }
            1 => {
                self.target_rain = 0.0;
                self.rain_intensity = 0.0;
                self.fog_intensity = 0.18;
            }
            2 => {
                self.target_rain = 0.65;
                self.rain_intensity = 0.65;
                self.fog_intensity = 0.35;
            }
            _ => {
                self.target_rain = 1.0;
                self.rain_intensity = 1.0;
                self.fog_intensity = 0.55;
            }
        }
    }

    /// Set authoritative game time in minutes (0..1439)
    pub fn set_time_minutes(&mut self, minutes: u32) {
        self.game_time_accum_minutes = (minutes % 1440) as f64;
    }

    /// Advance world time, weather state machine, and server-authoritative AI traffic
    pub fn step(&mut self, dt_sec: f64, active_syncs: &[PlayerSyncPacket], now: Instant) {
        self.server_tick = self.server_tick.wrapping_add(1);

        // 1. Advance authoritative game clock
        let delta_game_min = (dt_sec * (self.time_scale as f64)) / 60.0;
        self.game_time_accum_minutes = (self.game_time_accum_minutes + delta_game_min) % 1440.0;

        // 2. Dynamic deterministic weather progression & day/night temperature curve
        let prev_bucket = (self.weather_phase_sec / 300.0).floor() as u64;
        self.weather_phase_sec += dt_sec;
        let curr_bucket = (self.weather_phase_sec / 300.0).floor() as u64;

        // Cycle weather naturally at 5-minute boundaries unless held by manual override
        if curr_bucket > prev_bucket && self.weather_phase_sec >= self.weather_override_until_sec {
            let cycle_pos = (self.weather_phase_sec / 900.0) % 4.0;
            if cycle_pos < 2.2 {
                self.weather_id = 0; // Clear
                self.target_rain = 0.0;
            } else if cycle_pos < 3.0 {
                self.weather_id = 1; // Cloudy
                self.target_rain = 0.0;
            } else if cycle_pos < 3.7 {
                self.weather_id = 2; // Rain
                self.target_rain = 0.60;
            } else {
                self.weather_id = 3; // Storm
                self.target_rain = 0.95;
            }
        }

        // Smoothly interpolate rain & fog intensity
        let lerp_rate = (dt_sec * 0.15).min(1.0) as f32;
        self.rain_intensity += (self.target_rain - self.rain_intensity) * lerp_rate;
        let target_fog = match self.weather_id {
            0 => 0.03,
            1 => 0.18,
            2 => 0.35,
            _ => 0.55,
        };
        self.fog_intensity += (target_fog - self.fog_intensity) * lerp_rate;

        // Compute temperature from time of day and rain
        let day_angle = (self.game_time_accum_minutes / 1440.0) * std::f64::consts::TAU;
        let base_temp = 16.0 - 6.0 * day_angle.cos(); // Coolest at 00:00 (10C), warmest at 12:00 (22C)
        let rain_cooling = (self.rain_intensity as f64) * 4.0;
        self.temperature_c = (base_temp - rain_cooling).round().clamp(-10.0, 38.0) as i8;

        if !self.ai_traffic_enabled {
            self.corridors.clear();
            self.road_vehicles.clear();
            return;
        }

        let is_night_or_rain = {
            let mins = self.game_time_minutes();
            mins < 390 || mins >= 1170 || self.rain_intensity > 0.25
        };

        // 3. Real-Road AI Traffic Simulation (when `roads.bin` is loaded).
        //    Players located far away from any road segment (> 420m, e.g. modded maps)
        //    are collected into `fallback_syncs` and served by the corridor fallback.
        let mut fallback_syncs: Vec<PlayerSyncPacket> = Vec::new();
        if self.road_graph.as_ref().map_or(false, |g| !g.is_empty()) {
            self.step_road_ai(dt_sec, active_syncs, now, is_night_or_rain, &mut fallback_syncs);
        } else {
            self.road_vehicles.clear();
            fallback_syncs.extend_from_slice(active_syncs);
        }

        // 4. Fallback Synthetic Corridors (when `roads.bin` is absent OR player is off-network)
        self.step_corridor_ai(dt_sec, &fallback_syncs, active_syncs, now, is_night_or_rain);
    }

    fn step_road_ai(
        &mut self,
        dt_sec: f64,
        active_syncs: &[PlayerSyncPacket],
        now: Instant,
        is_night_or_rain: bool,
        fallback_syncs: &mut Vec<PlayerSyncPacket>,
    ) {
        let Some(ref mut graph) = self.road_graph else {
            return;
        };

        // 1) Feed live player heights into learned elevation cache (for v1 2D roads.bin).
        for sync in active_syncs {
            graph.record_observed_elevation(sync.pos_x, sync.pos_y, sync.pos_z);
        }

        // 2) Maintain real-road AI vehicle population around each active player,
        //    honoring the >15-player crowded-zone gradual AI damping rule.
        let keep_r_sq = ROAD_AI_KEEP_RADIUS_M * ROAD_AI_KEEP_RADIUS_M;
        let local_r_sq = 460.0 * 460.0;

        for sync in active_syncs {
            let nearby_segs =
                graph.query_nearby_segments(sync.pos_x, sync.pos_z, ROAD_AI_SPAWN_QUERY_RADIUS_M);
            if nearby_segs.is_empty() {
                // Player is outside the loaded road graph -> gracefully use corridor fallback
                fallback_syncs.push(*sync);
                continue;
            }

            let nearby_real =
                count_nearby_real_players(sync.pos_x, sync.pos_z, CROWD_AI_RADIUS_M, active_syncs);
            let crowd_cap = crowd_ai_limit(nearby_real);
            if crowd_cap == 0 {
                // >= 25 real players within 500 m: suppress spawning (pruning below removes existing)
                continue;
            }

            let mut local_count = 0usize;
            for v in &mut self.road_vehicles {
                let dx = v.pos_x - sync.pos_x;
                let dz = v.pos_z - sync.pos_z;
                let d2 = dx * dx + dz * dz;
                if d2 <= keep_r_sq {
                    v.last_active = now;
                }
                if d2 <= local_r_sq {
                    local_count += 1;
                }
            }

            let desired_local = TARGET_ROAD_AI_PER_PLAYER.min(crowd_cap);
            if local_count >= desired_local {
                continue;
            }

            let to_spawn = desired_local - local_count;
            let seg_n = nearby_segs.len();
            let mut spawned = 0usize;
            let mut attempts = 0usize;
            let max_attempts = (to_spawn * 6).max(seg_n.min(48));

            while spawned < to_spawn && attempts < max_attempts {
                let pick_idx = (self.next_road_ai_seq as usize + attempts * 7) % seg_n;
                attempts += 1;

                let seg_idx = nearby_segs[pick_idx];
                let Some(seg) = graph.segment(seg_idx) else {
                    continue;
                };
                if seg.length < 15.0 {
                    continue;
                }

                let forward = ((self.next_road_ai_seq + attempts as u32) & 1) == 0;
                let frac = match (self.next_road_ai_seq + attempts as u32) % 3 {
                    0 => 0.25,
                    1 => 0.50,
                    _ => 0.75,
                };
                let s_along = seg.length * frac;
                let (wx, _, wz, heading_deg) =
                    seg.sample_pose(s_along, forward, DEFAULT_LANE_OFFSET_M);
                let t_p1 = if forward { frac } else { 1.0 - frac };
                let wy = graph.sample_elevation(seg_idx, t_p1, wx, wz, sync.pos_y);

                // Never pop in within 35 m of any real player
                let near_player = active_syncs.iter().any(|p| {
                    let dx = p.pos_x - wx;
                    let dz = p.pos_z - wz;
                    dx * dx + dz * dz < 35.0 * 35.0
                });
                if near_player {
                    continue;
                }

                // Never spawn overlapping an existing AI vehicle (< 32 m)
                let near_ai = self.road_vehicles.iter().any(|other| {
                    let dx = other.pos_x - wx;
                    let dz = other.pos_z - wz;
                    dx * dx + dz * dz < 32.0 * 32.0
                });
                if near_ai {
                    continue;
                }

                let seq = self.next_road_ai_seq;
                self.next_road_ai_seq = self.next_road_ai_seq.wrapping_add(1);
                let ai_id = ROAD_AI_ID_BASE + (seq % 45_000);

                // Realistic European highway fleet mix: Car(0), Truck(1), Bus(2), Van(3)
                const FLEET_TYPES: [u8; 8] = [0, 1, 0, 3, 1, 2, 0, 1];
                let vehicle_type = FLEET_TYPES[(seq as usize) % FLEET_TYPES.len()];
                let base_speed_kph = match vehicle_type {
                    0 => 92.0, // Car
                    1 => 78.0, // Truck
                    2 => 82.0, // Bus
                    _ => 86.0, // Van
                };

                let mut rng_state = (ai_id as u64)
                    .wrapping_mul(0x9E37_79B9_7F4A_7C15)
                    .wrapping_add(seg_idx as u64 ^ 0xA5A5_5A5A);
                let seed = lcg_next(&mut rng_state);
                let next_choice = graph.find_next_segment(seg_idx, forward, seed);

                self.road_vehicles.push(RoadAiVehicle {
                    ai_id,
                    vehicle_type,
                    seg_idx,
                    forward,
                    s_along,
                    lane_offset_m: DEFAULT_LANE_OFFSET_M,
                    base_speed_kph,
                    current_speed_kph: base_speed_kph,
                    pos_x: wx,
                    pos_y: wy,
                    pos_z: wz,
                    heading_deg,
                    flags: if is_night_or_rain { 1 } else { 0 },
                    last_active: now,
                    next_choice,
                    bridge: None,
                    rng_state,
                    dead_ended: false,
                });
                spawned += 1;
            }
        }

        // 3) Prune stale (> 10s inactive), dead-ended, or fully crowd-suppressed (>=25 players) AI.
        self.road_vehicles.retain(|v| {
            if v.dead_ended || now.duration_since(v.last_active).as_secs() > 10 {
                return false;
            }
            let crowd =
                count_nearby_real_players(v.pos_x, v.pos_z, CROWD_AI_RADIUS_M, active_syncs);
            crowd_ai_limit(crowd) > 0
        });

        // Enforce gradual crowded-zone reduction (15..24 players -> cap AI within 500 m)
        for sync in active_syncs {
            let nearby_real =
                count_nearby_real_players(sync.pos_x, sync.pos_z, CROWD_AI_RADIUS_M, active_syncs);
            if nearby_real < CROWD_AI_DAMPING_THRESHOLD {
                continue;
            }
            let cap = crowd_ai_limit(nearby_real);
            let r_sq = CROWD_AI_RADIUS_M * CROWD_AI_RADIUS_M;
            let mut in_zone: Vec<(usize, f64)> = self
                .road_vehicles
                .iter()
                .enumerate()
                .filter_map(|(i, v)| {
                    let dx = v.pos_x - sync.pos_x;
                    let dz = v.pos_z - sync.pos_z;
                    let d2 = dx * dx + dz * dz;
                    if d2 <= r_sq {
                        Some((i, d2))
                    } else {
                        None
                    }
                })
                .collect();
            if in_zone.len() > cap {
                // Keep closest `cap` vehicles, mark farthest excess as dead_ended
                in_zone.sort_by(|a, b| a.1.partial_cmp(&b.1).unwrap_or(std::cmp::Ordering::Equal));
                for &(idx, _) in &in_zone[cap..] {
                    self.road_vehicles[idx].dead_ended = true;
                }
            }
        }
        self.road_vehicles.retain(|v| !v.dead_ended);

        // 4) Step each active road AI vehicle with headway spacing, curvature, elevation,
        //    and smooth junction/bridge transitions.
        let snapshots: Vec<RoadAiSnapshot> = self
            .road_vehicles
            .iter()
            .map(|v| RoadAiSnapshot {
                ai_id: v.ai_id,
                pos_x: v.pos_x,
                pos_z: v.pos_z,
                heading_deg: v.heading_deg,
                current_speed_kph: v.current_speed_kph,
                seg_idx: v.seg_idx,
                forward: v.forward,
                s_along: v.s_along,
                in_bridge: v.bridge.is_some(),
            })
            .collect();

        let rain_intensity = self.rain_intensity;
        let graph_ref = self.road_graph.as_ref().unwrap();

        for v in &mut self.road_vehicles {
            let h_rad = (v.heading_deg as f64).to_radians();
            let vfx = h_rad.sin();
            let vfz = -h_rad.cos();
            let vrx = h_rad.cos();
            let vrz = h_rad.sin();

            let mut must_brake = false;
            let mut leader_speed_opt: Option<f32> = None;

            // 4a) Check real players directly ahead in our lane
            for p in active_syncs {
                let dx = p.pos_x - v.pos_x;
                let dz = p.pos_z - v.pos_z;
                let dist_sq = dx * dx + dz * dz;
                if dist_sq < 40.0 * 40.0 {
                    let along = dx * vfx + dz * vfz;
                    let lateral = (dx * vrx + dz * vrz).abs();
                    if along > -4.0 && along < 36.0 && lateral < 4.5 {
                        must_brake = true;
                        break;
                    }
                }
            }

            // 4b) Headway spacing from AI vehicle ahead in same segment/lane or across junction
            if !must_brake {
                for other in &snapshots {
                    if other.ai_id == v.ai_id {
                        continue;
                    }
                    // Exact longitudinal check when both are on the same segment & direction
                    if !v.bridge.is_some()
                        && !other.in_bridge
                        && other.seg_idx == v.seg_idx
                        && other.forward == v.forward
                    {
                        let ds = other.s_along - v.s_along;
                        if ds > 0.0 && ds < 48.0 {
                            if ds < 20.0 {
                                must_brake = true;
                                break;
                            } else {
                                let factor = ((ds - 20.0) / 28.0).clamp(0.0, 1.0) as f32;
                                let desired = other.current_speed_kph * factor;
                                leader_speed_opt = Some(
                                    leader_speed_opt.map_or(desired, |cur| cur.min(desired)),
                                );
                                continue;
                            }
                        }
                    }

                    // World-space forward-cone headway check (works seamlessly across segment boundaries)
                    let dx = other.pos_x - v.pos_x;
                    let dz = other.pos_z - v.pos_z;
                    let dist_sq = dx * dx + dz * dz;
                    if dist_sq < 50.0 * 50.0 {
                        let h_diff = shortest_angle_diff_deg(v.heading_deg, other.heading_deg).abs();
                        if h_diff < 40.0 {
                            let along = dx * vfx + dz * vfz;
                            let lateral = (dx * vrx + dz * vrz).abs();
                            if along > 0.0 && along < 48.0 && lateral < 3.2 {
                                if along < 20.0 {
                                    must_brake = true;
                                    break;
                                } else {
                                    let factor = ((along - 20.0) / 28.0).clamp(0.0, 1.0) as f32;
                                    let desired = other.current_speed_kph * factor;
                                    leader_speed_opt = Some(
                                        leader_speed_opt.map_or(desired, |cur| cur.min(desired)),
                                    );
                                }
                            }
                        }
                    }
                }
            }

            // 4c) Target speed: base speed, rain damping, curve/junction slowdown, headway matching
            let mut target_spd = if must_brake {
                0.0
            } else if rain_intensity > 0.5 {
                v.base_speed_kph * 0.85
            } else {
                v.base_speed_kph
            };

            let mut blinker_flags: u8 = 0;
            if v.bridge.is_none() {
                if let (Some(seg), Some(choice)) = (graph_ref.segment(v.seg_idx), v.next_choice) {
                    let remaining = (seg.length - v.s_along).max(0.0);
                    if remaining < 28.0 && choice.turn_angle_deg > 20.0 {
                        let curve_factor =
                            (1.0 - ((choice.turn_angle_deg - 20.0) / 110.0)).clamp(0.40, 1.0);
                        target_spd = target_spd.min(v.base_speed_kph * curve_factor);
                        if choice.turn_angle_deg > 25.0 {
                            if let Some(next_seg) = graph_ref.segment(choice.next_seg) {
                                let turn_signed = shortest_angle_diff_deg(
                                    seg.heading_for_dir(v.forward),
                                    next_seg.heading_for_dir(choice.next_forward),
                                );
                                if turn_signed < -20.0 {
                                    blinker_flags |= 1 << 2; // Left blinker
                                } else if turn_signed > 20.0 {
                                    blinker_flags |= 1 << 3; // Right blinker
                                }
                            }
                        }
                    }
                }
            }

            if let Some(leader_spd) = leader_speed_opt {
                target_spd = target_spd.min(leader_spd);
            }

            let decelerating = v.current_speed_kph > target_spd + 2.5;
            let accel = if must_brake {
                60.0
            } else if decelerating {
                32.0
            } else {
                18.0
            };
            let step_spd = (accel * dt_sec) as f32;
            if v.current_speed_kph > target_spd {
                v.current_speed_kph = (v.current_speed_kph - step_spd).max(target_spd);
            } else {
                v.current_speed_kph = (v.current_speed_kph + step_spd).min(target_spd);
            }

            // 4d) Advance position along real road segments & smooth junction/bridge transitions
            let mut dist_to_move = (v.current_speed_kph as f64 / 3.6) * dt_sec;
            let mut desired_heading = v.heading_deg;

            for _hop in 0..4 {
                if let Some(mut br) = v.bridge {
                    br.traveled += dist_to_move;
                    if br.traveled < br.length {
                        let u = (br.traveled / br.length.max(1e-6)).clamp(0.0, 1.0);
                        v.pos_x = br.start_x + (br.end_x - br.start_x) * u;
                        v.pos_y = br.start_y + (br.end_y - br.start_y) * u;
                        v.pos_z = br.start_z + (br.end_z - br.start_z) * u;
                        desired_heading =
                            heading_deg_from_tangent(br.end_x - br.start_x, br.end_z - br.start_z);
                        v.bridge = Some(br);
                        break;
                    } else {
                        dist_to_move = (br.traveled - br.length).max(0.0);
                        v.seg_idx = br.target_seg;
                        v.forward = br.target_forward;
                        v.s_along = 0.0;
                        v.bridge = None;
                        let seed = lcg_next(&mut v.rng_state);
                        v.next_choice = graph_ref.find_next_segment(v.seg_idx, v.forward, seed);
                        continue;
                    }
                }

                let Some(seg) = graph_ref.segment(v.seg_idx) else {
                    v.dead_ended = true;
                    break;
                };

                if v.s_along + dist_to_move <= seg.length {
                    v.s_along += dist_to_move;
                    let (wx, _, wz, seg_heading) =
                        seg.sample_pose(v.s_along, v.forward, v.lane_offset_m);
                    let u = (v.s_along / seg.length).clamp(0.0, 1.0);
                    let t_p1 = if v.forward { u } else { 1.0 - u };
                    let target_y = graph_ref.sample_elevation(v.seg_idx, t_p1, wx, wz, v.pos_y);

                    v.pos_x = wx;
                    v.pos_z = wz;
                    if seg.has_elevation {
                        v.pos_y = target_y;
                    } else {
                        // Smooth vertical slew when interpolating learned terrain height
                        let max_dy = (8.0 * dt_sec).max(0.05);
                        let dy = (target_y - v.pos_y).clamp(-max_dy, max_dy);
                        v.pos_y += dy;
                    }

                    // Smooth curvature lookahead near segment end (blend toward next segment tangent)
                    desired_heading = seg_heading;
                    let remaining = (seg.length - v.s_along).max(0.0);
                    if remaining < 12.0 {
                        if let Some(choice) = v.next_choice {
                            if let Some(next_seg) = graph_ref.segment(choice.next_seg) {
                                let next_h = next_seg.heading_for_dir(choice.next_forward);
                                let blend_t = (0.5 * (1.0 - remaining / 12.0)) as f32;
                                desired_heading = blend_heading_deg(seg_heading, next_h, blend_t);
                            }
                        }
                    }
                    break;
                } else {
                    // Reached exit endpoint of current segment -> transition smoothly to next segment
                    let rem_on_seg = (seg.length - v.s_along).max(0.0);
                    dist_to_move = (dist_to_move - rem_on_seg).max(0.0);

                    let exit_seed = lcg_next(&mut v.rng_state);
                    let choice_opt = v
                        .next_choice
                        .or_else(|| graph_ref.find_next_segment(v.seg_idx, v.forward, exit_seed));

                    if let Some(choice) = choice_opt {
                        let Some(next_seg) = graph_ref.segment(choice.next_seg) else {
                            v.dead_ended = true;
                            break;
                        };
                        if choice.gap_m <= JUNCTION_EXACT_TOL_M {
                            v.seg_idx = choice.next_seg;
                            v.forward = choice.next_forward;
                            v.s_along = 0.0;
                            let next_seed = lcg_next(&mut v.rng_state);
                            v.next_choice =
                                graph_ref.find_next_segment(v.seg_idx, v.forward, next_seed);
                        } else {
                            // Smooth prefab intersection bridge from current lane exit to next lane entry
                            let (sx, _, sz, _) =
                                seg.sample_pose(seg.length, v.forward, v.lane_offset_m);
                            let t_exit = if v.forward { 1.0 } else { 0.0 };
                            let sy = graph_ref.sample_elevation(v.seg_idx, t_exit, sx, sz, v.pos_y);

                            let (ex, _, ez, _) = next_seg.sample_pose(
                                0.0,
                                choice.next_forward,
                                v.lane_offset_m,
                            );
                            let t_entry = if choice.next_forward { 0.0 } else { 1.0 };
                            let ey = graph_ref.sample_elevation(
                                choice.next_seg,
                                t_entry,
                                ex,
                                ez,
                                sy,
                            );
                            let br_len = (ex - sx).hypot(ez - sz).max(0.5);
                            v.bridge = Some(RoadBridge {
                                start_x: sx,
                                start_y: sy,
                                start_z: sz,
                                end_x: ex,
                                end_y: ey,
                                end_z: ez,
                                length: br_len,
                                traveled: 0.0,
                                target_seg: choice.next_seg,
                                target_forward: choice.next_forward,
                            });
                        }
                    } else {
                        // True dead end -> cleanly despawn rather than teleporting/reversing
                        v.dead_ended = true;
                        break;
                    }
                }
            }

            // Smooth angular rate limiting so heading never snaps abruptly across corners
            let max_turn = (120.0 * dt_sec).max(1.0) as f32;
            let dh = shortest_angle_diff_deg(v.heading_deg, desired_heading)
                .clamp(-max_turn, max_turn);
            v.heading_deg = (v.heading_deg + dh).rem_euclid(360.0);

            // Compose AI light flags (Bit 0: headlights, Bit 1: brake, Bit 2: left, Bit 3: right)
            let mut flags = blinker_flags;
            if is_night_or_rain {
                flags |= 1 << 0;
            }
            if must_brake || decelerating || v.current_speed_kph < v.base_speed_kph - 5.0 {
                flags |= 1 << 1;
            }
            v.flags = flags;
        }

        self.road_vehicles.retain(|v| !v.dead_ended);
    }

    fn step_corridor_ai(
        &mut self,
        dt_sec: f64,
        corridor_syncs: &[PlayerSyncPacket],
        all_active_syncs: &[PlayerSyncPacket],
        now: Instant,
        is_night_or_rain: bool,
    ) {
        // Ensure active road corridors exist around every player using fallback corridors,
        // with crowd-aware AI traffic damping when 15+ real players cluster within 500 m.
        for sync in corridor_syncs {
            let cell_x = (sync.pos_x / 400.0).floor() as i32;
            let cell_z = (sync.pos_z / 400.0).floor() as i32;
            let key = (cell_x, cell_z);

            let nearby_real = count_nearby_real_players(
                sync.pos_x,
                sync.pos_z,
                CROWD_AI_RADIUS_M,
                all_active_syncs,
            );
            let desired_slots = crowd_corridor_slots(nearby_real);

            if desired_slots == 0 {
                // >= 25 real players within 500 m: suppress & remove AI corridor (pure player traffic)
                self.corridors.remove(&key);
                continue;
            }

            if let Some(corridor) = self.corridors.get_mut(&key) {
                corridor.last_active = now;
                corridor.anchor_y = corridor.anchor_y * 0.95 + sync.pos_y * 0.05;
                corridor.active_slots = corridor.active_slots.min(desired_slots);
            } else {
                // In crowded regions (15..24 players), suppress creating additional corridors
                // if an active corridor already covers the nearby 400 m road segment.
                let suppress_new = nearby_real >= CROWD_AI_DAMPING_THRESHOLD
                    && self.corridors.values().any(|c| {
                        let dx = c.anchor_x - sync.pos_x;
                        let dz = c.anchor_z - sync.pos_z;
                        dx * dx + dz * dz <= 400.0 * 400.0
                    });
                if !suppress_new {
                    let seq = self.next_corridor_seq;
                    self.next_corridor_seq = self.next_corridor_seq.wrapping_add(1);
                    let mut created = Self::create_corridor(
                        seq,
                        sync.pos_x,
                        sync.pos_y,
                        sync.pos_z,
                        sync.heading,
                        now,
                    );
                    created.active_slots = desired_slots;
                    self.corridors.insert(key, created);
                }
            }
        }

        // Refresh active_slots from each corridor's local crowd density and prune stale
        // (> 10 s inactive) or fully damped (>= 25 nearby real players) corridors.
        self.corridors.retain(|_, c| {
            if now.duration_since(c.last_active).as_secs() > 10 {
                return false;
            }
            let crowd = count_nearby_real_players(
                c.anchor_x,
                c.anchor_z,
                CROWD_AI_RADIUS_M,
                all_active_syncs,
            );
            c.active_slots = crowd_corridor_slots(crowd);
            c.active_slots > 0
        });

        // Step each active AI vehicle along its corridor with player & inter-AI collision avoidance
        for corridor in self.corridors.values_mut() {
            let active_slots = corridor.active_slots.min(SLOTS_PER_CORRIDOR);
            if active_slots == 0 {
                continue;
            }
            let h_rad = (corridor.heading_deg as f64).to_radians();
            let fwd_x = h_rad.sin();
            let fwd_z = -h_rad.cos();
            let right_x = h_rad.cos();
            let right_z = h_rad.sin();

            let snapshot = corridor.vehicles;

            for idx in 0..active_slots {
                let slot = &mut corridor.vehicles[idx];
                let wx = corridor.anchor_x + fwd_x * slot.s_offset + right_x * slot.lane_offset;
                let wz = corridor.anchor_z + fwd_z * slot.s_offset + right_z * slot.lane_offset;

                // Check if any real player is directly ahead in the same lane (< 36m)
                let mut must_brake = false;
                let mut leader_speed_opt: Option<f32> = None;
                let v_fwd_x = fwd_x * slot.direction;
                let v_fwd_z = fwd_z * slot.direction;

                for p in all_active_syncs {
                    let dx = p.pos_x - wx;
                    let dz = p.pos_z - wz;
                    let dist_sq = dx * dx + dz * dz;
                    if dist_sq < 38.0 * 38.0 {
                        let along = dx * v_fwd_x + dz * v_fwd_z;
                        let lateral = (dx * right_x + dz * right_z).abs();
                        if along > -4.0 && along < 36.0 && lateral < 4.5 {
                            must_brake = true;
                            break;
                        }
                    }
                }

                // Inter-AI spacing check within the same lane (prevent faster AI car from overlapping slower AI truck)
                if !must_brake {
                    for (other_idx, other) in snapshot.iter().enumerate() {
                        if other_idx == idx || (other.direction - slot.direction).abs() > 0.1 {
                            continue;
                        }
                        let mut ds_ahead = (other.s_offset - slot.s_offset) * slot.direction;
                        if ds_ahead < -240.0 {
                            ds_ahead += 480.0;
                        } else if ds_ahead > 240.0 {
                            ds_ahead -= 480.0;
                        }
                        if ds_ahead > 0.0 && ds_ahead < 28.0 {
                            if ds_ahead < 14.0 {
                                must_brake = true;
                                break;
                            } else {
                                leader_speed_opt = Some(
                                    leader_speed_opt.map_or(other.current_speed_kph, |cur| {
                                        cur.min(other.current_speed_kph)
                                    }),
                                );
                            }
                        }
                    }
                }

                let mut target_spd = if must_brake {
                    0.0
                } else if self.rain_intensity > 0.5 {
                    slot.base_speed_kph * 0.85
                } else {
                    slot.base_speed_kph
                };
                if let Some(leader_spd) = leader_speed_opt {
                    target_spd = target_spd.min(leader_spd);
                }

                let accel = if must_brake { 45.0 } else { 18.0 };
                let step_spd = (accel * dt_sec) as f32;
                if slot.current_speed_kph > target_spd {
                    slot.current_speed_kph = (slot.current_speed_kph - step_spd).max(target_spd);
                } else {
                    slot.current_speed_kph = (slot.current_speed_kph + step_spd).min(target_spd);
                }

                let ds = (slot.current_speed_kph as f64 / 3.6) * dt_sec * slot.direction;
                slot.s_offset += ds;

                // Wrap around [-240m, +240m] corridor loop
                if slot.s_offset > 240.0 {
                    slot.s_offset -= 480.0;
                } else if slot.s_offset < -240.0 {
                    slot.s_offset += 480.0;
                }

                let mut flags = 0u8;
                if is_night_or_rain {
                    flags |= 1 << 0; // Headlights
                }
                if must_brake || slot.current_speed_kph < slot.base_speed_kph - 5.0 {
                    flags |= 1 << 1; // Brake lights
                }
                slot.flags = flags;
            }
        }
    }

    fn create_corridor(
        seq: u32,
        x: f64,
        y: f64,
        z: f64,
        heading_deg: f32,
        now: Instant,
    ) -> AiCorridor {
        let base_id = AI_ID_BASE + (seq % 50_000) * (SLOTS_PER_CORRIDOR as u32);
        let norm_h = heading_deg.rem_euclid(360.0);

        // 3 vehicles in right lane (+4.2m), 3 oncoming vehicles in left lane (-4.2m)
        let offsets = [-150.0, -35.0, 95.0, -120.0, 25.0, 165.0];
        let types = [1u8, 0u8, 2u8, 0u8, 1u8, 3u8]; // Truck, Car, Bus, Car, Truck, Van
        let speeds = [76.0f32, 96.0, 84.0, 98.0, 78.0, 90.0];

        let vehicles = std::array::from_fn(|i| {
            let forward = i < 3;
            AiVehicleSim {
                ai_id: base_id + i as u32,
                vehicle_type: types[i],
                s_offset: offsets[i],
                lane_offset: if forward { 4.2 } else { -4.2 },
                direction: if forward { 1.0 } else { -1.0 },
                base_speed_kph: speeds[i],
                current_speed_kph: speeds[i],
                flags: 1, // Headlights on by default
            }
        });

        AiCorridor {
            anchor_x: x,
            anchor_y: y,
            anchor_z: z,
            heading_deg: norm_h,
            last_active: now,
            active_slots: SLOTS_PER_CORRIDOR,
            vehicles,
        }
    }

    #[allow(dead_code)]
    pub fn active_corridor_count(&self) -> usize {
        self.corridors.len()
    }

    pub fn build_world_state_packet(&self) -> WorldStateSyncPacket {
        WorldStateSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::WorldStateSync as u8,
            server_tick: self.server_tick,
            game_time_minutes: self.game_time_minutes(),
            time_scale: self.time_scale,
            weather_id: self.weather_id,
            rain_intensity: self.rain_intensity,
            fog_intensity: self.fog_intensity,
            temperature_c: self.temperature_c,
            ai_traffic_enabled: if self.ai_traffic_enabled { 1 } else { 0 },
        }
    }

    /// Build an `AiTrafficSyncPacket` containing up to `crowd_ai_limit(nearby_real_players)`
    /// nearest AI vehicles within `aoi_radius_m` of `(px, py, pz)`.
    pub fn build_ai_traffic_packet_for_player(
        &self,
        px: f64,
        py: f64,
        pz: f64,
        aoi_radius_m: f32,
        nearby_real_players: usize,
    ) -> AiTrafficSyncPacket {
        let mut entries: [AiTrafficVehicleEntry; MAX_AI_TRAFFIC_PER_PACKET] =
            unsafe { std::mem::zeroed() };
        let max_ai = crowd_ai_limit(nearby_real_players);
        if !self.ai_traffic_enabled || max_ai == 0 {
            return AiTrafficSyncPacket {
                magic: MAGIC_HEADER,
                packet_type: PacketType::AiTrafficSync as u8,
                server_tick: self.server_tick,
                count: 0,
                vehicles: entries,
            };
        }

        let max_sq = (aoi_radius_m as f64) * (aoi_radius_m as f64);
        let mut candidates: Vec<(f64, AiTrafficVehicleEntry)> = Vec::with_capacity(32);

        // 1. Collect real-road AI vehicles within AOI
        for v in &self.road_vehicles {
            let dx = v.pos_x - px;
            let dy = v.pos_y - py;
            let dz = v.pos_z - pz;
            let dist_sq = dx * dx + dy * dy + dz * dz;
            if dist_sq <= max_sq {
                candidates.push((
                    dist_sq,
                    AiTrafficVehicleEntry {
                        ai_id: v.ai_id,
                        vehicle_type: v.vehicle_type,
                        flags: v.flags,
                        pos_x: v.pos_x,
                        pos_y: v.pos_y,
                        pos_z: v.pos_z,
                        heading: v.heading_deg,
                        speed_kph: v.current_speed_kph,
                    },
                ));
            }
        }

        // 2. Collect fallback corridor AI vehicles within AOI
        for corridor in self.corridors.values() {
            let active_slots = corridor.active_slots.min(SLOTS_PER_CORRIDOR);
            if active_slots == 0 {
                continue;
            }
            let cdx = corridor.anchor_x - px;
            let cdz = corridor.anchor_z - pz;
            if cdx * cdx + cdz * cdz > (aoi_radius_m as f64 + 350.0).powi(2) {
                continue;
            }

            let h_rad = (corridor.heading_deg as f64).to_radians();
            let fwd_x = h_rad.sin();
            let fwd_z = -h_rad.cos();
            let right_x = h_rad.cos();
            let right_z = h_rad.sin();

            for slot in &corridor.vehicles[..active_slots] {
                let wx = corridor.anchor_x + fwd_x * slot.s_offset + right_x * slot.lane_offset;
                let wy = corridor.anchor_y;
                let wz = corridor.anchor_z + fwd_z * slot.s_offset + right_z * slot.lane_offset;

                let dx = wx - px;
                let dy = wy - py;
                let dz = wz - pz;
                let dist_sq = dx * dx + dy * dy + dz * dz;
                if dist_sq <= max_sq {
                    let v_heading = if slot.direction >= 0.0 {
                        corridor.heading_deg
                    } else {
                        (corridor.heading_deg + 180.0).rem_euclid(360.0)
                    };
                    candidates.push((
                        dist_sq,
                        AiTrafficVehicleEntry {
                            ai_id: slot.ai_id,
                            vehicle_type: slot.vehicle_type,
                            flags: slot.flags,
                            pos_x: wx,
                            pos_y: wy,
                            pos_z: wz,
                            heading: v_heading,
                            speed_kph: slot.current_speed_kph,
                        },
                    ));
                }
            }
        }

        candidates.sort_by(|a, b| a.0.partial_cmp(&b.0).unwrap_or(std::cmp::Ordering::Equal));
        let count = candidates.len().min(max_ai);
        for i in 0..count {
            entries[i] = candidates[i].1;
        }

        AiTrafficSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::AiTrafficSync as u8,
            server_tick: self.server_tick,
            count: count as u8,
            vehicles: entries,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::roads::RoadSegment;

    #[test]
    fn test_world_time_and_ai_spawning() {
        let mut world = ServerWorld::new();
        let initial_min = world.game_time_minutes();
        assert_eq!(initial_min, 810);

        let player = PlayerSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::PlayerSync as u8,
            player_id: 1,
            sequence: 1,
            timestamp_ms: 1000,
            pos_x: 1000.0,
            pos_y: 25.0,
            pos_z: -2000.0,
            heading: 45.0,
            pitch: 0.0,
            roll: 0.0,
            speed_kph: 80.0,
            steer_angle: 0.0,
            flags: 0,
            truck_model_id: [0; 16],
            wheel_rotation: 0.0,
            trailer_yaw: 0.0,
            trailer_pitch: 0.0,
            trailer_pos_x: 0.0,
            trailer_pos_y: 0.0,
            trailer_pos_z: 0.0,
            light_state: 0,
        };

        let now = Instant::now();
        world.step(10.0, &[player], now); // 10 seconds at 6x scale = +1.0 game minute
        assert_eq!(world.game_time_minutes(), 811);

        let ai_pkt = world.build_ai_traffic_packet_for_player(1000.0, 25.0, -2000.0, 500.0, 1);
        assert_eq!(ai_pkt.count, 6);
        let first_id = ai_pkt.vehicles[0].ai_id;
        assert!(first_id >= AI_ID_BASE);
    }

    fn make_test_player(id: u32, x: f64, z: f64) -> PlayerSyncPacket {
        PlayerSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::PlayerSync as u8,
            player_id: id,
            sequence: 1,
            timestamp_ms: 1000,
            pos_x: x,
            pos_y: 20.0,
            pos_z: z,
            heading: 0.0,
            pitch: 0.0,
            roll: 0.0,
            speed_kph: 60.0,
            steer_angle: 0.0,
            flags: 0,
            truck_model_id: [0; 16],
            wheel_rotation: 0.0,
            trailer_yaw: 0.0,
            trailer_pitch: 0.0,
            trailer_pos_x: 0.0,
            trailer_pos_y: 0.0,
            trailer_pos_z: 0.0,
            light_state: 0,
        }
    }

    #[test]
    fn test_crowd_ai_limit_tiers() {
        assert_eq!(crowd_ai_limit(0), 16);
        assert_eq!(crowd_ai_limit(1), 16);
        assert_eq!(crowd_ai_limit(14), 16);
        assert_eq!(crowd_ai_limit(15), 8);
        assert_eq!(crowd_ai_limit(19), 8);
        assert_eq!(crowd_ai_limit(20), 4);
        assert_eq!(crowd_ai_limit(24), 4);
        assert_eq!(crowd_ai_limit(25), 0);
        assert_eq!(crowd_ai_limit(40), 0);
        assert_eq!(crowd_ai_limit(128), 0);
    }

    #[test]
    fn test_crowd_ai_broadcast_capping_at_0_14_15_20_25_players() {
        let mut world = ServerWorld::new();
        let now = Instant::now();

        // Spawn 3 corridors in adjacent 400m cells around (400, 400) so >= 16 AI vehicles
        // exist within 500m of the query point (400, 400).
        let seed_players = vec![
            make_test_player(1, 350.0, 350.0),
            make_test_player(2, 450.0, 350.0),
            make_test_player(3, 350.0, 450.0),
        ];
        world.step(0.1, &seed_players, now);
        assert_eq!(world.active_corridor_count(), 3);

        // Verify exact broadcast cap across every crowd threshold:
        assert_eq!(
            world.build_ai_traffic_packet_for_player(400.0, 20.0, 400.0, 500.0, 0).count,
            16
        );
        assert_eq!(
            world.build_ai_traffic_packet_for_player(400.0, 20.0, 400.0, 500.0, 14).count,
            16
        );
        assert_eq!(
            world.build_ai_traffic_packet_for_player(400.0, 20.0, 400.0, 500.0, 15).count,
            8
        );
        assert_eq!(
            world.build_ai_traffic_packet_for_player(400.0, 20.0, 400.0, 500.0, 20).count,
            4
        );
        assert_eq!(
            world.build_ai_traffic_packet_for_player(400.0, 20.0, 400.0, 500.0, 25).count,
            0
        );
        assert_eq!(
            world.build_ai_traffic_packet_for_player(400.0, 20.0, 400.0, 500.0, 50).count,
            0
        );
    }

    #[test]
    fn test_crowd_ai_step_damps_and_prunes_only_crowded_region() {
        let mut world = ServerWorld::new();
        let now = Instant::now();

        // 14 real players clustered in Calais (< 15 -> full AI traffic)
        let mut players: Vec<PlayerSyncPacket> = (1..=14)
            .map(|i| make_test_player(i, 1000.0 + (i as f64) * 5.0, 1000.0))
            .collect();
        world.step(0.1, &players, now);
        let pkt_14 = world.build_ai_traffic_packet_for_player(1020.0, 20.0, 1000.0, 500.0, 14);
        assert_eq!(pkt_14.count, 6, "14 players should keep full 6-slot corridor");

        // Add 15th player -> corridor slots drop by 50% (6 -> 3)
        players.push(make_test_player(15, 1075.0, 1000.0));
        world.step(0.1, &players, now);
        let pkt_15 = world.build_ai_traffic_packet_for_player(1020.0, 20.0, 1000.0, 500.0, 15);
        assert!(pkt_15.count <= 3 && pkt_15.count > 0, "15 players should dampen corridor to 50%, got {}", pkt_15.count);

        // Grow crowd to 20 players -> corridor slots drop further (<= 2)
        for i in 16..=20 {
            players.push(make_test_player(i, 1000.0 + (i as f64) * 5.0, 1010.0));
        }
        world.step(0.1, &players, now);
        let pkt_20 = world.build_ai_traffic_packet_for_player(1020.0, 20.0, 1000.0, 500.0, 20);
        assert!(pkt_20.count <= 2 && pkt_20.count > 0, "20 players should dampen corridor to ~25%, got {}", pkt_20.count);

        // Grow crowd to 25 players in Calais + 1 lonely driver far away at (5000, 5000)
        for i in 21..=25 {
            players.push(make_test_player(i, 1000.0 + (i as f64) * 5.0, 1020.0));
        }
        players.push(make_test_player(99, 5000.0, 5000.0));
        world.step(0.1, &players, now);

        // Crowded region has 0 AI; lonely driver far away STILL gets full 6 AI vehicles!
        let pkt_25_crowded = world.build_ai_traffic_packet_for_player(1020.0, 20.0, 1000.0, 500.0, 25);
        assert_eq!(pkt_25_crowded.count, 0, "25+ players must have 0 AI vehicles");
        let pkt_lonely = world.build_ai_traffic_packet_for_player(5000.0, 20.0, 5000.0, 500.0, 1);
        assert_eq!(pkt_lonely.count, 6, "Uncongested region must retain full AI traffic");
        assert_eq!(world.active_corridor_count(), 1, "Only the uncongested corridor should remain active");
    }

    #[test]
    fn test_manual_weather_override_persists_during_first_second() {
        let mut world = ServerWorld::new();
        world.set_weather(3); // Storm
        assert_eq!(world.weather_id, 3);
        assert!((world.rain_intensity - 1.0).abs() < 1e-4);

        let now = Instant::now();
        // Step 60 ticks at 16.6ms (1.0s total) while weather_phase_sec is in [0.0..1.0):
        // manual storm weather MUST NOT be overwritten back to 0 (Clear)
        for _ in 0..60 {
            world.step(0.0166, &[], now);
        }
        assert_eq!(world.weather_id, 3);
        assert!(world.rain_intensity > 0.99);
    }

    // ── Real-Road Graph AI Traffic Tests (HAT 3 Phase 3A) ────────────────────

    #[test]
    fn test_road_ai_right_lane_offset_and_elevation_interpolation() {
        // Sloped Eastbound highway segment: (0, y=10, 0) -> (300, y=40, 0)
        // Traveling East (forward=true): right normal is +Z (South), so lane_offset = +3.5m => z = +3.5m!
        // Traveling West (forward=false): right normal is -Z (North), so lane_offset = +3.5m => z = -3.5m!
        let seg = RoadSegment::new_3d(0.0, 10.0, 0.0, 300.0, 40.0, 0.0).unwrap();
        let graph = RoadGraph::from_segments(vec![seg]);
        let mut world = ServerWorld::with_road_graph(Some(graph));
        let now = Instant::now();

        // Place player off to the side at (150, 25, 80) so AI spawns freely on the road
        let player = make_test_player(1, 150.0, 80.0);
        world.step(0.05, &[player], now);
        assert!(world.active_road_ai_count() > 0, "expected AI vehicles spawned on road segment");

        let pkt = world.build_ai_traffic_packet_for_player(150.0, 25.0, 80.0, 500.0, 1);
        assert!(pkt.count > 0);
        for i in 0..pkt.count as usize {
            let v = pkt.vehicles[i];
            let vx = v.pos_x;
            let vy = v.pos_y;
            let vz = v.pos_z;
            let vh = v.heading;
            let expected_y = 10.0 + 30.0 * (vx / 300.0).clamp(0.0, 1.0);
            assert!(
                (vy - expected_y).abs() < 0.25,
                "elevation Y must interpolate along sloped road: x={:.1}, got y={:.2}, expected {:.2}",
                vx, vy, expected_y
            );
            if (vh - 90.0).abs() < 5.0 {
                assert!(
                    (vz - DEFAULT_LANE_OFFSET_M).abs() < 0.1,
                    "eastbound AI must stay in right (+Z) lane, got z={:.2}",
                    vz
                );
            } else {
                assert!(
                    (vh - 270.0).abs() < 5.0,
                    "westbound AI heading must be ~270 deg, got {:.1}",
                    vh
                );
                assert!(
                    (vz + DEFAULT_LANE_OFFSET_M).abs() < 0.1,
                    "westbound AI must stay in right (-Z) lane, got z={:.2}",
                    vz
                );
            }
        }
    }

    #[test]
    fn test_road_ai_smooth_junction_transition_and_curvature_heading() {
        // 3-segment curved road turning smoothly from North (0°) -> NE (45°) -> East (90°)
        let segs = vec![
            RoadSegment::new_3d(0.0, 15.0, 100.0, 0.0, 15.0, 0.0).unwrap(),      // North (0°)
            RoadSegment::new_3d(0.0, 15.0, 0.0, 70.71, 18.0, -70.71).unwrap(),   // NE (45°)
            RoadSegment::new_3d(70.71, 18.0, -70.71, 170.71, 20.0, -70.71).unwrap(), // East (90°)
        ];
        let graph = RoadGraph::from_segments(segs);
        let mut world = ServerWorld::with_road_graph(Some(graph));
        let now = Instant::now();

        // Inject a single deterministic AI vehicle on segment 0 heading North near the junction
        world.road_vehicles.push(RoadAiVehicle {
            ai_id: ROAD_AI_ID_BASE + 1,
            vehicle_type: 0,
            seg_idx: 0,
            forward: true,
            s_along: 85.0,
            lane_offset_m: DEFAULT_LANE_OFFSET_M,
            base_speed_kph: 72.0, // 20 m/s
            current_speed_kph: 72.0,
            pos_x: DEFAULT_LANE_OFFSET_M,
            pos_y: 15.0,
            pos_z: 15.0,
            heading_deg: 0.0,
            flags: 0,
            last_active: now,
            next_choice: world.road_graph.as_ref().unwrap().find_next_segment(0, true, 1),
            bridge: None,
            rng_state: 42,
            dead_ended: false,
        });

        // Step 6 seconds at 20 Hz (no players needed if we refresh last_active = now)
        let mut max_step_jump = 0.0f64;
        let mut prev_x = world.road_vehicles[0].pos_x;
        let mut prev_z = world.road_vehicles[0].pos_z;
        let mut saw_seg1 = false;
        let mut saw_seg2 = false;

        for _ in 0..140 {
            world.step(0.05, &[], now);
            assert_eq!(world.road_vehicles.len(), 1, "AI must transition seamlessly across connected segments");
            let v = &world.road_vehicles[0];
            let jump = (v.pos_x - prev_x).hypot(v.pos_z - prev_z);
            if jump > max_step_jump {
                max_step_jump = jump;
            }
            prev_x = v.pos_x;
            prev_z = v.pos_z;
            if v.seg_idx == 1 {
                saw_seg1 = true;
            }
            if v.seg_idx == 2 {
                saw_seg2 = true;
                // Step 10 more ticks (0.5s) into segment 2 so smooth turn-rate limiting completes alignment
                for _ in 0..10 {
                    world.step(0.05, &[], now);
                }
                break;
            }
        }
        assert!(saw_seg1, "AI must transition from segment 0 to segment 1");
        assert!(saw_seg2, "AI must transition from segment 1 to segment 2");
        assert!(
            max_step_jump < 6.0,
            "junction transition must not teleport (max step {:.2}m)",
            max_step_jump
        );
        let final_v = &world.road_vehicles[0];
        assert!(
            (final_v.heading_deg - 90.0).abs() < 15.0,
            "heading should smoothly align toward East (90°), got {:.1}°",
            final_v.heading_deg
        );
        assert!(
            final_v.pos_y > 17.5 && final_v.pos_y <= 20.1,
            "elevation should rise smoothly to ~18..20m, got {:.2}",
            final_v.pos_y
        );
    }

    #[test]
    fn test_road_ai_headway_spacing_and_brake_light_flag() {
        // Straight 400m Eastbound road with a slow Truck ahead and a fast Car behind it
        let seg = RoadSegment::new_3d(0.0, 10.0, 0.0, 400.0, 10.0, 0.0).unwrap();
        let graph = RoadGraph::from_segments(vec![seg]);
        let mut world = ServerWorld::with_road_graph(Some(graph));
        let now = Instant::now();

        // Leader: slow truck at s=100m, 40 kph
        world.road_vehicles.push(RoadAiVehicle {
            ai_id: ROAD_AI_ID_BASE + 10,
            vehicle_type: 1,
            seg_idx: 0,
            forward: true,
            s_along: 100.0,
            lane_offset_m: DEFAULT_LANE_OFFSET_M,
            base_speed_kph: 40.0,
            current_speed_kph: 40.0,
            pos_x: 100.0,
            pos_y: 10.0,
            pos_z: DEFAULT_LANE_OFFSET_M,
            heading_deg: 90.0,
            flags: 0,
            last_active: now,
            next_choice: None,
            bridge: None,
            rng_state: 1,
            dead_ended: false,
        });

        // Follower: fast car 22m behind (s=78m), 100 kph
        world.road_vehicles.push(RoadAiVehicle {
            ai_id: ROAD_AI_ID_BASE + 11,
            vehicle_type: 0,
            seg_idx: 0,
            forward: true,
            s_along: 78.0,
            lane_offset_m: DEFAULT_LANE_OFFSET_M,
            base_speed_kph: 100.0,
            current_speed_kph: 100.0,
            pos_x: 78.0,
            pos_y: 10.0,
            pos_z: DEFAULT_LANE_OFFSET_M,
            heading_deg: 90.0,
            flags: 0,
            last_active: now,
            next_choice: None,
            bridge: None,
            rng_state: 2,
            dead_ended: false,
        });

        let mut saw_brake_light = false;
        let mut min_gap = f64::INFINITY;
        for _ in 0..80 {
            world.step(0.05, &[], now);
            assert_eq!(world.road_vehicles.len(), 2);
            let leader = &world.road_vehicles[0];
            let follower = &world.road_vehicles[1];
            let gap = leader.s_along - follower.s_along;
            if gap < min_gap {
                min_gap = gap;
            }
            if (follower.flags & 0x02) != 0 {
                saw_brake_light = true;
            }
        }
        assert!(
            min_gap > 10.0,
            "headway spacing must prevent stacking (min gap {:.2}m)",
            min_gap
        );
        assert!(saw_brake_light, "braking follower must raise brake light flag 0x02");
        assert!(
            world.road_vehicles[1].current_speed_kph <= 50.0,
            "follower must slow down behind 40 kph leader, got {:.1} kph",
            world.road_vehicles[1].current_speed_kph
        );
    }

    #[test]
    fn test_road_ai_crowded_zone_damping_over_15_players() {
        // Dense grid of real-road segments around (0, 0) AND a remote uncongested road at (5000, 5000)
        let mut segs = Vec::new();
        for k in -4..=4 {
            let z = (k as f64) * 60.0;
            segs.push(RoadSegment::new_3d(-300.0, 20.0, z, 0.0, 20.0, z).unwrap());
            segs.push(RoadSegment::new_3d(0.0, 20.0, z, 300.0, 20.0, z).unwrap());
        }
        for k in -2..=2 {
            let z = 5000.0 + (k as f64) * 60.0;
            segs.push(RoadSegment::new_3d(4700.0, 20.0, z, 5300.0, 20.0, z).unwrap());
        }

        let mut world = ServerWorld::with_road_graph(Some(RoadGraph::from_segments(segs)));
        let now = Instant::now();

        // 14 players -> full AI traffic
        let mut players: Vec<PlayerSyncPacket> = (1..=14)
            .map(|i| make_test_player(i, (i as f64) * 5.0, 0.0))
            .collect();
        players.push(make_test_player(99, 5000.0, 5000.0));
        world.step(0.05, &players, now);
        let c14 = world.build_ai_traffic_packet_for_player(30.0, 20.0, 0.0, 500.0, 14).count;
        assert!(c14 >= 8, "14 players should keep full road AI traffic, got {}", c14);

        // 20 players -> capped <= 4
        for i in 15..=20 {
            players.push(make_test_player(i, (i as f64) * 5.0, 10.0));
        }
        world.step(0.05, &players, now);
        let c20 = world.build_ai_traffic_packet_for_player(30.0, 20.0, 0.0, 500.0, 20).count;
        assert!(c20 <= 4 && c20 > 0, "20 players should dampen road AI to <= 4, got {}", c20);

        // 25 players -> 0 AI in crowded zone, remote driver STILL has road AI!
        for i in 21..=25 {
            players.push(make_test_player(i, (i as f64) * 5.0, 20.0));
        }
        world.step(0.05, &players, now);
        let c25 = world.build_ai_traffic_packet_for_player(30.0, 20.0, 0.0, 500.0, 25).count;
        assert_eq!(c25, 0, "25+ players must suppress all road AI in crowded zone");
        let c_remote = world.build_ai_traffic_packet_for_player(5000.0, 20.0, 5000.0, 500.0, 1).count;
        assert!(c_remote >= 6, "uncongested remote road must retain full AI traffic, got {}", c_remote);
    }

    #[test]
    fn test_road_ai_missing_file_fallback_safe() {
        // Loading a nonexistent path must return Err cleanly and world falls back to corridors without panicking
        let res = RoadGraph::load_from_file("__nonexistent_roads_file_404__.bin");
        assert!(res.is_err());

        let mut world = ServerWorld::with_road_graph(res.ok());
        assert!(!world.has_road_graph());
        let now = Instant::now();
        let p = make_test_player(1, 1000.0, 1000.0);
        world.step(0.1, &[p], now);
        let pkt = world.build_ai_traffic_packet_for_player(1000.0, 20.0, 1000.0, 500.0, 1);
        assert_eq!(pkt.count, 6, "missing roads.bin must fall back cleanly to 6-slot corridor");
    }
}

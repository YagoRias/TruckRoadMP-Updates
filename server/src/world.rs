//! server/src/world.rs
//!
//! Server-Authoritative Environment (Game Time, Weather/Rain) & AI Traffic Simulation Engine.

use std::collections::HashMap;
use std::time::Instant;

use truckroad_shared::{
    AiTrafficSyncPacket, AiTrafficVehicleEntry, PacketType, PlayerSyncPacket, WorldStateSyncPacket,
    MAGIC_HEADER, MAX_AI_TRAFFIC_PER_PACKET,
};

pub const AI_ID_BASE: u32 = 900_000;
const SLOTS_PER_CORRIDOR: usize = 6; // 3 forward, 3 oncoming

#[derive(Debug, Clone)]
struct AiCorridor {
    anchor_x: f64,
    anchor_y: f64,
    anchor_z: f64,
    heading_deg: f32,
    last_active: Instant,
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
    flags: u8,        // Bit 0: headlights, Bit 1: brake, Bit 2: blinker_l, Bit 3: blinker_r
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
        }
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
            return;
        }

        // 3. Ensure active road corridors exist around every active player
        let is_night_or_rain = {
            let mins = self.game_time_minutes();
            mins < 390 || mins >= 1170 || self.rain_intensity > 0.25
        };

        for sync in active_syncs {
            let cell_x = (sync.pos_x / 400.0).floor() as i32;
            let cell_z = (sync.pos_z / 400.0).floor() as i32;
            let key = (cell_x, cell_z);

            let corridor = self.corridors.entry(key).or_insert_with(|| {
                let seq = self.next_corridor_seq;
                self.next_corridor_seq = self.next_corridor_seq.wrapping_add(1);
                Self::create_corridor(seq, sync.pos_x, sync.pos_y, sync.pos_z, sync.heading)
            });

            corridor.last_active = now;
            // Smoothly adapt corridor height to road elevation
            corridor.anchor_y = corridor.anchor_y * 0.95 + sync.pos_y * 0.05;
        }

        // Prune corridors with no nearby players for > 10 seconds
        self.corridors
            .retain(|_, c| now.duration_since(c.last_active).as_secs() <= 10);

        // 4. Step each AI vehicle along its corridor with player & inter-AI collision avoidance
        for corridor in self.corridors.values_mut() {
            let h_rad = (corridor.heading_deg as f64).to_radians();
            let fwd_x = h_rad.sin();
            let fwd_z = -h_rad.cos();
            let right_x = h_rad.cos();
            let right_z = h_rad.sin();

            let snapshot = corridor.vehicles;

            for idx in 0..SLOTS_PER_CORRIDOR {
                let slot = &mut corridor.vehicles[idx];
                let wx = corridor.anchor_x + fwd_x * slot.s_offset + right_x * slot.lane_offset;
                let wz = corridor.anchor_z + fwd_z * slot.s_offset + right_z * slot.lane_offset;

                // Check if any real player is directly ahead in the same lane (< 36m)
                let mut must_brake = false;
                let mut leader_speed_opt: Option<f32> = None;
                let v_fwd_x = fwd_x * slot.direction;
                let v_fwd_z = fwd_z * slot.direction;

                for p in active_syncs {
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
                                    leader_speed_opt.map_or(other.current_speed_kph, |cur| cur.min(other.current_speed_kph)),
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

    fn create_corridor(seq: u32, x: f64, y: f64, z: f64, heading_deg: f32) -> AiCorridor {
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
            last_active: Instant::now(),
            vehicles,
        }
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

    /// Build an `AiTrafficSyncPacket` containing up to 16 nearest AI vehicles within `aoi_radius_m` of `(px, py, pz)`
    pub fn build_ai_traffic_packet_for_player(
        &self,
        px: f64,
        py: f64,
        pz: f64,
        aoi_radius_m: f32,
    ) -> AiTrafficSyncPacket {
        let mut entries: [AiTrafficVehicleEntry; MAX_AI_TRAFFIC_PER_PACKET] =
            unsafe { std::mem::zeroed() };
        if !self.ai_traffic_enabled {
            return AiTrafficSyncPacket {
                magic: MAGIC_HEADER,
                packet_type: PacketType::AiTrafficSync as u8,
                server_tick: self.server_tick,
                count: 0,
                vehicles: entries,
            };
        }

        let max_sq = (aoi_radius_m as f64) * (aoi_radius_m as f64);
        let mut candidates: Vec<(f64, AiTrafficVehicleEntry)> = Vec::with_capacity(24);

        for corridor in self.corridors.values() {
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

            for slot in &corridor.vehicles {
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
        let count = candidates.len().min(MAX_AI_TRAFFIC_PER_PACKET);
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

        let ai_pkt = world.build_ai_traffic_packet_for_player(1000.0, 25.0, -2000.0, 500.0);
        assert_eq!(ai_pkt.count, 6);
        let first_id = ai_pkt.vehicles[0].ai_id;
        assert!(first_id >= AI_ID_BASE);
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
}


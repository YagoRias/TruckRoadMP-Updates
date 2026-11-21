//! server/src/road_events.rs
//!
//! Server-Authoritative Dynamic Road Events (DOS Phase 1).
//! Implements `docs/ROAD_EVENTS_DESIGN.md` §3.2, §4, §5.2–§5.3:
//!  - Monotonic UIDs & TTL lifecycle (`Announced` 10s -> `Active` -> `Clearing` 15s -> `Expired`)
//!  - Secondary 1000 m AOI enter / 1150 m exit hysteresis per player (`known_road_events`)
//!  - Immediate push on state change + 5 s reconciliation heartbeat
//!  - `/roadevent spawn|clear|list` command parser & admin helpers

use std::collections::{HashMap, HashSet};

use truckroad_shared::{
    is_valid_cutscene_token_bytes, PacketType, RoadEventDespawnPacket, RoadEventSyncPacket,
    MAGIC_HEADER, MAX_CUTSCENE_TOKENS_PER_EVENT, MAX_CUTSCENE_TOKEN_LEN,
    ROAD_EVENT_CLASS_ACCIDENT, ROAD_EVENT_CLASS_BREAKDOWN, ROAD_EVENT_CLASS_FULL_DETOUR,
    ROAD_EVENT_CLASS_POLICE_STOP, ROAD_EVENT_CLASS_ROADWORK, ROAD_EVENT_DESPAWN_ADMIN_CLEARED,
    ROAD_EVENT_DESPAWN_EXPIRED, ROAD_EVENT_DESPAWN_LEFT_AOI, ROAD_EVENT_FLAG_EMERGENCY_LIGHTS,
    ROAD_EVENT_FLAG_SPEED_LIMIT_50, ROAD_EVENT_SEVERITY_FULL_CLOSURE,
    ROAD_EVENT_SEVERITY_SHOULDER_ONLY,
    ROAD_EVENT_SEVERITY_SINGLE_LANE, ROAD_EVENT_STATE_ACTIVE, ROAD_EVENT_STATE_ANNOUNCED,
    ROAD_EVENT_STATE_CLEARING,
};

pub const ROAD_EVENT_AOI_ENTER_M: f64 = 1000.0;
pub const ROAD_EVENT_AOI_EXIT_M: f64 = 1150.0;
pub const ROAD_EVENT_GRID_CELL_M: f64 = 1000.0;

pub const ROAD_EVENT_ANNOUNCED_MS: u64 = 10_000;
pub const ROAD_EVENT_CLEARING_MS: u64 = 15_000;
pub const ROAD_EVENT_HEARTBEAT_MS: u64 = 5_000;

pub const MAX_ACTIVE_ROAD_EVENTS: usize = 32;
pub const MAX_EVENTS_PER_CLIENT: usize = 16;
pub const DEFAULT_ROAD_EVENT_TTL_SEC: u64 = 600;
pub const DEFAULT_WARNING_DISTANCE_M: u16 = 800;

#[derive(Debug, Clone)]
pub struct RoadEvent {
    pub event_uid: u64,
    pub road_node_uid: u64,
    pub world_pos: [f64; 3],
    pub yaw: f32, // radians, 0 = North (-Z), clockwise
    pub blocked_lane_mask: u16,
    pub event_class: u8,
    pub event_state: u8,
    pub severity: u8,
    pub spawn_ts_ms: u64,
    pub expire_ts_ms: u64,
    pub warning_distance_m: u16,
    pub flags: u16,
    pub cutscene_tokens: Vec<String>,
}

impl RoadEvent {
    pub fn class_label(event_class: u8) -> &'static str {
        match event_class {
            ROAD_EVENT_CLASS_ROADWORK => "Roadwork",
            ROAD_EVENT_CLASS_BREAKDOWN => "Breakdown",
            ROAD_EVENT_CLASS_POLICE_STOP => "PoliceStop",
            ROAD_EVENT_CLASS_ACCIDENT => "Accident",
            ROAD_EVENT_CLASS_FULL_DETOUR => "FullDetour",
            _ => "RoadEvent",
        }
    }

    pub fn state_label(event_state: u8) -> &'static str {
        match event_state {
            ROAD_EVENT_STATE_ANNOUNCED => "Announced",
            ROAD_EVENT_STATE_ACTIVE => "Active",
            ROAD_EVENT_STATE_CLEARING => "Clearing",
            _ => "Unknown",
        }
    }

    pub fn to_sync_packet(&self, sequence: u32) -> RoadEventSyncPacket {
        let mut token_list = [[0u8; MAX_CUTSCENE_TOKEN_LEN]; MAX_CUTSCENE_TOKENS_PER_EVENT];
        let mut count = 0usize;
        for tok in &self.cutscene_tokens {
            if count >= MAX_CUTSCENE_TOKENS_PER_EVENT {
                break;
            }
            let mut slot = [0u8; MAX_CUTSCENE_TOKEN_LEN];
            let bytes = tok.as_bytes();
            let copy_len = bytes.len().min(MAX_CUTSCENE_TOKEN_LEN - 1);
            slot[..copy_len].copy_from_slice(&bytes[..copy_len]);
            if is_valid_cutscene_token_bytes(&slot) {
                token_list[count] = slot;
                count += 1;
            }
        }

        RoadEventSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::RoadEventSync as u8,
            sequence,
            event_uid: self.event_uid,
            road_node_uid: self.road_node_uid,
            world_pos: self.world_pos,
            yaw: self.yaw,
            blocked_lane_mask: self.blocked_lane_mask,
            event_class: self.event_class,
            event_state: self.event_state,
            severity: self.severity,
            token_count: count as u8,
            spawn_ts_ms: self.spawn_ts_ms,
            expire_ts_ms: self.expire_ts_ms,
            warning_distance_m: self.warning_distance_m,
            flags: self.flags,
            cutscene_token_list: token_list,
        }
    }
}

/// Delta produced when `RoadEventManager::step` advances event lifecycles.
#[derive(Debug, Default, Clone)]
pub struct RoadEventStepDelta {
    pub state_changed_uids: Vec<u64>,
    pub expired_events: Vec<(u64, u8)>, // (event_uid, despawn_reason)
}

#[derive(Debug, Clone, PartialEq)]
pub enum RoadEventCommand {
    Spawn {
        event_class: u8,
        ttl_sec: u64,
        explicit_pos: Option<[f64; 3]>,
        explicit_yaw_deg: Option<f32>,
    },
    ClearAll,
    ClearUid(u64),
    List,
}

/// Parses `/roadevent` chat commands:
/// - `/roadevent spawn [accident|roadwork|lane|police|breakdown|detour] [ttl_sec] [x y z]`
/// - `/roadevent clear [uid|all]`
/// - `/roadevent list`
pub fn parse_roadevent_command(input: &str) -> Option<RoadEventCommand> {
    let trimmed = input.trim();
    let mut parts = trimmed.split_whitespace();
    let head = parts.next()?.to_ascii_lowercase();
    if head != "/roadevent" && head != "/yololay" {
        return None;
    }

    let sub = parts.next().unwrap_or("list").to_ascii_lowercase();
    match sub.as_str() {
        "list" | "ls" | "status" => Some(RoadEventCommand::List),
        "clear" | "temizle" | "remove" | "del" => match parts.next() {
            None => Some(RoadEventCommand::ClearAll),
            Some(arg) if arg.eq_ignore_ascii_case("all") || arg.eq_ignore_ascii_case("hepsi") => {
                Some(RoadEventCommand::ClearAll)
            }
            Some(arg) => arg.parse::<u64>().ok().map(RoadEventCommand::ClearUid),
        },
        "spawn" | "add" | "olustur" => {
            let args: Vec<&str> = parts.collect();
            let mut idx = 0usize;
            let mut event_class = ROAD_EVENT_CLASS_ROADWORK;
            if idx < args.len() {
                if let Some(cls) = parse_event_class_token(args[idx]) {
                    event_class = cls;
                    idx += 1;
                }
            }

            let mut ttl_sec = DEFAULT_ROAD_EVENT_TTL_SEC;
            let mut explicit_pos = None;
            let remaining = &args[idx..];
            if remaining.len() >= 4 {
                if let (Ok(ttl), Ok(x), Ok(y), Ok(z)) = (
                    remaining[0].parse::<u64>(),
                    remaining[1].parse::<f64>(),
                    remaining[2].parse::<f64>(),
                    remaining[3].parse::<f64>(),
                ) {
                    if x.is_finite()
                        && y.is_finite()
                        && z.is_finite()
                        && x.abs() <= 2_000_000.0
                        && y.abs() <= 2_000_000.0
                        && z.abs() <= 2_000_000.0
                    {
                        ttl_sec = ttl.clamp(30, 7200);
                        explicit_pos = Some([x, y, z]);
                    }
                }
            } else if remaining.len() == 3 {
                if let (Ok(x), Ok(y), Ok(z)) = (
                    remaining[0].parse::<f64>(),
                    remaining[1].parse::<f64>(),
                    remaining[2].parse::<f64>(),
                ) {
                    if x.is_finite()
                        && y.is_finite()
                        && z.is_finite()
                        && x.abs() <= 2_000_000.0
                        && y.abs() <= 2_000_000.0
                        && z.abs() <= 2_000_000.0
                    {
                        explicit_pos = Some([x, y, z]);
                    }
                }
            } else if !remaining.is_empty() {
                if let Ok(ttl) = remaining[0].parse::<u64>() {
                    ttl_sec = ttl.clamp(30, 7200);
                }
            }

            Some(RoadEventCommand::Spawn {
                event_class,
                ttl_sec,
                explicit_pos,
                explicit_yaw_deg: None,
            })
        }
        _ => None,
    }
}

fn parse_event_class_token(token: &str) -> Option<u8> {
    match token.to_ascii_lowercase().as_str() {
        "roadwork" | "work" | "calisma" | "lane" | "serit" | "0" => Some(ROAD_EVENT_CLASS_ROADWORK),
        "breakdown" | "ariza" | "shoulder" | "1" => Some(ROAD_EVENT_CLASS_BREAKDOWN),
        "police" | "policestop" | "polis" | "2" => Some(ROAD_EVENT_CLASS_POLICE_STOP),
        "accident" | "crash" | "kaza" | "3" => Some(ROAD_EVENT_CLASS_ACCIDENT),
        "detour" | "fulldetour" | "closure" | "kapali" | "4" => Some(ROAD_EVENT_CLASS_FULL_DETOUR),
        _ => None,
    }
}

fn default_preset_for_class(event_class: u8) -> (u16, u8, u16, Vec<String>) {
    match event_class {
        ROAD_EVENT_CLASS_BREAKDOWN => (
            1u16 << 6, // Forward hard shoulder
            ROAD_EVENT_SEVERITY_SHOULDER_ONLY,
            ROAD_EVENT_FLAG_EMERGENCY_LIGHTS,
            vec!["trmp_cones_shoulder".into(), "trmp_van_hazard".into()],
        ),
        ROAD_EVENT_CLASS_POLICE_STOP => (
            1u16 << 6, // Forward hard shoulder
            ROAD_EVENT_SEVERITY_SHOULDER_ONLY,
            ROAD_EVENT_FLAG_EMERGENCY_LIGHTS | ROAD_EVENT_FLAG_SPEED_LIMIT_50,
            vec!["trmp_police_car".into(), "trmp_cones_shoulder".into()],
        ),
        ROAD_EVENT_CLASS_ACCIDENT => (
            (1u16 << 0) | (1u16 << 6), // Right lane + shoulder
            ROAD_EVENT_SEVERITY_SINGLE_LANE,
            ROAD_EVENT_FLAG_EMERGENCY_LIGHTS | ROAD_EVENT_FLAG_SPEED_LIMIT_50,
            vec![
                "trmp_cones_merge_r".into(),
                "trmp_barrier_stripe".into(),
                "trmp_arrow_board".into(),
            ],
        ),
        ROAD_EVENT_CLASS_FULL_DETOUR => (
            0x0003u16, // 2 forward lanes
            ROAD_EVENT_SEVERITY_FULL_CLOSURE,
            ROAD_EVENT_FLAG_EMERGENCY_LIGHTS | ROAD_EVENT_FLAG_SPEED_LIMIT_50,
            vec![
                "trmp_barrier_full".into(),
                "trmp_arrow_board".into(),
                "trmp_cones_merge_r".into(),
            ],
        ),
        _ => (
            // Roadwork / Lane closure (default)
            1u16 << 0, // Rightmost forward lane
            ROAD_EVENT_SEVERITY_SINGLE_LANE,
            ROAD_EVENT_FLAG_EMERGENCY_LIGHTS | ROAD_EVENT_FLAG_SPEED_LIMIT_50,
            vec![
                "trmp_cones_merge_r".into(),
                "trmp_arrow_board".into(),
                "trmp_barrier_stripe".into(),
            ],
        ),
    }
}

/// Computes a default spawn point `ahead_m` meters ahead of a player's pose.
pub fn compute_position_ahead(pos: [f64; 3], heading_deg: f32, ahead_m: f64) -> ([f64; 3], f32) {
    let h_rad = (heading_deg as f64).to_radians();
    let ex = pos[0] + h_rad.sin() * ahead_m;
    let ey = pos[1];
    let ez = pos[2] - h_rad.cos() * ahead_m;
    ([ex, ey, ez], h_rad as f32)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
struct EventGridKey {
    gx: i32,
    gz: i32,
}

pub struct RoadEventManager {
    events: HashMap<u64, RoadEvent>,
    event_grid: HashMap<EventGridKey, Vec<u64>>,
    next_event_uid: u64,
    sequence: u32,
}

impl RoadEventManager {
    pub fn new() -> Self {
        Self {
            events: HashMap::new(),
            event_grid: HashMap::new(),
            next_event_uid: 1,
            sequence: 0,
        }
    }

    fn grid_key(x: f64, z: f64) -> EventGridKey {
        EventGridKey {
            gx: (x / ROAD_EVENT_GRID_CELL_M).floor() as i32,
            gz: (z / ROAD_EVENT_GRID_CELL_M).floor() as i32,
        }
    }

    fn rebuild_grid(&mut self) {
        self.event_grid.clear();
        for (&uid, ev) in &self.events {
            let key = Self::grid_key(ev.world_pos[0], ev.world_pos[2]);
            self.event_grid.entry(key).or_default().push(uid);
        }
    }

    pub fn active_count(&self) -> usize {
        self.events.len()
    }

    #[allow(dead_code)]
    pub fn get(&self, uid: u64) -> Option<&RoadEvent> {
        self.events.get(&uid)
    }

    #[allow(dead_code)]
    pub fn iter(&self) -> impl Iterator<Item = &RoadEvent> {
        self.events.values()
    }

    /// Spawns a new authoritative road event. Enforces `MAX_ACTIVE_ROAD_EVENTS` cap and
    /// finite ETS2 world coordinate bounds.
    pub fn spawn_event(
        &mut self,
        now_ms: u64,
        world_pos: [f64; 3],
        yaw: f32,
        event_class: u8,
        ttl_sec: u64,
        road_node_uid: u64,
    ) -> Option<RoadEvent> {
        if !yaw.is_finite()
            || !world_pos.iter().all(|c| c.is_finite() && c.abs() <= 2_000_000.0)
        {
            return None;
        }
        // Evict oldest expiring event if at global cap
        if self.events.len() >= MAX_ACTIVE_ROAD_EVENTS {
            if let Some(oldest_uid) = self
                .events
                .values()
                .min_by_key(|e| e.expire_ts_ms)
                .map(|e| e.event_uid)
            {
                self.events.remove(&oldest_uid);
            }
        }

        let uid = self.next_event_uid;
        self.next_event_uid += 1;

        let clamped_class = event_class.min(ROAD_EVENT_CLASS_FULL_DETOUR);
        let (blocked_lane_mask, severity, flags, cutscene_tokens) =
            default_preset_for_class(clamped_class);

        let safe_ttl_ms = ttl_sec.clamp(30, 7200) * 1000;
        let spawn_ts_ms = now_ms.saturating_add(ROAD_EVENT_ANNOUNCED_MS);
        let expire_ts_ms = now_ms.saturating_add(safe_ttl_ms);

        let ev = RoadEvent {
            event_uid: uid,
            road_node_uid,
            world_pos,
            yaw,
            blocked_lane_mask,
            event_class: clamped_class,
            event_state: ROAD_EVENT_STATE_ANNOUNCED,
            severity,
            spawn_ts_ms,
            expire_ts_ms,
            warning_distance_m: DEFAULT_WARNING_DISTANCE_M,
            flags,
            cutscene_tokens,
        };
        self.events.insert(uid, ev.clone());
        self.rebuild_grid();
        Some(ev)
    }

    /// Admin-clears a single road event by UID. Returns `Some((uid, AdminCleared))` if removed.
    pub fn clear_event(&mut self, event_uid: u64) -> Option<(u64, u8)> {
        if self.events.remove(&event_uid).is_some() {
            self.rebuild_grid();
            Some((event_uid, ROAD_EVENT_DESPAWN_ADMIN_CLEARED))
        } else {
            None
        }
    }

    /// Admin-clears all active road events. Returns all removed `(uid, AdminCleared)` pairs.
    pub fn clear_all(&mut self) -> Vec<(u64, u8)> {
        let mut removed: Vec<(u64, u8)> = self
            .events
            .keys()
            .map(|&uid| (uid, ROAD_EVENT_DESPAWN_ADMIN_CLEARED))
            .collect();
        removed.sort_by_key(|&(uid, _)| uid);
        self.events.clear();
        self.event_grid.clear();
        removed
    }

    /// Advances the lifecycle state machine (`Announced` -> `Active` -> `Clearing` -> `Expired`).
    pub fn step(&mut self, now_ms: u64) -> RoadEventStepDelta {
        let mut delta = RoadEventStepDelta::default();
        let mut to_remove = Vec::new();

        for (&uid, ev) in self.events.iter_mut() {
            if now_ms >= ev.expire_ts_ms {
                to_remove.push(uid);
                delta.expired_events.push((uid, ROAD_EVENT_DESPAWN_EXPIRED));
                continue;
            }
            let next_state = if now_ms < ev.spawn_ts_ms {
                ROAD_EVENT_STATE_ANNOUNCED
            } else if now_ms.saturating_add(ROAD_EVENT_CLEARING_MS) >= ev.expire_ts_ms {
                ROAD_EVENT_STATE_CLEARING
            } else {
                ROAD_EVENT_STATE_ACTIVE
            };
            if ev.event_state != next_state {
                ev.event_state = next_state;
                delta.state_changed_uids.push(uid);
            }
        }

        if !to_remove.is_empty() {
            for uid in to_remove {
                self.events.remove(&uid);
            }
            self.rebuild_grid();
        }
        delta
    }

    fn query_grid_within(&self, px: f64, pz: f64, radius_m: f64) -> Vec<(f64, u64)> {
        if !px.is_finite() || !pz.is_finite() || radius_m <= 0.0 {
            return Vec::new();
        }
        let center = Self::grid_key(px, pz);
        let r_cells = (radius_m / ROAD_EVENT_GRID_CELL_M).ceil().min(10.0) as i32;
        let max_sq = radius_m * radius_m;
        let mut out = Vec::new();

        for dx in -r_cells..=r_cells {
            for dz in -r_cells..=r_cells {
                let key = EventGridKey {
                    gx: center.gx.saturating_add(dx),
                    gz: center.gz.saturating_add(dz),
                };
                if let Some(uids) = self.event_grid.get(&key) {
                    for &uid in uids {
                        if let Some(ev) = self.events.get(&uid) {
                            let ddx = ev.world_pos[0] - px;
                            let ddz = ev.world_pos[2] - pz;
                            let dist_sq = ddx * ddx + ddz * ddz;
                            if dist_sq <= max_sq {
                                out.push((dist_sq, uid));
                            }
                        }
                    }
                }
            }
        }

        out.sort_by(|a, b| a.0.partial_cmp(&b.0).unwrap_or(std::cmp::Ordering::Equal));
        out
    }

    fn next_seq(&mut self) -> u32 {
        self.sequence = self.sequence.wrapping_add(1);
        self.sequence
    }

    pub fn build_despawn_packet(&mut self, event_uid: u64, reason: u8) -> RoadEventDespawnPacket {
        RoadEventDespawnPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::RoadEventDespawn as u8,
            sequence: self.next_seq(),
            event_uid,
            reason,
            _reserved: [0; 3],
        }
    }

    /// Reconciles one player's `known_road_events` subscription against the secondary
    /// 1000 m enter / 1150 m exit AOI grid, state changes, despawns, and 5 s heartbeat.
    pub fn reconcile_player_aoi(
        &mut self,
        player_pos_xz: (f64, f64),
        known_events: &mut HashSet<u64>,
        changed_uids: &[u64],
        removed_events: &[(u64, u8)],
        force_heartbeat: bool,
    ) -> (Vec<RoadEventSyncPacket>, Vec<RoadEventDespawnPacket>) {
        let mut syncs = Vec::new();
        let mut despawns = Vec::new();
        let (px, pz) = player_pos_xz;

        // 1. Explicitly removed (expired / admin-cleared) events
        for &(uid, reason) in removed_events {
            if known_events.remove(&uid) {
                despawns.push(self.build_despawn_packet(uid, reason));
            }
        }

        // 2. Check existing subscriptions for 1150 m exit hysteresis, disappearance, or updates
        let existing: Vec<u64> = known_events.iter().copied().collect();
        let exit_sq = ROAD_EVENT_AOI_EXIT_M * ROAD_EVENT_AOI_EXIT_M;
        for uid in existing {
            match self.events.get(&uid).cloned() {
                None => {
                    known_events.remove(&uid);
                    despawns.push(self.build_despawn_packet(uid, ROAD_EVENT_DESPAWN_EXPIRED));
                }
                Some(ev) => {
                    let dx = ev.world_pos[0] - px;
                    let dz = ev.world_pos[2] - pz;
                    let dist_sq = dx * dx + dz * dz;
                    if dist_sq > exit_sq {
                        known_events.remove(&uid);
                        despawns.push(self.build_despawn_packet(uid, ROAD_EVENT_DESPAWN_LEFT_AOI));
                    } else if force_heartbeat || changed_uids.contains(&uid) {
                        let seq = self.next_seq();
                        syncs.push(ev.to_sync_packet(seq));
                    }
                }
            }
        }

        // 3. Discover newly entering events within 1000 m AOI
        let candidates = self.query_grid_within(px, pz, ROAD_EVENT_AOI_ENTER_M);
        for (_dist_sq, uid) in candidates {
            if known_events.len() >= MAX_EVENTS_PER_CLIENT {
                break;
            }
            if known_events.insert(uid) {
                if let Some(ev) = self.events.get(&uid).cloned() {
                    let seq = self.next_seq();
                    syncs.push(ev.to_sync_packet(seq));
                }
            }
        }

        (syncs, despawns)
    }

    pub fn format_list_summary(&self, now_ms: u64) -> String {
        if self.events.is_empty() {
            return "[RoadEvent] Aktif yol olayi yok.".to_string();
        }
        let mut sorted: Vec<&RoadEvent> = self.events.values().collect();
        sorted.sort_by_key(|e| e.event_uid);
        let items: Vec<String> = sorted
            .into_iter()
            .map(|e| {
                let rem_s = e.expire_ts_ms.saturating_sub(now_ms) / 1000;
                format!(
                    "#{} {}[{}] ({:.0},{:.0}) {}s",
                    e.event_uid,
                    RoadEvent::class_label(e.event_class),
                    RoadEvent::state_label(e.event_state),
                    e.world_pos[0],
                    e.world_pos[2],
                    rem_s
                )
            })
            .collect();
        format!("[RoadEvent] {} aktif olay: {}", self.events.len(), items.join(" | "))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_ttl_lifecycle_announced_active_clearing_expired() {
        let mut mgr = RoadEventManager::new();
        let t0 = 100_000u64;
        // 60 s TTL: [0..10s) Announced, [10s..45s) Active, [45s..60s) Clearing, >=60s Expired
        let ev = mgr
            .spawn_event(t0, [1000.0, 20.0, -2000.0], 0.5, ROAD_EVENT_CLASS_ACCIDENT, 60, 42)
            .expect("spawn must succeed");
        assert_eq!(ev.event_state, ROAD_EVENT_STATE_ANNOUNCED);
        assert_eq!(mgr.active_count(), 1);

        // At t0 + 9s -> still Announced, no change
        let d1 = mgr.step(t0 + 9_000);
        assert!(d1.state_changed_uids.is_empty());
        assert_eq!(mgr.get(ev.event_uid).unwrap().event_state, ROAD_EVENT_STATE_ANNOUNCED);

        // At t0 + 10s -> transitions to Active
        let d2 = mgr.step(t0 + 10_000);
        assert_eq!(d2.state_changed_uids, vec![ev.event_uid]);
        assert_eq!(mgr.get(ev.event_uid).unwrap().event_state, ROAD_EVENT_STATE_ACTIVE);

        // At t0 + 44s -> still Active
        let d3 = mgr.step(t0 + 44_000);
        assert!(d3.state_changed_uids.is_empty());

        // At t0 + 45s (15s remaining) -> transitions to Clearing
        let d4 = mgr.step(t0 + 45_000);
        assert_eq!(d4.state_changed_uids, vec![ev.event_uid]);
        assert_eq!(mgr.get(ev.event_uid).unwrap().event_state, ROAD_EVENT_STATE_CLEARING);

        // At t0 + 60s -> Expired & removed
        let d5 = mgr.step(t0 + 60_000);
        assert_eq!(d5.expired_events, vec![(ev.event_uid, ROAD_EVENT_DESPAWN_EXPIRED)]);
        assert_eq!(mgr.active_count(), 0);
    }

    #[test]
    fn test_dual_aoi_1000m_enter_and_1150m_exit_hysteresis() {
        let mut mgr = RoadEventManager::new();
        let ev = mgr
            .spawn_event(1000, [0.0, 0.0, 0.0], 0.0, ROAD_EVENT_CLASS_ROADWORK, 600, 1)
            .unwrap();
        let mut known = HashSet::new();

        // At 1050 m: outside 1000 m enter radius -> NOT sent yet
        let (s0, d0) = mgr.reconcile_player_aoi((1050.0, 0.0), &mut known, &[], &[], false);
        assert!(s0.is_empty());
        assert!(d0.is_empty());
        assert!(known.is_empty());

        // Move to 980 m: enters 1000 m AOI -> RoadEventSync pushed immediately!
        let (s1, d1) = mgr.reconcile_player_aoi((980.0, 0.0), &mut known, &[], &[], false);
        assert_eq!(s1.len(), 1);
        assert_eq!({ s1[0].event_uid }, ev.event_uid);
        assert!(d1.is_empty());
        assert!(known.contains(&ev.event_uid));

        // Move back out to 1100 m (inside 1150 m exit hysteresis): MUST stay subscribed (no thrashing!)
        let (s2, d2) = mgr.reconcile_player_aoi((1100.0, 0.0), &mut known, &[], &[], false);
        assert!(s2.is_empty());
        assert!(d2.is_empty());
        assert!(known.contains(&ev.event_uid));

        // Heartbeat at 1100 m: re-syncs known event
        let (s_hb, d_hb) = mgr.reconcile_player_aoi((1100.0, 0.0), &mut known, &[], &[], true);
        assert_eq!(s_hb.len(), 1);
        assert!(d_hb.is_empty());

        // State change push at 1100 m: pushes immediately even without heartbeat
        let (s_chg, _) = mgr.reconcile_player_aoi((1100.0, 0.0), &mut known, &[ev.event_uid], &[], false);
        assert_eq!(s_chg.len(), 1);

        // Move beyond 1150 m (1160 m): despawns cleanly with reason LeftAoi!
        let (s3, d3) = mgr.reconcile_player_aoi((1160.0, 0.0), &mut known, &[], &[], false);
        assert!(s3.is_empty());
        assert_eq!(d3.len(), 1);
        assert_eq!({ d3[0].event_uid }, ev.event_uid);
        assert_eq!(d3[0].reason, ROAD_EVENT_DESPAWN_LEFT_AOI);
        assert!(known.is_empty());
    }

    #[test]
    fn test_roadevent_command_parser_and_admin_clear() {
        assert_eq!(
            parse_roadevent_command("/roadevent spawn accident 300"),
            Some(RoadEventCommand::Spawn {
                event_class: ROAD_EVENT_CLASS_ACCIDENT,
                ttl_sec: 300,
                explicit_pos: None,
                explicit_yaw_deg: None,
            })
        );
        assert_eq!(
            parse_roadevent_command("/roadevent spawn police"),
            Some(RoadEventCommand::Spawn {
                event_class: ROAD_EVENT_CLASS_POLICE_STOP,
                ttl_sec: DEFAULT_ROAD_EVENT_TTL_SEC,
                explicit_pos: None,
                explicit_yaw_deg: None,
            })
        );
        assert_eq!(
            parse_roadevent_command("/roadevent spawn lane 180 12500 45 -38850"),
            Some(RoadEventCommand::Spawn {
                event_class: ROAD_EVENT_CLASS_ROADWORK,
                ttl_sec: 180,
                explicit_pos: Some([12500.0, 45.0, -38850.0]),
                explicit_yaw_deg: None,
            })
        );
        assert_eq!(
            parse_roadevent_command("/roadevent spawn breakdown 100 10 -200"),
            Some(RoadEventCommand::Spawn {
                event_class: ROAD_EVENT_CLASS_BREAKDOWN,
                ttl_sec: DEFAULT_ROAD_EVENT_TTL_SEC,
                explicit_pos: Some([100.0, 10.0, -200.0]),
                explicit_yaw_deg: None,
            })
        );
        assert_eq!(parse_roadevent_command("/roadevent clear all"), Some(RoadEventCommand::ClearAll));
        assert_eq!(parse_roadevent_command("/roadevent clear"), Some(RoadEventCommand::ClearAll));
        assert_eq!(parse_roadevent_command("/roadevent clear 42"), Some(RoadEventCommand::ClearUid(42)));
        assert_eq!(parse_roadevent_command("/roadevent list"), Some(RoadEventCommand::List));

        // Verify position ahead calculation: heading 0 = North (-Z), 90 = East (+X)
        let (p_n, y_n) = compute_position_ahead([1000.0, 50.0, -2000.0], 0.0, 120.0);
        assert!((p_n[0] - 1000.0).abs() < 1e-6);
        assert!((p_n[2] - (-2120.0)).abs() < 1e-6);
        assert!(y_n.abs() < 1e-6);

        let (p_e, _) = compute_position_ahead([1000.0, 50.0, -2000.0], 90.0, 120.0);
        assert!((p_e[0] - 1120.0).abs() < 1e-6);
        assert!((p_e[2] - (-2000.0)).abs() < 1e-6);

        // Verify admin clear broadcasts AdminCleared despawn to subscribed player
        let mut mgr = RoadEventManager::new();
        let ev = mgr.spawn_event(1000, [0.0, 0.0, 0.0], 0.0, ROAD_EVENT_CLASS_POLICE_STOP, 300, 0).unwrap();
        let mut known = HashSet::new();
        mgr.reconcile_player_aoi((100.0, 0.0), &mut known, &[], &[], false);
        assert!(known.contains(&ev.event_uid));

        let cleared = mgr.clear_event(ev.event_uid).unwrap();
        assert_eq!(cleared, (ev.event_uid, ROAD_EVENT_DESPAWN_ADMIN_CLEARED));
        let (_, despawns) = mgr.reconcile_player_aoi((100.0, 0.0), &mut known, &[], &[cleared], false);
        assert_eq!(despawns.len(), 1);
        assert_eq!(despawns[0].reason, ROAD_EVENT_DESPAWN_ADMIN_CLEARED);
        assert!(known.is_empty());
    }
}

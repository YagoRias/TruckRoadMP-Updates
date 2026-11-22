//! server/src/roads.rs
//!
//! Real ETS2/ATS road graph loader (`roads.bin`) and spatial connectivity engine
//! for server-authoritative 3D AI traffic (`0x0D AiTrafficSync`).
//!
//! Binary format (`roads.bin`):
//! - Header (12 bytes, little-endian):
//!   - `magic: u32` = `0x524F4144` ("ROAD")
//!   - `version: u32` = `1` (2D segments: 16 B each `[x1, z1, x2, z2]: [f32; 4]`)
//!                    or `2` (3D segments: 24 B each `[x1, y1, z1, x2, y2, z2]: [f32; 6]`)
//!   - `count: u32` = segment count (`1..=MAX_ROAD_SEGMENTS`)
//!
//! Coordinate & Heading Convention (ETS2 / Prism3D / TruckRoadMP):
//! - `0°` = North (`-Z`), `90°` = East (`+X`), `180°` = South (`+Z`), `270°` = West (`-X`).
//! - Forward unit vector from heading `h`: `(sin(h), -cos(h))`.
//! - Right-hand lane normal (right of travel direction `(fx, fz)`): `(-fz, fx)`.
//! - Heading from tangent `(fx, fz)`: `fx.atan2(-fz).to_degrees().rem_euclid(360.0)`.

use std::collections::{HashMap, HashSet};
use std::path::{Path, PathBuf};

pub const ROADS_BIN_MAGIC: u32 = 0x524F4144; // "ROAD"
pub const MAX_ROAD_SEGMENTS: usize = 1_000_000;

/// Standard European right-hand lane lateral offset from road centerline (metres).
/// Forward traffic drives at `+3.5 m` right; oncoming traffic drives in its own
/// right lane (`-3.5 m` relative to forward), giving `7.0 m` lane-center separation.
pub const DEFAULT_LANE_OFFSET_M: f64 = 3.5;

const SEG_GRID_CELL_M: f64 = 500.0;
const ENDPOINT_GRID_CELL_M: f64 = 50.0;
const ELEV_GRID_CELL_M: f64 = 25.0;

/// Exact endpoint-match distance tolerance (connected polyline vertices in `roads.bin`).
pub const JUNCTION_EXACT_TOL_M: f64 = 2.0;
/// Maximum prefab intersection / ramp gap bridged smoothly between road endpoints.
pub const JUNCTION_BRIDGE_MAX_M: f64 = 35.0;

#[inline]
pub fn heading_deg_from_tangent(dx: f64, dz: f64) -> f32 {
    if dx * dx + dz * dz < 1e-12 {
        return 0.0;
    }
    (dx.atan2(-dz).to_degrees().rem_euclid(360.0)) as f32
}

#[inline]
pub fn shortest_angle_diff_deg(from_deg: f32, to_deg: f32) -> f32 {
    let mut diff = (to_deg - from_deg) % 360.0;
    if diff > 180.0 {
        diff -= 360.0;
    } else if diff < -180.0 {
        diff += 360.0;
    }
    diff
}

#[inline]
pub fn blend_heading_deg(a_deg: f32, b_deg: f32, t: f32) -> f32 {
    let diff = shortest_angle_diff_deg(a_deg, b_deg);
    (a_deg + diff * t.clamp(0.0, 1.0)).rem_euclid(360.0)
}

#[inline]
fn cell_coord(v: f64, cell_size: f64) -> i32 {
    (v / cell_size).floor() as i32
}

#[derive(Debug, Clone, Copy)]
pub struct RoadSegment {
    pub x1: f64,
    pub y1: f64,
    pub z1: f64,
    pub x2: f64,
    pub y2: f64,
    pub z2: f64,
    pub length: f64,
    pub fwd_x: f64,
    pub fwd_z: f64,
    pub heading_deg: f32,
    pub has_elevation: bool,
}

impl RoadSegment {
    /// Creates a 2D road segment (from `roads.bin` v1, without explicit Y elevation).
    pub fn new_2d(x1: f64, z1: f64, x2: f64, z2: f64) -> Option<Self> {
        Self::new_internal(x1, 0.0, z1, x2, 0.0, z2, false)
    }

    /// Creates a 3D road segment with explicit start/end elevation (`y1`, `y2`).
    pub fn new_3d(x1: f64, y1: f64, z1: f64, x2: f64, y2: f64, z2: f64) -> Option<Self> {
        Self::new_internal(x1, y1, z1, x2, y2, z2, true)
    }

    fn new_internal(
        x1: f64,
        y1: f64,
        z1: f64,
        x2: f64,
        y2: f64,
        z2: f64,
        has_elevation: bool,
    ) -> Option<Self> {
        if !x1.is_finite()
            || !y1.is_finite()
            || !z1.is_finite()
            || !x2.is_finite()
            || !y2.is_finite()
            || !z2.is_finite()
        {
            return None;
        }
        const BOUND: f64 = 1.0e8;
        if x1.abs() > BOUND || z1.abs() > BOUND || x2.abs() > BOUND || z2.abs() > BOUND {
            return None;
        }
        let dx = x2 - x1;
        let dz = z2 - z1;
        let length = dx.hypot(dz);
        if !length.is_finite() || length < 0.5 {
            return None;
        }
        let fwd_x = dx / length;
        let fwd_z = dz / length;
        let heading_deg = heading_deg_from_tangent(fwd_x, fwd_z);
        Some(Self {
            x1,
            y1,
            z1,
            x2,
            y2,
            z2,
            length,
            fwd_x,
            fwd_z,
            heading_deg,
            has_elevation,
        })
    }

    /// Unit tangent vector in the vehicle's travel direction (`forward == true`: p1 -> p2).
    #[inline]
    pub fn travel_dir(&self, forward: bool) -> (f64, f64) {
        if forward {
            (self.fwd_x, self.fwd_z)
        } else {
            (-self.fwd_x, -self.fwd_z)
        }
    }

    /// Unit vector pointing to the driver's RIGHT (right-hand traffic lane offset).
    #[inline]
    pub fn right_normal(&self, forward: bool) -> (f64, f64) {
        let (fx, fz) = self.travel_dir(forward);
        (-fz, fx)
    }

    /// Heading in degrees `[0, 360)` matching ETS2/TruckRoadMP convention.
    #[inline]
    pub fn heading_for_dir(&self, forward: bool) -> f32 {
        if forward {
            self.heading_deg
        } else {
            (self.heading_deg + 180.0).rem_euclid(360.0)
        }
    }

    /// Entry endpoint `(x, y, z)` when traveling in `forward` direction.
    #[inline]
    pub fn entry_point(&self, forward: bool) -> (f64, f64, f64) {
        if forward {
            (self.x1, self.y1, self.z1)
        } else {
            (self.x2, self.y2, self.z2)
        }
    }

    /// Exit endpoint `(x, y, z)` when traveling in `forward` direction.
    #[inline]
    pub fn exit_point(&self, forward: bool) -> (f64, f64, f64) {
        if forward {
            (self.x2, self.y2, self.z2)
        } else {
            (self.x1, self.y1, self.z1)
        }
    }

    /// Centerline `(x, y, z)` at parameter `t_from_p1` in `[0, 1]`.
    #[inline]
    pub fn centerline_at_t(&self, t_from_p1: f64) -> (f64, f64, f64) {
        let t = t_from_p1.clamp(0.0, 1.0);
        (
            self.x1 + (self.x2 - self.x1) * t,
            self.y1 + (self.y2 - self.y1) * t,
            self.z1 + (self.z2 - self.z1) * t,
        )
    }

    /// World position `(x, y, z)` and road heading at distance `s_travel_m` along the segment
    /// (measured from entry endpoint in `forward` direction) with lateral `lane_offset_m` to the right.
    #[inline]
    pub fn sample_pose(
        &self,
        s_travel_m: f64,
        forward: bool,
        lane_offset_m: f64,
    ) -> (f64, f64, f64, f32) {
        let u = (s_travel_m / self.length).clamp(0.0, 1.0);
        let t_p1 = if forward { u } else { 1.0 - u };
        let (cx, cy, cz) = self.centerline_at_t(t_p1);
        let (rx, rz) = self.right_normal(forward);
        (
            cx + rx * lane_offset_m,
            cy,
            cz + rz * lane_offset_m,
            self.heading_for_dir(forward),
        )
    }

    /// Midpoint in XZ.
    #[allow(dead_code)]
    #[inline]
    pub fn midpoint_xz(&self) -> (f64, f64) {
        ((self.x1 + self.x2) * 0.5, (self.z1 + self.z2) * 0.5)
    }

    /// Projects point `(px, pz)` onto the segment in XZ, returning `(t_from_p1, dist_sq)`.
    #[inline]
    pub fn project_xz(&self, px: f64, pz: f64) -> (f64, f64) {
        let dx = self.x2 - self.x1;
        let dz = self.z2 - self.z1;
        let len_sq = dx * dx + dz * dz;
        if len_sq < 1e-12 {
            let ex = px - self.x1;
            let ez = pz - self.z1;
            return (0.0, ex * ex + ez * ez);
        }
        let t = (((px - self.x1) * dx + (pz - self.z1) * dz) / len_sq).clamp(0.0, 1.0);
        let qx = self.x1 + dx * t;
        let qz = self.z1 + dz * t;
        let ex = px - qx;
        let ez = pz - qz;
        (t, ex * ex + ez * ez)
    }
}

#[derive(Debug, Clone, Copy)]
struct EndpointRef {
    seg_idx: u32,
    /// `0` = start `(x1, z1)`, `1` = end `(x2, z2)`
    end: u8,
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub struct NextSegmentChoice {
    pub next_seg: usize,
    pub next_forward: bool,
    pub gap_m: f64,
    pub turn_angle_deg: f32,
}

pub struct RoadGraph {
    segments: Vec<RoadSegment>,
    seg_grid: HashMap<(i32, i32), Vec<u32>>,
    endpoint_grid: HashMap<(i32, i32), Vec<EndpointRef>>,
    /// Learned terrain elevation samples (25 m spatial cells) populated from live player Y
    /// coordinates when `roads.bin` is v1 (2D-only).
    elevation_grid: HashMap<(i32, i32), f64>,
    source_path: Option<String>,
    extent_min_x: f64,
    extent_max_x: f64,
    extent_min_z: f64,
    extent_max_z: f64,
}

impl RoadGraph {
    /// Builds an indexed road graph from an in-memory list of road segments.
    pub fn from_segments(segments: Vec<RoadSegment>) -> Self {
        let mut seg_grid: HashMap<(i32, i32), Vec<u32>> = HashMap::new();
        let mut endpoint_grid: HashMap<(i32, i32), Vec<EndpointRef>> = HashMap::new();

        let mut min_x = f64::INFINITY;
        let mut max_x = f64::NEG_INFINITY;
        let mut min_z = f64::INFINITY;
        let mut max_z = f64::NEG_INFINITY;

        for (i, seg) in segments.iter().enumerate() {
            let idx = i as u32;
            min_x = min_x.min(seg.x1).min(seg.x2);
            max_x = max_x.max(seg.x1).max(seg.x2);
            min_z = min_z.min(seg.z1).min(seg.z2);
            max_z = max_z.max(seg.z1).max(seg.z2);

            let gx1 = cell_coord(seg.x1, SEG_GRID_CELL_M);
            let gz1 = cell_coord(seg.z1, SEG_GRID_CELL_M);
            let gx2 = cell_coord(seg.x2, SEG_GRID_CELL_M);
            let gz2 = cell_coord(seg.z2, SEG_GRID_CELL_M);
            let min_gx = gx1.min(gx2);
            let max_gx = gx1.max(gx2);
            let min_gz = gz1.min(gz2);
            let max_gz = gz1.max(gz2);
            for gx in min_gx..=max_gx {
                for gz in min_gz..=max_gz {
                    seg_grid.entry((gx, gz)).or_default().push(idx);
                }
            }

            let e1x = cell_coord(seg.x1, ENDPOINT_GRID_CELL_M);
            let e1z = cell_coord(seg.z1, ENDPOINT_GRID_CELL_M);
            endpoint_grid
                .entry((e1x, e1z))
                .or_default()
                .push(EndpointRef { seg_idx: idx, end: 0 });

            let e2x = cell_coord(seg.x2, ENDPOINT_GRID_CELL_M);
            let e2z = cell_coord(seg.z2, ENDPOINT_GRID_CELL_M);
            endpoint_grid
                .entry((e2x, e2z))
                .or_default()
                .push(EndpointRef { seg_idx: idx, end: 1 });
        }

        if segments.is_empty() {
            min_x = 0.0;
            max_x = 0.0;
            min_z = 0.0;
            max_z = 0.0;
        }

        Self {
            segments,
            seg_grid,
            endpoint_grid,
            elevation_grid: HashMap::new(),
            source_path: None,
            extent_min_x: min_x,
            extent_max_x: max_x,
            extent_min_z: min_z,
            extent_max_z: max_z,
        }
    }

    /// Parses a binary `roads.bin` payload (v1 2D or v2 3D with elevation).
    pub fn load_from_bytes(data: &[u8]) -> Result<Self, String> {
        if data.len() < 12 {
            return Err(format!("roads.bin too short ({} bytes)", data.len()));
        }
        let magic = u32::from_le_bytes(data[0..4].try_into().unwrap());
        if magic != ROADS_BIN_MAGIC {
            return Err(format!("invalid roads.bin magic: 0x{:08X}", magic));
        }
        let version = u32::from_le_bytes(data[4..8].try_into().unwrap());
        let count = u32::from_le_bytes(data[8..12].try_into().unwrap()) as usize;
        if count == 0 || count > MAX_ROAD_SEGMENTS {
            return Err(format!("invalid roads.bin segment count: {}", count));
        }

        let stride = match version {
            1 => 16usize, // x1, z1, x2, z2 (f32)
            2 => 24usize, // x1, y1, z1, x2, y2, z2 (f32)
            other => return Err(format!("unsupported roads.bin version: {}", other)),
        };

        let avail = (data.len() - 12) / stride;
        let read_count = count.min(avail);
        if read_count == 0 {
            return Err("roads.bin contains 0 complete segment records".to_string());
        }

        let mut segments = Vec::with_capacity(read_count);
        for i in 0..read_count {
            let base = 12 + i * stride;
            let seg_opt = if version == 1 {
                let x1 = f32::from_le_bytes(data[base..base + 4].try_into().unwrap()) as f64;
                let z1 = f32::from_le_bytes(data[base + 4..base + 8].try_into().unwrap()) as f64;
                let x2 = f32::from_le_bytes(data[base + 8..base + 12].try_into().unwrap()) as f64;
                let z2 = f32::from_le_bytes(data[base + 12..base + 16].try_into().unwrap()) as f64;
                RoadSegment::new_2d(x1, z1, x2, z2)
            } else {
                let x1 = f32::from_le_bytes(data[base..base + 4].try_into().unwrap()) as f64;
                let y1 = f32::from_le_bytes(data[base + 4..base + 8].try_into().unwrap()) as f64;
                let z1 = f32::from_le_bytes(data[base + 8..base + 12].try_into().unwrap()) as f64;
                let x2 = f32::from_le_bytes(data[base + 12..base + 16].try_into().unwrap()) as f64;
                let y2 = f32::from_le_bytes(data[base + 16..base + 20].try_into().unwrap()) as f64;
                let z2 = f32::from_le_bytes(data[base + 20..base + 24].try_into().unwrap()) as f64;
                RoadSegment::new_3d(x1, y1, z1, x2, y2, z2)
            };
            if let Some(seg) = seg_opt {
                segments.push(seg);
            }
        }

        if segments.is_empty() {
            return Err("roads.bin yielded 0 valid finite road segments".to_string());
        }

        Ok(Self::from_segments(segments))
    }

    /// Loads `roads.bin` from an explicit file path.
    pub fn load_from_file<P: AsRef<Path>>(path: P) -> Result<Self, String> {
        let p = path.as_ref();
        let bytes = std::fs::read(p)
            .map_err(|e| format!("failed to read '{}': {}", p.display(), e))?;
        let mut graph = Self::load_from_bytes(&bytes)?;
        graph.source_path = Some(p.display().to_string());
        Ok(graph)
    }

    /// Discovers `roads.bin` across standard server deployment & repository paths.
    /// Returns `None` cleanly (never panics) if no readable `roads.bin` is found.
    #[allow(dead_code)]
    pub fn discover_and_load() -> Option<Self> {
        Self::discover_and_load_with_data_dir(None)
    }

    /// Discovers `roads.bin`, checking `data_dir/roads.bin` first before falling back
    /// to standard working directory / executable directory deployment paths.
    pub fn discover_and_load_with_data_dir(data_dir: Option<&Path>) -> Option<Self> {
        let mut candidates: Vec<PathBuf> = Vec::new();

        if let Some(dir) = data_dir {
            if !dir.as_os_str().is_empty() && dir != Path::new(".") {
                candidates.push(dir.join("roads.bin"));
            }
        }

        if let Ok(env_dir) = std::env::var("TRMP_DATA_DIR") {
            let trimmed = env_dir.trim();
            if !trimmed.is_empty() {
                candidates.push(PathBuf::from(trimmed).join("roads.bin"));
            }
        }

        if let Ok(env_path) = std::env::var("TRMP_ROADS_BIN") {
            let trimmed = env_path.trim();
            if !trimmed.is_empty() {
                candidates.push(PathBuf::from(trimmed));
            }
        }

        candidates.push(PathBuf::from("roads.bin"));
        candidates.push(PathBuf::from("bin/roads.bin"));
        candidates.push(PathBuf::from("../bin/roads.bin"));

        if let Ok(exe) = std::env::current_exe() {
            if let Some(dir) = exe.parent() {
                candidates.push(dir.join("roads.bin"));
                if let Some(parent) = dir.parent() {
                    candidates.push(parent.join("roads.bin"));
                    candidates.push(parent.join("bin").join("roads.bin"));
                    if let Some(grandparent) = parent.parent() {
                        candidates.push(grandparent.join("roads.bin"));
                        candidates.push(grandparent.join("bin").join("roads.bin"));
                    }
                }
            }
        }

        candidates.push(PathBuf::from("server-deploy-vds/roads.bin"));
        candidates.push(PathBuf::from("/opt/truckroad/server/roads.bin"));

        for path in candidates {
            if path.is_file() {
                if let Ok(graph) = Self::load_from_file(&path) {
                    return Some(graph);
                }
            }
        }
        None
    }

    #[inline]
    pub fn segment_count(&self) -> usize {
        self.segments.len()
    }

    #[inline]
    pub fn is_empty(&self) -> bool {
        self.segments.is_empty()
    }

    #[inline]
    pub fn source_path(&self) -> Option<&str> {
        self.source_path.as_deref()
    }

    #[allow(dead_code)]
    #[inline]
    pub fn world_extent(&self) -> (f64, f64, f64, f64) {
        (
            self.extent_min_x,
            self.extent_min_z,
            self.extent_max_x,
            self.extent_max_z,
        )
    }

    #[inline]
    pub fn segment(&self, idx: usize) -> Option<&RoadSegment> {
        self.segments.get(idx)
    }

    /// Queries all road segment indices within `radius_m` of `(center_x, center_z)` in O(1) cells.
    pub fn query_nearby_segments(&self, center_x: f64, center_z: f64, radius_m: f64) -> Vec<usize> {
        if self.segments.is_empty()
            || !center_x.is_finite()
            || !center_z.is_finite()
            || !radius_m.is_finite()
            || radius_m <= 0.0
        {
            return Vec::new();
        }
        let r_cells = (radius_m / SEG_GRID_CELL_M).ceil().clamp(1.0, 12.0) as i32;
        let cx = cell_coord(center_x, SEG_GRID_CELL_M);
        let cz = cell_coord(center_z, SEG_GRID_CELL_M);

        let mut seen = HashSet::new();
        let mut out = Vec::new();
        for dx in -r_cells..=r_cells {
            for dz in -r_cells..=r_cells {
                if let Some(bucket) = self.seg_grid.get(&(cx + dx, cz + dz)) {
                    for &idx_u32 in bucket {
                        if seen.insert(idx_u32) {
                            let idx = idx_u32 as usize;
                            let seg = &self.segments[idx];
                            let (_, dist_sq) = seg.project_xz(center_x, center_z);
                            if dist_sq <= radius_m * radius_m {
                                out.push(idx);
                            }
                        }
                    }
                }
            }
        }
        out
    }

    /// Finds the nearest road segment to `(x, z)` within `radius_m`.
    /// Returns `(seg_idx, t_from_p1, dist_m)`.
    #[allow(dead_code)]
    pub fn nearest_segment(&self, x: f64, z: f64, radius_m: f64) -> Option<(usize, f64, f64)> {
        let candidates = self.query_nearby_segments(x, z, radius_m);
        let mut best: Option<(usize, f64, f64)> = None;
        for idx in candidates {
            let seg = &self.segments[idx];
            let (t, dist_sq) = seg.project_xz(x, z);
            if best.map_or(true, |b| dist_sq < b.2) {
                best = Some((idx, t, dist_sq));
            }
        }
        best.map(|(idx, t, d2)| (idx, t, d2.sqrt()))
    }

    /// Finds the best smoothly connected next road segment from the exit endpoint of
    /// `(seg_idx, forward)`. Prefers exact vertex matches (`<= 2 m`) over prefab bridge gaps
    /// (`<= 35 m`), rejects sharp reversals (`dot < -0.25`), and uses `seed` to vary branches
    /// deterministically at highway forks/junctions.
    pub fn find_next_segment(
        &self,
        seg_idx: usize,
        forward: bool,
        seed: u64,
    ) -> Option<NextSegmentChoice> {
        let seg = self.segments.get(seg_idx)?;
        let (ex, _, ez) = seg.exit_point(forward);
        let (fx, fz) = seg.travel_dir(forward);

        let gx = cell_coord(ex, ENDPOINT_GRID_CELL_M);
        let gz = cell_coord(ez, ENDPOINT_GRID_CELL_M);

        let exact_sq = JUNCTION_EXACT_TOL_M * JUNCTION_EXACT_TOL_M;
        let max_sq = JUNCTION_BRIDGE_MAX_M * JUNCTION_BRIDGE_MAX_M;

        let mut exact_cands: Vec<(f64, NextSegmentChoice)> = Vec::new();
        let mut bridge_cands: Vec<(f64, NextSegmentChoice)> = Vec::new();

        for dx in -1..=1 {
            for dz in -1..=1 {
                let Some(bucket) = self.endpoint_grid.get(&(gx + dx, gz + dz)) else {
                    continue;
                };
                for ep in bucket {
                    let cand_idx = ep.seg_idx as usize;
                    if cand_idx == seg_idx {
                        continue;
                    }
                    let cand = &self.segments[cand_idx];
                    // If entering at endpoint 0 (p1), travel forward (p1 -> p2).
                    // If entering at endpoint 1 (p2), travel backward (p2 -> p1).
                    let next_forward = ep.end == 0;
                    let (cx, _, cz) = cand.entry_point(next_forward);
                    let ddx = cx - ex;
                    let ddz = cz - ez;
                    let dist_sq = ddx * ddx + ddz * ddz;
                    if dist_sq > max_sq {
                        continue;
                    }

                    let (nfx, nfz) = cand.travel_dir(next_forward);
                    let dot = (fx * nfx + fz * nfz).clamp(-1.0, 1.0);
                    // Reject U-turns / sharp reversals (> ~104 deg).
                    if dot < -0.25 {
                        continue;
                    }

                    let gap_m = dist_sq.sqrt();
                    // For prefab bridge gaps (> 2m), ensure the bridge vector itself isn't going backward!
                    if dist_sq > exact_sq {
                        let bdot = (ddx * fx + ddz * fz) / gap_m.max(1e-6);
                        if bdot < 0.0 {
                            continue;
                        }
                    }

                    let turn_angle_deg = dot.acos().to_degrees() as f32;
                    let choice = NextSegmentChoice {
                        next_seg: cand_idx,
                        next_forward,
                        gap_m,
                        turn_angle_deg,
                    };
                    let score = dot - gap_m * 0.015;
                    if dist_sq <= exact_sq {
                        exact_cands.push((score, choice));
                    } else {
                        bridge_cands.push((score, choice));
                    }
                }
            }
        }

        let pool = if !exact_cands.is_empty() {
            &mut exact_cands
        } else if !bridge_cands.is_empty() {
            &mut bridge_cands
        } else {
            return None;
        };

        pool.sort_by(|a, b| b.0.partial_cmp(&a.0).unwrap_or(std::cmp::Ordering::Equal));
        let best_score = pool[0].0;

        // Collect all smooth branches within 0.30 alignment of the best continuation
        // so AI traffic spreads naturally across highway forks instead of always picking index 0.
        let top_count = pool
            .iter()
            .take_while(|(s, c)| *s >= best_score - 0.30 && c.turn_angle_deg <= 75.0)
            .count()
            .max(1);

        let pick = (seed as usize) % top_count;
        Some(pool[pick].1)
    }

    /// Records a real player's observed terrain elevation `py` at `(px, pz)`.
    /// Used to learn real road surface Y smoothly for v1 `roads.bin` files (which only carry X, Z).
    pub fn record_observed_elevation(&mut self, px: f64, py: f64, pz: f64) {
        if !px.is_finite() || !py.is_finite() || !pz.is_finite() || py.abs() > 10_000.0 {
            return;
        }
        let key = (
            cell_coord(px, ELEV_GRID_CELL_M),
            cell_coord(pz, ELEV_GRID_CELL_M),
        );
        self.elevation_grid
            .entry(key)
            .and_modify(|y| *y = *y * 0.75 + py * 0.25)
            .or_insert(py);

        // Cap learned elevation cache size so long-running servers have bounded memory.
        if self.elevation_grid.len() > 65_536 {
            self.elevation_grid.clear();
            self.elevation_grid.insert(key, py);
        }
    }

    fn lookup_learned_elevation(&self, x: f64, z: f64) -> Option<f64> {
        let gx = cell_coord(x, ELEV_GRID_CELL_M);
        let gz = cell_coord(z, ELEV_GRID_CELL_M);
        if let Some(&y) = self.elevation_grid.get(&(gx, gz)) {
            return Some(y);
        }
        // Check 3x3 ring (up to ~50m) for nearest learned terrain elevation
        let mut sum = 0.0;
        let mut count = 0usize;
        for dx in -1..=1 {
            for dz in -1..=1 {
                if dx == 0 && dz == 0 {
                    continue;
                }
                if let Some(&y) = self.elevation_grid.get(&(gx + dx, gz + dz)) {
                    sum += y;
                    count += 1;
                }
            }
        }
        if count > 0 {
            Some(sum / count as f64)
        } else {
            None
        }
    }

    /// Evaluates interpolated road elevation `Y` at parameter `t_from_p1` along `seg_idx`.
    /// - If the segment carries explicit 3D elevation (`has_elevation == true`), returns the exact
    ///   linearly interpolated elevation `y1 + (y2 - y1) * t`.
    /// - Otherwise, interpolates between learned terrain elevations at endpoints `(p1, p2)` or the
    ///   local point `(x, z)`, falling back cleanly to `fallback_y`.
    pub fn sample_elevation(
        &self,
        seg_idx: usize,
        t_from_p1: f64,
        x: f64,
        z: f64,
        fallback_y: f64,
    ) -> f64 {
        let t = t_from_p1.clamp(0.0, 1.0);
        let Some(seg) = self.segments.get(seg_idx) else {
            return fallback_y;
        };
        if seg.has_elevation {
            return seg.y1 + (seg.y2 - seg.y1) * t;
        }
        let y1_opt = self.lookup_learned_elevation(seg.x1, seg.z1);
        let y2_opt = self.lookup_learned_elevation(seg.x2, seg.z2);
        match (y1_opt, y2_opt) {
            (Some(y1), Some(y2)) => y1 + (y2 - y1) * t,
            (Some(y1), None) => y1 + (fallback_y - y1) * t,
            (None, Some(y2)) => fallback_y + (y2 - fallback_y) * t,
            (None, None) => self.lookup_learned_elevation(x, z).unwrap_or(fallback_y),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_heading_and_right_normal_conventions() {
        // North (-Z): heading 0°, right normal = East (+X)
        let seg_n = RoadSegment::new_2d(0.0, 100.0, 0.0, 0.0).unwrap();
        assert!((seg_n.heading_for_dir(true) - 0.0).abs() < 1e-3);
        assert!((seg_n.heading_for_dir(false) - 180.0).abs() < 1e-3);
        let (rx, rz) = seg_n.right_normal(true);
        assert!((rx - 1.0).abs() < 1e-6 && rz.abs() < 1e-6);
        let (orx, orz) = seg_n.right_normal(false);
        assert!((orx - (-1.0)).abs() < 1e-6 && orz.abs() < 1e-6);

        // East (+X): heading 90°, right normal = South (+Z)
        let seg_e = RoadSegment::new_2d(0.0, 0.0, 100.0, 0.0).unwrap();
        assert!((seg_e.heading_for_dir(true) - 90.0).abs() < 1e-3);
        let (rx, rz) = seg_e.right_normal(true);
        assert!(rx.abs() < 1e-6 && (rz - 1.0).abs() < 1e-6);

        // South (+Z): heading 180°, right normal = West (-X)
        let seg_s = RoadSegment::new_2d(0.0, 0.0, 0.0, 100.0).unwrap();
        assert!((seg_s.heading_for_dir(true) - 180.0).abs() < 1e-3);
        let (rx, rz) = seg_s.right_normal(true);
        assert!((rx - (-1.0)).abs() < 1e-6 && rz.abs() < 1e-6);

        // West (-X): heading 270°, right normal = North (-Z)
        let seg_w = RoadSegment::new_2d(100.0, 0.0, 0.0, 0.0).unwrap();
        assert!((seg_w.heading_for_dir(true) - 270.0).abs() < 1e-3);
        let (rx, rz) = seg_w.right_normal(true);
        assert!(rx.abs() < 1e-6 && (rz - (-1.0)).abs() < 1e-6);
    }

    #[test]
    fn test_parse_v1_and_v2_roads_bin_bytes() {
        // Build v1 binary blob with 2 valid segments + 1 degenerate zero-length segment
        let mut v1 = Vec::new();
        v1.extend_from_slice(&ROADS_BIN_MAGIC.to_le_bytes());
        v1.extend_from_slice(&1u32.to_le_bytes());
        v1.extend_from_slice(&3u32.to_le_bytes());
        for &(x1, z1, x2, z2) in &[
            (0.0f32, 0.0f32, 100.0f32, 0.0f32),
            (100.0f32, 0.0f32, 200.0f32, -50.0f32),
            (5.0f32, 5.0f32, 5.0f32, 5.0f32), // degenerate -> skipped
        ] {
            v1.extend_from_slice(&x1.to_le_bytes());
            v1.extend_from_slice(&z1.to_le_bytes());
            v1.extend_from_slice(&x2.to_le_bytes());
            v1.extend_from_slice(&z2.to_le_bytes());
        }
        let g1 = RoadGraph::load_from_bytes(&v1).expect("v1 parse must succeed");
        assert_eq!(g1.segment_count(), 2);
        assert!(!g1.segment(0).unwrap().has_elevation);

        // Build v2 binary blob with explicit elevation (10m -> 30m slope)
        let mut v2 = Vec::new();
        v2.extend_from_slice(&ROADS_BIN_MAGIC.to_le_bytes());
        v2.extend_from_slice(&2u32.to_le_bytes());
        v2.extend_from_slice(&1u32.to_le_bytes());
        for v in [0.0f32, 10.0, 0.0, 100.0, 30.0, 0.0] {
            v2.extend_from_slice(&v.to_le_bytes());
        }
        let g2 = RoadGraph::load_from_bytes(&v2).expect("v2 parse must succeed");
        assert_eq!(g2.segment_count(), 1);
        assert!(g2.segment(0).unwrap().has_elevation);
        let y_mid = g2.sample_elevation(0, 0.5, 50.0, 0.0, 0.0);
        assert!((y_mid - 20.0).abs() < 1e-4, "midpoint elevation must be 20m, got {}", y_mid);

        // Corrupt magic rejected cleanly without panic
        let mut bad = v1.clone();
        bad[0] = b'X';
        assert!(RoadGraph::load_from_bytes(&bad).is_err());
        assert!(RoadGraph::load_from_bytes(&[0u8; 4]).is_err());
    }

    #[test]
    fn test_junction_connectivity_and_smooth_branching() {
        // Segment 0: (0,0) -> (100,0) East
        // Segment 1: (100,0) -> (200,-20) slightly NE (exact match at (100,0))
        // Segment 2: (100,0) -> (180,40) SE fork (exact match at (100,0))
        // Segment 3: (100,0) -> (0,-5) sharp U-turn (must be rejected!)
        let segs = vec![
            RoadSegment::new_2d(0.0, 0.0, 100.0, 0.0).unwrap(),
            RoadSegment::new_2d(100.0, 0.0, 200.0, -20.0).unwrap(),
            RoadSegment::new_2d(100.0, 0.0, 180.0, 40.0).unwrap(),
            RoadSegment::new_2d(100.0, 0.0, 0.0, -5.0).unwrap(),
        ];
        let g = RoadGraph::from_segments(segs);

        let mut picked = HashSet::new();
        for seed in 0..8 {
            let next = g.find_next_segment(0, true, seed).expect("must find connected segment");
            assert!(next.next_seg == 1 || next.next_seg == 2, "must never pick U-turn seg 3, got {}", next.next_seg);
            assert!(next.next_forward);
            assert!(next.gap_m < 0.01);
            picked.insert(next.next_seg);
        }
        assert_eq!(picked.len(), 2, "seeded junction transitions should cover both valid branches");
    }

    #[test]
    fn test_real_repo_roads_bin_loads_112k_segments() {
        let candidates = [
            PathBuf::from("bin/roads.bin"),
            PathBuf::from("../bin/roads.bin"),
        ];
        let path = candidates.iter().find(|p| p.is_file());
        let Some(path) = path else {
            // Allow running in isolated environments where bin/roads.bin isn't present
            return;
        };
        let g = RoadGraph::load_from_file(path).expect("real bin/roads.bin must parse cleanly");
        assert!(g.segment_count() > 100_000, "expected >100k ETS2 segments, got {}", g.segment_count());
        let (min_x, min_z, max_x, max_z) = g.world_extent();
        assert!(max_x - min_x > 50_000.0 && max_z - min_z > 50_000.0);

        // Query near Duisburg/Calais corridor area (around x=-15000..+3000, z=0..3000)
        let nearby = g.query_nearby_segments(2000.0, 3000.0, 1000.0);
        assert!(!nearby.is_empty(), "expected real ETS2 road segments near (2000, 3000)");
    }
}

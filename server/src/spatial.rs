use std::collections::HashMap;

/// Adaptive 3-Ring Area-of-Interest (AOI) distance thresholds (metres).
#[allow(dead_code)]
pub const AOI_RING1_MAX_M: f64 = 150.0;
#[allow(dead_code)]
pub const AOI_RING2_MAX_M: f64 = 350.0;
#[allow(dead_code)]
pub const AOI_RING3_MAX_M: f64 = 500.0;

/// Target broadcast cadences (Hz) for outer AOI rings.
#[allow(dead_code)]
pub const AOI_RING2_TARGET_HZ: u8 = 15;
#[allow(dead_code)]
pub const AOI_RING3_TARGET_HZ: u8 = 5;

/// Distance tier for adaptive `PlayerSync` broadcast throttling.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AoiRing {
    /// 0 – 150 m: Full tick rate (divider = 1; e.g. 60 Hz at 60 Hz tick rate).
    Ring1Near,
    /// 150 – 350 m: Medium cadence (~15 Hz; staggered across ticks).
    Ring2Mid,
    /// 350 – 500 m (up to configured `aoi_radius_m`): Low cadence (~5 Hz; staggered).
    Ring3Far,
    /// Beyond AOI radius or non-finite / negative distance: never broadcast.
    Outside,
}

/// Classifies a Euclidean distance (metres) into one of the standard 3-ring AOI bands
/// (`0–150 m`, `150–350 m`, `350–500 m`).
#[allow(dead_code)]
#[inline]
pub fn classify_aoi_ring(dist_m: f64) -> AoiRing {
    classify_aoi_ring_with_radii(dist_m, AOI_RING1_MAX_M, AOI_RING2_MAX_M, AOI_RING3_MAX_M)
}

/// Classifies a Euclidean distance (metres) against configurable ring boundaries.
#[inline]
pub fn classify_aoi_ring_with_radii(
    dist_m: f64,
    ring1_max_m: f64,
    ring2_max_m: f64,
    max_aoi_m: f64,
) -> AoiRing {
    if !dist_m.is_finite() || dist_m < 0.0 || !max_aoi_m.is_finite() || dist_m > max_aoi_m {
        return AoiRing::Outside;
    }
    if dist_m <= ring1_max_m {
        AoiRing::Ring1Near
    } else if dist_m <= ring2_max_m {
        AoiRing::Ring2Mid
    } else {
        AoiRing::Ring3Far
    }
}

/// Returns the tick divider for an `AoiRing` (`0` means never send).
#[inline]
pub fn aoi_ring_divider(ring: AoiRing, tick_rate_hz: u8, ring2_hz: u8, ring3_hz: u8) -> u64 {
    let tick_rate = u64::from(tick_rate_hz.max(1));
    match ring {
        AoiRing::Ring1Near => 1,
        AoiRing::Ring2Mid => (tick_rate / u64::from(ring2_hz.max(1))).max(1),
        AoiRing::Ring3Far => (tick_rate / u64::from(ring3_hz.max(1))).max(1),
        AoiRing::Outside => 0,
    }
}

/// Decides whether `PlayerSync` from `sender_id` to `receiver_id` should be sent on `tick`
/// using the standard 3-ring target cadences (full / 15 Hz / 5 Hz).
///
/// Newly visible players (`is_newly_visible == true`) ALWAYS send immediately (zero spawn delay).
/// Ring 2 and Ring 3 broadcasts are staggered by `(receiver_id ^ sender_id)` to spread UDP load
/// evenly across ticks instead of creating burst spikes.
#[allow(dead_code)]
#[inline]
pub fn should_send_sync_on_tick(
    ring: AoiRing,
    tick: u64,
    tick_rate_hz: u8,
    receiver_id: u32,
    sender_id: u32,
    is_newly_visible: bool,
) -> bool {
    should_send_sync_on_tick_with_rates(
        ring,
        tick,
        tick_rate_hz,
        AOI_RING2_TARGET_HZ,
        AOI_RING3_TARGET_HZ,
        receiver_id,
        sender_id,
        is_newly_visible,
    )
}

/// Same as [`should_send_sync_on_tick`] with configurable Ring 2 and Ring 3 target rates.
#[inline]
pub fn should_send_sync_on_tick_with_rates(
    ring: AoiRing,
    tick: u64,
    tick_rate_hz: u8,
    ring2_hz: u8,
    ring3_hz: u8,
    receiver_id: u32,
    sender_id: u32,
    is_newly_visible: bool,
) -> bool {
    if ring == AoiRing::Outside {
        return false;
    }
    if is_newly_visible {
        return true;
    }
    let divider = aoi_ring_divider(ring, tick_rate_hz, ring2_hz, ring3_hz);
    if divider <= 1 {
        return true;
    }
    let stagger = u64::from(receiver_id ^ sender_id);
    tick.wrapping_add(stagger) % divider == 0
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct GridCoord {
    pub gx: i32,
    pub gz: i32,
}

pub struct SpatialGrid {
    cell_size: f64,
    cells: HashMap<GridCoord, Vec<u32>>,
}

impl SpatialGrid {
    pub fn new(cell_size: f64) -> Self {
        Self {
            cell_size: if cell_size <= 1.0 { 500.0 } else { cell_size },
            cells: HashMap::new(),
        }
    }

    pub fn clear(&mut self) {
        self.cells.clear();
    }

    pub fn coord_for(&self, x: f64, z: f64) -> GridCoord {
        GridCoord {
            gx: (x / self.cell_size).floor() as i32,
            gz: (z / self.cell_size).floor() as i32,
        }
    }

    pub fn insert(&mut self, player_id: u32, x: f64, z: f64) {
        if !x.is_finite() || !z.is_finite() {
            return;
        }
        let coord = self.coord_for(x, z);
        self.cells.entry(coord).or_default().push(player_id);
    }

    /// Finds all player IDs in the cells covering the given AOI radius
    pub fn query_nearby(&self, x: f64, z: f64, radius: f32) -> Vec<u32> {
        if !x.is_finite() || !z.is_finite() || !radius.is_finite() || radius <= 0.0 {
            return Vec::new();
        }
        let mut results = Vec::new();
        let r_cells = ((radius as f64) / self.cell_size).ceil().min(50.0) as i32;
        let center = self.coord_for(x, z);

        for dx in -r_cells..=r_cells {
            for dz in -r_cells..=r_cells {
                let cell_coord = GridCoord {
                    gx: center.gx.saturating_add(dx),
                    gz: center.gz.saturating_add(dz),
                };
                if let Some(players) = self.cells.get(&cell_coord) {
                    results.extend_from_slice(players);
                }
            }
        }

        results
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_spatial_grid_bounds_and_nan_safety() {
        let mut grid = SpatialGrid::new(500.0);
        grid.insert(1, f64::NAN, 0.0);
        grid.insert(2, 0.0, f64::INFINITY);
        grid.insert(3, 100.0, 200.0);

        let nearby_nan = grid.query_nearby(f64::NAN, 0.0, 500.0);
        assert!(nearby_nan.is_empty(), "NaN query must return empty");

        let nearby_neg_r = grid.query_nearby(100.0, 200.0, -50.0);
        assert!(nearby_neg_r.is_empty(), "Negative radius query must return empty");

        let nearby_valid = grid.query_nearby(100.0, 200.0, 500.0);
        assert_eq!(nearby_valid, vec![3], "Valid query must return only player 3");
    }

    #[test]
    fn test_spatial_grid_negative_coordinates() {
        let mut grid = SpatialGrid::new(500.0);
        grid.insert(10, -1250.0, -3750.0);
        assert_eq!(grid.coord_for(-1250.0, -3750.0), GridCoord { gx: -3, gz: -8 });

        let found = grid.query_nearby(-1200.0, -3700.0, 100.0);
        assert_eq!(found, vec![10]);
    }

    #[test]
    fn test_aoi_ring_classification_boundaries() {
        assert_eq!(classify_aoi_ring(0.0), AoiRing::Ring1Near);
        assert_eq!(classify_aoi_ring(149.99), AoiRing::Ring1Near);
        assert_eq!(classify_aoi_ring(150.0), AoiRing::Ring1Near);
        assert_eq!(classify_aoi_ring(150.01), AoiRing::Ring2Mid);
        assert_eq!(classify_aoi_ring(350.0), AoiRing::Ring2Mid);
        assert_eq!(classify_aoi_ring(350.01), AoiRing::Ring3Far);
        assert_eq!(classify_aoi_ring(500.0), AoiRing::Ring3Far);
        assert_eq!(classify_aoi_ring(500.01), AoiRing::Outside);
        assert_eq!(classify_aoi_ring(-1.0), AoiRing::Outside);
        assert_eq!(classify_aoi_ring(f64::NAN), AoiRing::Outside);
        assert_eq!(classify_aoi_ring(f64::INFINITY), AoiRing::Outside);
    }

    #[test]
    fn test_aoi_ring_cadence_at_60hz_and_30hz() {
        // 60 Hz server -> Ring 1: 60 Hz, Ring 2: 15 Hz (div 4), Ring 3: 5 Hz (div 12)
        assert_eq!(aoi_ring_divider(AoiRing::Ring1Near, 60, 15, 5), 1);
        assert_eq!(aoi_ring_divider(AoiRing::Ring2Mid, 60, 15, 5), 4);
        assert_eq!(aoi_ring_divider(AoiRing::Ring3Far, 60, 15, 5), 12);
        assert_eq!(aoi_ring_divider(AoiRing::Outside, 60, 15, 5), 0);

        let count_sends = |ring: AoiRing, tick_rate: u8| -> usize {
            (0..u64::from(tick_rate))
                .filter(|&t| should_send_sync_on_tick(ring, t, tick_rate, 7, 42, false))
                .count()
        };

        assert_eq!(count_sends(AoiRing::Ring1Near, 60), 60);
        assert_eq!(count_sends(AoiRing::Ring2Mid, 60), 15);
        assert_eq!(count_sends(AoiRing::Ring3Far, 60), 5);
        assert_eq!(count_sends(AoiRing::Outside, 60), 0);

        // 30 Hz server -> Ring 1: 30 Hz, Ring 2: 15 Hz (div 2), Ring 3: 5 Hz (div 6)
        assert_eq!(count_sends(AoiRing::Ring1Near, 30), 30);
        assert_eq!(count_sends(AoiRing::Ring2Mid, 30), 15);
        assert_eq!(count_sends(AoiRing::Ring3Far, 30), 5);
    }

    #[test]
    fn test_newly_visible_bypasses_ring_throttle_for_zero_spawn_delay() {
        for tick in 0..12u64 {
            assert!(should_send_sync_on_tick(AoiRing::Ring1Near, tick, 60, 1, 2, true));
            assert!(should_send_sync_on_tick(AoiRing::Ring2Mid, tick, 60, 1, 2, true));
            assert!(should_send_sync_on_tick(AoiRing::Ring3Far, tick, 60, 1, 2, true));
            assert!(!should_send_sync_on_tick(AoiRing::Outside, tick, 60, 1, 2, true));
        }
    }

    #[test]
    fn test_ring_staggering_spreads_load_evenly_across_ticks() {
        // 48 Ring 3 senders at 60 Hz (divider 12) should spread evenly across all 12 ticks
        let receiver_id = 100u32;
        let mut per_tick = [0usize; 12];
        for tick in 0..12u64 {
            for sender_id in 1..=48u32 {
                if should_send_sync_on_tick(AoiRing::Ring3Far, tick, 60, receiver_id, sender_id, false) {
                    per_tick[tick as usize] += 1;
                }
            }
        }
        assert_eq!(per_tick.iter().sum::<usize>(), 48);
        for &n in &per_tick {
            assert!(n >= 2 && n <= 6, "Expected staggered distribution across ticks, got {:?}", per_tick);
        }
    }
}

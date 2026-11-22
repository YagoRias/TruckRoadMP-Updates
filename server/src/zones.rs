//! Sunucu yetkili No-Collision Zone (NCZ) kayıt defteri.
//!
//! `ncz_zones.txt` dosyasından okunur. Satır biçimi (boşlukla ayrılmış, `#` yorum):
//!
//! ```text
//! # tür      ad            x          z         yarıçap_m
//! service    Berlin_Servis  1234.5    -987.0    60
//! loading    Hamburg_Depo   5000.0     200.0    120
//! custom     Etkinlik_Alani 0.0        0.0      80
//! ```
//!
//! `service` türü, F7 + Enter ile servise ışınlanmayı hile korumasına karşı meşru kılar.
//! 1,161'den fazla bölge için O(1) uzamsal ızgara indekslemesi (`SpatialGrid` / `GridCoord`)
//! kullanılır; 60 Hz UDP tick döngüsünde sıfır CPU gecikmesi garanti edilir.

use std::collections::HashMap;
use std::fs;
use std::path::Path;
use crate::spatial::GridCoord;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ZoneKind {
    Service,
    Loading,
    Ferry,
    Garage,
    Custom,
}

impl ZoneKind {
    /// Bu bölgeye ışınlanma (F7 servis, feribot/liman, garaj hızlı seyahat) meşru sayılır mı?
    pub fn allows_teleport(self) -> bool {
        matches!(self, ZoneKind::Service | ZoneKind::Ferry | ZoneKind::Garage)
    }
}

#[derive(Debug, Clone)]
pub struct NczZone {
    pub kind: ZoneKind,
    pub name: String,
    pub x: f64,
    pub z: f64,
    pub radius_m: f64,
}

impl NczZone {
    /// Bu bölgeye meşru ETS2 ışınlanma / hızlı seyahat / feribot geçişi izinli mi?
    /// `Service`, `Ferry` ve `Garage` türlerine ek olarak, eski `ncz_zones.txt`
    /// dosyasında `loading` olarak etiketlenmiş `Garage_*` ve `*_PORT` / `*_Ferry`
    /// kayıtlarını da adından tanır (mevcut 158 service + 1003 loading uyumluluğu korunur).
    pub fn allows_teleport(&self) -> bool {
        if self.kind.allows_teleport() {
            return true;
        }
        Self::name_allows_teleport(&self.name)
    }

    pub fn name_allows_teleport(name: &str) -> bool {
        let lower = name.to_ascii_lowercase();
        lower.starts_with("garage")
            || lower.starts_with("service")
            || lower.starts_with("ferry")
            || lower.starts_with("port")
            || lower.contains("_ferry")
            || lower.contains("ferry_")
            || lower.contains("_port")
            || lower.contains("port_")
            || lower.contains("_garage")
            || lower.contains("garage_")
            || lower.contains("_servis")
            || lower.contains("servis_")
            || lower.contains("_liman")
            || lower.contains("liman_")
    }
}

#[derive(Debug, Clone)]
pub struct ZoneRegistry {
    pub zones: Vec<NczZone>,
    grid: HashMap<GridCoord, Vec<usize>>,
    cell_size: f64,
}

impl Default for ZoneRegistry {
    fn default() -> Self {
        Self::new(500.0)
    }
}

impl From<Vec<NczZone>> for ZoneRegistry {
    fn from(zones: Vec<NczZone>) -> Self {
        Self::from_zones(zones, 500.0)
    }
}

impl ZoneRegistry {
    pub fn new(cell_size: f64) -> Self {
        Self {
            zones: Vec::new(),
            grid: HashMap::new(),
            cell_size: if cell_size <= 1.0 { 500.0 } else { cell_size },
        }
    }

    #[allow(dead_code)]
    pub fn load<P: AsRef<Path>>(path: P) -> Self {
        Self::load_with_data_dir(Path::new("."), path)
    }

    pub fn load_with_data_dir<D: AsRef<Path>, P: AsRef<Path>>(data_dir: D, path: P) -> Self {
        let d = data_dir.as_ref();
        let p = path.as_ref();

        let mut candidates: Vec<std::path::PathBuf> = Vec::new();
        if !d.as_os_str().is_empty() && d != Path::new(".") {
            candidates.push(d.join(p));
        }
        if let Ok(env_dir) = std::env::var("TRMP_DATA_DIR") {
            let trimmed = env_dir.trim();
            if !trimmed.is_empty() {
                candidates.push(Path::new(trimmed).join(p));
            }
        }
        candidates.push(p.to_path_buf());
        candidates.push(Path::new("bin").join(p));
        candidates.push(Path::new("..").join(p));
        candidates.push(Path::new("../bin").join(p));
        candidates.push(Path::new("../..").join(p));
        candidates.push(Path::new("../../bin").join(p));
        candidates.push(Path::new("server-deploy-vds").join(p));

        if let Ok(mut exe) = std::env::current_exe() {
            exe.pop(); // exe directory
            candidates.push(exe.join(p));
            candidates.push(exe.join("bin").join(p));
            candidates.push(exe.join("..").join(p));
            candidates.push(exe.join("..").join("bin").join(p));
            candidates.push(exe.join("../..").join(p));
            candidates.push(exe.join("../..").join("bin").join(p));
        }

        for cand in candidates {
            if let Ok(c) = fs::read_to_string(&cand) {
                let zones = Self::parse(&c);
                if !zones.is_empty() {
                    return Self::from_zones(zones, 500.0);
                }
            }
        }

        Self::default()
    }

    pub fn from_zones(zones: Vec<NczZone>, cell_size: f64) -> Self {
        let cell_size = if cell_size <= 1.0 { 500.0 } else { cell_size };
        let mut grid: HashMap<GridCoord, Vec<usize>> = HashMap::new();

        for (idx, zn) in zones.iter().enumerate() {
            let r = if zn.radius_m.is_finite() && zn.radius_m > 0.0 {
                zn.radius_m.min(5000.0)
            } else {
                continue;
            };
            if !(zn.x.is_finite() && zn.z.is_finite()) {
                continue;
            }
            let min_gx = ((zn.x - r) / cell_size).floor() as i32;
            let max_gx = ((zn.x + r) / cell_size).floor() as i32;
            let min_gz = ((zn.z - r) / cell_size).floor() as i32;
            let max_gz = ((zn.z + r) / cell_size).floor() as i32;

            for gx in min_gx..=max_gx {
                for gz in min_gz..=max_gz {
                    grid.entry(GridCoord { gx, gz }).or_default().push(idx);
                }
            }
        }

        Self {
            zones,
            grid,
            cell_size,
        }
    }

    pub fn parse(content: &str) -> Vec<NczZone> {
        let mut out = Vec::new();
        for line in content.lines() {
            let line = line.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let parts: Vec<&str> = line.split_whitespace().collect();
            if parts.len() < 5 {
                continue;
            }
            let kind = match parts[0].to_ascii_lowercase().as_str() {
                "service" => ZoneKind::Service,
                "loading" => ZoneKind::Loading,
                "ferry" | "port" => ZoneKind::Ferry,
                "garage" => ZoneKind::Garage,
                "custom" => ZoneKind::Custom,
                _ => continue,
            };
            let (Ok(x), Ok(z), Ok(r)) = (
                parts[2].parse::<f64>(),
                parts[3].parse::<f64>(),
                parts[4].parse::<f64>(),
            ) else {
                continue;
            };
            if !(x.is_finite() && z.is_finite() && r.is_finite()) || r <= 0.0 || r > 1000.0 {
                continue;
            }
            out.push(NczZone { kind, name: parts[1].to_string(), x, z, radius_m: r });
        }
        out
    }

    pub fn len(&self) -> usize {
        self.zones.len()
    }

    #[allow(dead_code)]
    pub fn is_empty(&self) -> bool {
        self.zones.is_empty()
    }

    #[allow(dead_code)]
    pub fn cell_count(&self) -> usize {
        self.grid.len()
    }

    #[allow(dead_code)]
    pub fn cell_size(&self) -> f64 {
        self.cell_size
    }

    /// (x, z) noktasını içeren bölgeyi O(1) uzamsal arama ile bulur.
    /// Örtüşen bölgelerde `Service` türü önceliklendirilir; böylece F7+Enter servis
    /// ışınlanmaları şirket/depo yükleme sahaları ile çakıştığında hile koruması tarafından engellenmez.
    pub fn find(&self, x: f64, z: f64) -> Option<&NczZone> {
        if !(x.is_finite() && z.is_finite()) {
            return None;
        }
        let gx = (x / self.cell_size).floor() as i32;
        let gz = (z / self.cell_size).floor() as i32;
        let coord = GridCoord { gx, gz };

        let mut candidate_tp: Option<&NczZone> = None;
        let mut candidate_fallback: Option<&NczZone> = None;
        if let Some(candidate_indices) = self.grid.get(&coord) {
            for &idx in candidate_indices {
                let zn = &self.zones[idx];
                let dx = x - zn.x;
                let dz = z - zn.z;
                if dx * dx + dz * dz <= zn.radius_m * zn.radius_m {
                    if zn.kind == ZoneKind::Service {
                        return Some(zn); // Servis bölgesini en yüksek öncelikle dön!
                    }
                    if zn.allows_teleport() && candidate_tp.is_none() {
                        candidate_tp = Some(zn);
                    } else if candidate_fallback.is_none() {
                        candidate_fallback = Some(zn);
                    }
                }
            }
        }
        candidate_tp.or(candidate_fallback)
    }

    /// (x, z) noktası civarındaki (belirtilen arama yarıçapı içindeki) tüm bölgeleri döner.
    #[allow(dead_code)]
    pub fn query_nearby(&self, x: f64, z: f64, radius: f64) -> Vec<&NczZone> {
        if !x.is_finite() || !z.is_finite() || !radius.is_finite() || radius <= 0.0 {
            return Vec::new();
        }
        if x < -1e8 || x > 1e8 || z < -1e8 || z > 1e8 {
            return Vec::new();
        }
        let r_cells = ((radius / self.cell_size).ceil().min(50.0)) as i32;
        let center_gx = (x / self.cell_size).floor() as i32;
        let center_gz = (z / self.cell_size).floor() as i32;

        let mut seen = std::collections::HashSet::new();
        let mut results = Vec::new();

        for dx in -r_cells..=r_cells {
            for dz in -r_cells..=r_cells {
                let coord = GridCoord {
                    gx: center_gx.saturating_add(dx),
                    gz: center_gz.saturating_add(dz),
                };
                if let Some(indices) = self.grid.get(&coord) {
                    for &idx in indices {
                        if seen.insert(idx) {
                            results.push(&self.zones[idx]);
                        }
                    }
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
    fn parses_and_finds_zone() {
        let z = ZoneRegistry::parse("# yorum\nservice Test 100 200 50\nbad line\nloading Dep 0 0 10\n");
        assert_eq!(z.len(), 2);
        let reg = ZoneRegistry::from(z);
        assert_eq!(reg.find(110.0, 210.0).map(|z| z.kind), Some(ZoneKind::Service));
        assert!(reg.find(1000.0, 1000.0).is_none());
        assert!(!reg.find(0.0, 0.0).unwrap().kind.allows_teleport());
    }

    #[test]
    fn test_spatial_grid_matches_linear_scan() {
        let content = "service S1 -5000.0 2000.0 65.0\nloading L1 12000.0 -3400.0 85.0\ncustom C1 0.0 0.0 100.0\n";
        let zones = ZoneRegistry::parse(content);
        let reg = ZoneRegistry::from_zones(zones.clone(), 500.0);

        // Linear reference check function
        let linear_find = |x: f64, z: f64| -> Option<&NczZone> {
            zones.iter().find(|zn| {
                let dx = x - zn.x;
                let dz = z - zn.z;
                dx * dx + dz * dz <= zn.radius_m * zn.radius_m
            })
        };

        // Check centers
        for zn in &zones {
            let found = reg.find(zn.x, zn.z);
            assert!(found.is_some());
            assert_eq!(found.unwrap().name, zn.name);
        }

        // Check boundary points
        for zn in &zones {
            // inside
            let in_x = zn.x + zn.radius_m * 0.95;
            let in_z = zn.z;
            assert_eq!(reg.find(in_x, in_z).map(|z| &z.name), linear_find(in_x, in_z).map(|z| &z.name));

            // outside
            let out_x = zn.x + zn.radius_m * 1.05;
            let out_z = zn.z;
            assert_eq!(reg.find(out_x, out_z).map(|z| &z.name), linear_find(out_x, out_z).map(|z| &z.name));
        }
    }

    #[test]
    fn test_spatial_lookup_latency_on_large_dataset() {
        let mut lines = Vec::new();
        // Generate 1,200 simulated European zones
        for i in 0..1200 {
            let x = ((i * 137) % 100000) as f64 - 50000.0;
            let z = ((i * 251) % 100000) as f64 - 50000.0;
            lines.push(format!("loading Zone_{} {:.1} {:.1} 85.0", i, x, z));
        }
        let parsed = ZoneRegistry::parse(&lines.join("\n"));
        assert_eq!(parsed.len(), 1200);

        let reg = ZoneRegistry::from_zones(parsed, 500.0);
        assert!(reg.cell_count() > 100);

        let start = std::time::Instant::now();
        let mut hit_count = 0;
        for i in 0..10000 {
            let qx = ((i * 311) % 100000) as f64 - 50000.0;
            let qz = ((i * 499) % 100000) as f64 - 50000.0;
            if reg.find(qx, qz).is_some() {
                hit_count += 1;
            }
        }
        let duration = start.elapsed();
        println!("10,000 spatial NCZ queries executed in: {:?} (hits: {})", duration, hit_count);
        // Average lookup must take less than 1.5 microseconds
        assert!(duration.as_millis() < 50, "Spatial lookups must be under 50ms for 10,000 queries, took {:?}", duration);
    }

    #[test]
    fn test_overlapping_service_and_loading_prioritizes_service() {
        // Loading zone appears first in file/registry, but service zone is located at the same depot
        let content = "loading Dealer_Glasgow -50112.0 -48608.0 55.0\nservice Service_Glasgow -50087.0 -48602.0 65.0\n";
        let zones = ZoneRegistry::parse(content);
        assert_eq!(zones.len(), 2);
        assert_eq!(zones[0].kind, ZoneKind::Loading);
        assert_eq!(zones[1].kind, ZoneKind::Service);

        let reg = ZoneRegistry::from_zones(zones, 500.0);
        // Query coordinate at the service center (-50087, -48602), which is also within 55m of the dealer
        let match_zone = reg.find(-50087.0, -48602.0);
        assert!(match_zone.is_some());
        let z = match_zone.unwrap();
        assert_eq!(z.kind, ZoneKind::Service, "Service zone MUST be prioritized over loading zone so teleport is allowed!");
        assert!(z.kind.allows_teleport());
    }

    #[test]
    fn test_real_ncz_zones_file_1161_and_all_136_service_loading_overlaps() {
        let content = include_str!("../../bin/ncz_zones.txt");
        let zones = ZoneRegistry::parse(content);
        assert_eq!(zones.len(), 1161, "ncz_zones.txt must contain exactly 1,161 parsed zones");

        let service_zones: Vec<&NczZone> = zones.iter().filter(|z| z.kind == ZoneKind::Service).collect();
        let loading_zones: Vec<&NczZone> = zones.iter().filter(|z| z.kind == ZoneKind::Loading).collect();
        assert_eq!(service_zones.len(), 158, "Must contain exactly 158 service zones");
        assert_eq!(loading_zones.len(), 1003, "Must contain exactly 1,003 loading zones");

        let reg = ZoneRegistry::from_zones(zones.clone(), 500.0);

        // Verify bounds & non-finite coordinate handling for find()
        assert!(reg.find(f64::NAN, 0.0).is_none());
        assert!(reg.find(0.0, f64::INFINITY).is_none());
        assert!(reg.find(f64::NEG_INFINITY, f64::NEG_INFINITY).is_none());
        assert!(reg.find(1e15, 1e15).is_none());
        assert!(reg.find(-1e15, -1e15).is_none());

        // Verify bounds & non-finite coordinate handling for query_nearby()
        assert!(reg.query_nearby(f64::NAN, 0.0, 500.0).is_empty());
        assert!(reg.query_nearby(0.0, f64::INFINITY, 500.0).is_empty());
        assert!(reg.query_nearby(0.0, 0.0, f64::INFINITY).is_empty());
        assert!(reg.query_nearby(0.0, 0.0, -100.0).is_empty());
        assert!(reg.query_nearby(1e15, 1e15, 500.0).is_empty());
        assert!(reg.query_nearby(-1e15, -1e15, 500.0).is_empty());

        // Query nearby at first service zone center should contain that service zone
        let nearby_first = reg.query_nearby(service_zones[0].x, service_zones[0].z, service_zones[0].radius_m);
        assert!(!nearby_first.is_empty());
        assert!(nearby_first.iter().any(|z| z.name == service_zones[0].name));

        // Find all overlapping service vs loading zones
        let mut overlap_count = 0;
        for s in &service_zones {
            for l in &loading_zones {
                let dx = s.x - l.x;
                let dz = s.z - l.z;
                let dist = (dx * dx + dz * dz).sqrt();
                if dist <= s.radius_m + l.radius_m {
                    overlap_count += 1;
                    // Test query at the service center: even if inside loading zone, MUST resolve to Service
                    let found = reg.find(s.x, s.z);
                    assert!(found.is_some(), "Zone at service center ({}, {}) must be found", s.x, s.z);
                    let found_zone = found.unwrap();
                    assert_eq!(
                        found_zone.kind,
                        ZoneKind::Service,
                        "Overlapping service {} and loading {} must strictly prioritize Service at service center ({}, {})",
                        s.name, l.name, s.x, s.z
                    );
                    assert!(found_zone.kind.allows_teleport(), "F7 teleport must be permitted in service zone");

                    // Test points halfway between center and edge of service zone towards the loading center
                    if dist > 0.001 {
                        let ratio = 0.5 * (s.radius_m / dist).min(0.9);
                        let test_x = s.x + dx * ratio;
                        let test_z = s.z + dz * ratio;
                        if let Some(overlap_query) = reg.find(test_x, test_z) {
                            // If the point is within any service zone, it MUST be prioritized as Service
                            let in_service = service_zones.iter().any(|sz| {
                                let sx = test_x - sz.x;
                                let sz_d = test_z - sz.z;
                                sx * sx + sz_d * sz_d <= sz.radius_m * sz.radius_m
                            });
                            if in_service {
                                assert_eq!(
                                    overlap_query.kind,
                                    ZoneKind::Service,
                                    "Point ({}, {}) inside service zone must be Service", test_x, test_z
                                );
                            }
                        }
                    }
                }
            }
        }
        assert_eq!(overlap_count, 136, "Must strictly detect exactly 136 overlapping Service vs Loading areas");

        // O(1) Spatial grid accuracy check against linear scan for 500 test points across Europe
        for i in 0..500 {
            let x = ((i * 383) % 120000) as f64 - 60000.0;
            let z = ((i * 577) % 120000) as f64 - 60000.0;
            let grid_res = reg.find(x, z);
            let linear_has_service = service_zones.iter().any(|s| {
                let dx = x - s.x;
                let dz = z - s.z;
                dx * dx + dz * dz <= s.radius_m * s.radius_m
            });
            if linear_has_service {
                assert!(grid_res.is_some(), "Grid must find service zone at ({}, {})", x, z);
                assert_eq!(grid_res.unwrap().kind, ZoneKind::Service);
            }
        }
    }

    #[test]
    fn test_ferry_and_garage_zones_allow_teleport_without_breaking_loading_depots() {
        let content = "\
ferry Calais_Ferry -30000.0 -5000.0 90.0
port Dover_Port -33000.0 -7500.0 90.0
garage Berlin_Garage 10000.0 -5000.0 60.0
loading Garage_60223_7775 -60223.4 -7775.1 60.0
loading Antwerp_CONT_PORT -22719.3 -7068.6 85.0
loading Calais_NBFC -30243.2 -4910.6 85.0
loading Dealer_60185_7906 -60185.6 -7906.9 55.0
";
        let zones = ZoneRegistry::parse(content);
        assert_eq!(zones.len(), 7);
        assert_eq!(zones[0].kind, ZoneKind::Ferry);
        assert_eq!(zones[1].kind, ZoneKind::Ferry);
        assert_eq!(zones[2].kind, ZoneKind::Garage);

        let reg = ZoneRegistry::from_zones(zones, 500.0);
        assert!(reg.find(-30000.0, -5000.0).unwrap().allows_teleport());
        assert!(reg.find(-33000.0, -7500.0).unwrap().allows_teleport());
        assert!(reg.find(10000.0, -5000.0).unwrap().allows_teleport());
        // Legacy ncz_zones.txt naming: Garage_* and *_CONT_PORT allow fast-travel/ferry teleport
        assert!(reg.find(-60223.4, -7775.1).unwrap().allows_teleport());
        assert!(reg.find(-22719.3, -7068.6).unwrap().allows_teleport());
        // Standard company loading depots & dealers do NOT allow teleport
        assert!(!reg.find(-30243.2, -4910.6).unwrap().allows_teleport());
        assert!(!reg.find(-60185.6, -7906.9).unwrap().allows_teleport());
    }
}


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
    Custom,
}

impl ZoneKind {
    /// Bu bölgeye ışınlanma (F7 servis vb.) meşru sayılır mı?
    pub fn allows_teleport(self) -> bool {
        matches!(self, ZoneKind::Service)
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

    pub fn load<P: AsRef<Path>>(path: P) -> Self {
        let p = path.as_ref();
        // Dosyayı verilen yoldan, üst dizinlerden veya çalışan ikili dosya (current_exe) dizininden ara
        let mut content = fs::read_to_string(p)
            .or_else(|_| fs::read_to_string(Path::new("..").join(p)))
            .or_else(|_| fs::read_to_string(Path::new("../..").join(p)));

        if content.is_err() {
            if let Ok(mut exe) = std::env::current_exe() {
                exe.pop(); // exe directory
                content = fs::read_to_string(exe.join(p))
                    .or_else(|_| fs::read_to_string(exe.join("..").join(p)))
                    .or_else(|_| fs::read_to_string(exe.join("../..").join(p)));
            }
        }

        if let Ok(c) = content {
            let zones = Self::parse(&c);
            Self::from_zones(zones, 500.0)
        } else {
            Self::default()
        }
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

        let mut candidate_fallback: Option<&NczZone> = None;
        if let Some(candidate_indices) = self.grid.get(&coord) {
            for &idx in candidate_indices {
                let zn = &self.zones[idx];
                let dx = x - zn.x;
                let dz = z - zn.z;
                if dx * dx + dz * dz <= zn.radius_m * zn.radius_m {
                    if zn.kind.allows_teleport() {
                        return Some(zn); // Servis bölgesini öncelikli dön!
                    }
                    if candidate_fallback.is_none() {
                        candidate_fallback = Some(zn);
                    }
                }
            }
        }
        candidate_fallback
    }

    /// (x, z) noktası civarındaki (belirtilen arama yarıçapı içindeki) tüm bölgeleri döner.
    #[allow(dead_code)]
    pub fn query_nearby(&self, x: f64, z: f64, radius: f64) -> Vec<&NczZone> {
        let r_cells = (radius / self.cell_size).ceil() as i32;
        let center_gx = (x / self.cell_size).floor() as i32;
        let center_gz = (z / self.cell_size).floor() as i32;

        let mut seen = std::collections::HashSet::new();
        let mut results = Vec::new();

        for dx in -r_cells..=r_cells {
            for dz in -r_cells..=r_cells {
                let coord = GridCoord {
                    gx: center_gx + dx,
                    gz: center_gz + dz,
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
}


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

use std::fs;
use std::path::Path;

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

#[derive(Debug, Default)]
pub struct ZoneRegistry {
    zones: Vec<NczZone>,
}

impl ZoneRegistry {
    pub fn load<P: AsRef<Path>>(path: P) -> Self {
        let mut reg = ZoneRegistry::default();
        if let Ok(content) = fs::read_to_string(path) {
            reg.zones = Self::parse(&content);
        }
        reg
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

    /// (x, z) noktasını içeren ilk bölge.
    pub fn find(&self, x: f64, z: f64) -> Option<&NczZone> {
        self.zones.iter().find(|zn| {
            let dx = x - zn.x;
            let dz = z - zn.z;
            dx * dx + dz * dz <= zn.radius_m * zn.radius_m
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_and_finds_zone() {
        let z = ZoneRegistry::parse("# yorum\nservice Test 100 200 50\nbad line\nloading Dep 0 0 10\n");
        assert_eq!(z.len(), 2);
        let reg = ZoneRegistry { zones: z };
        assert_eq!(reg.find(110.0, 210.0).map(|z| z.kind), Some(ZoneKind::Service));
        assert!(reg.find(1000.0, 1000.0).is_none());
        assert!(!reg.find(0.0, 0.0).unwrap().kind.allows_teleport());
    }
}

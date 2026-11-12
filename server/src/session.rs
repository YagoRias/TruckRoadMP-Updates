use std::collections::HashMap;
use std::net::SocketAddr;
use std::time::Instant;
use truckroad_shared::PlayerSyncPacket;

#[allow(dead_code)]
#[derive(Debug, Clone)]
pub struct PlayerSession {
    pub id: u32,
    pub addr: SocketAddr,
    pub name: String,
    pub base_username: String,
    pub steam_id: u64,
    pub last_seen: Instant,
    pub ping_ms: u32,
    pub last_sync: Option<PlayerSyncPacket>,
    pub is_admin: bool,
    pub spawned_at: Instant,
    pub last_telemetry_log: Instant,
    pub aoi_known_players: std::collections::HashSet<u32>,
    /// Oyuncu şu an bir NCZ bölgesinde mi (yalnızca doğrulanmış paketlerle güncellenir).
    pub in_zone: bool,
    /// NCZ/servis çıkışı sonrası geçici hayalet modu bitiş zamanı.
    pub ghost_until: Option<Instant>,
    /// Son servis ışınlanma yetkisi verilme zamanı (kötüye kullanım sınırı).
    pub last_zone_tp: Option<Instant>,
    /// Oyuncu tırının/dorsesinin tam yapılandırması (birleştirilmiş blob).
    pub customization: Option<Vec<u8>>,
    /// Yapılandırma parçalarının birleştirme durumu.
    pub customization_hash: u32,
    pub customization_received: u8,
    pub customization_expected: u8,
    /// Oyuncu aracinin tam tanimi (ham .sii) - tirma ve dorse icin ayri ayri.
    pub definition_truck: Option<Vec<u8>>,
    pub definition_trailer: Option<Vec<u8>>,
    /// Parca birlestirme durumu (stream 0 = tir, 1 = dorse).
    pub definition_state: [DefinitionStreamState; 2],
}

/// Bir tanim akisinin birlestirme durumu.
#[allow(dead_code)]
#[derive(Debug, Clone, Default)]
pub struct DefinitionStreamState {
    pub received: u8,
    pub expected: u8,
    pub data: Vec<u8>,
}

pub struct SessionManager {
    next_id: u32,
    players: HashMap<u32, PlayerSession>,
    addr_to_id: HashMap<SocketAddr, u32>,
}

impl SessionManager {
    pub fn new() -> Self {
        Self {
            next_id: 1,
            players: HashMap::new(),
            addr_to_id: HashMap::new(),
        }
    }

    pub fn register(&mut self, addr: SocketAddr, name: String, base_username: String, steam_id: u64) -> u32 {
        if let Some(&existing_id) = self.addr_to_id.get(&addr) {
            if let Some(player) = self.players.get_mut(&existing_id) {
                player.last_seen = Instant::now();
                player.name = name;
                player.base_username = base_username;
                return existing_id;
            }
        }

        let id = self.next_id;
        self.next_id += 1;

        let session = PlayerSession {
            id,
            addr,
            name,
            base_username,
            steam_id,
            last_seen: Instant::now(),
            ping_ms: 0,
            last_sync: None,
            is_admin: false,
            spawned_at: Instant::now(),
            last_telemetry_log: Instant::now(),
            aoi_known_players: std::collections::HashSet::new(),
            in_zone: false,
            ghost_until: None,
            last_zone_tp: None,
            customization: None,
            customization_hash: 0,
            customization_received: 0,
            customization_expected: 0,
            definition_truck: None,
            definition_trailer: None,
            definition_state: [DefinitionStreamState::default(), DefinitionStreamState::default()],
        };

        self.players.insert(id, session);
        self.addr_to_id.insert(addr, id);
        id
    }

    pub fn get_by_id(&self, id: u32) -> Option<&PlayerSession> {
        self.players.get(&id)
    }

    pub fn update_name(&mut self, player_id: u32, new_name: String) -> bool {
        if let Some(player) = self.players.get_mut(&player_id) {
            player.name = new_name;
            return true;
        }
        false
    }

    pub fn get_by_id_mut(&mut self, id: u32) -> Option<&mut PlayerSession> {
        self.players.get_mut(&id)
    }

    pub fn get_id_by_addr(&self, addr: &SocketAddr) -> Option<u32> {
        self.addr_to_id.get(addr).copied()
    }

    pub fn remove(&mut self, id: u32) -> Option<PlayerSession> {
        if let Some(player) = self.players.remove(&id) {
            self.addr_to_id.remove(&player.addr);
            Some(player)
        } else {
            None
        }
    }

    pub fn active_count(&self) -> usize {
        self.players.len()
    }

    pub fn iter(&self) -> impl Iterator<Item = &PlayerSession> {
        self.players.values()
    }

    pub fn prune_timeouts(&mut self, timeout_secs: u64) -> Vec<PlayerSession> {
        let now = Instant::now();
        let timed_out_ids: Vec<u32> = self.players
            .iter()
            .filter_map(|(&id, session)| {
                if now.duration_since(session.last_seen).as_secs() >= timeout_secs {
                    Some(id)
                } else {
                    None
                }
            })
            .collect();

        let mut removed = Vec::new();
        for id in timed_out_ids {
            if let Some(player) = self.remove(id) {
                removed.push(player);
            }
        }
        removed
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_session_registration_and_base_username_anchor() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40001".parse().unwrap();
        let id = mgr.register(addr, "[VTC] Demir".to_string(), "Demir".to_string(), 76561198888313060);

        let session = mgr.get_by_id(id).expect("Session should exist");
        assert_eq!(session.id, id);
        assert_eq!(session.name, "[VTC] Demir");
        assert_eq!(session.base_username, "Demir");
        assert_eq!(session.steam_id, 76561198888313060);

        // Update tag / name
        assert!(mgr.update_name(id, "[NEWTAG] Demir".to_string()));
        let updated = mgr.get_by_id(id).unwrap();
        assert_eq!(updated.name, "[NEWTAG] Demir");
        assert_eq!(updated.base_username, "Demir"); // base_username remains anchored
    }
}

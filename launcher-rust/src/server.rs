use std::net::UdpSocket;
use std::path::Path;
use std::process::Command;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};
use truckroad_shared::packet::{PacketType, WorldStateQueryPacket, WorldStateSyncPacket, MAGIC_HEADER};

pub fn ping_server(host: &str, port: u16) -> serde_json::Value {
    let clean_host = if host.is_empty() { "olivia.hidencloud.com" } else { host };
    let clean_port = if port == 0 { 24699 } else { port };
    let addr = format!("{}:{}", clean_host, clean_port);

    let socket = match UdpSocket::bind("0.0.0.0:0") {
        Ok(s) => s,
        Err(_) => return serde_json::json!({ "online": false, "pingMs": 0, "error": "Bind failed" }),
    };

    if socket.set_read_timeout(Some(Duration::from_millis(1200))).is_err() {
        return serde_json::json!({ "online": false, "pingMs": 0, "error": "Timeout set failed" });
    }

    let start_instant = Instant::now();
    let now_ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as u64;

    let mut packet = [0u8; 17];
    packet[0..4].copy_from_slice(&0x504D5254u32.to_le_bytes()); // "TRMP"
    packet[4] = 0x03; // Ping opcode
    packet[5..9].copy_from_slice(&1u32.to_le_bytes()); // Sequence 1
    packet[9..17].copy_from_slice(&now_ms.to_le_bytes()); // Timestamp

    if socket.send_to(&packet, &addr).is_err() {
        return serde_json::json!({ "online": false, "pingMs": 0, "error": "Send failed" });
    }

    let mut buf = [0u8; 64];
    match socket.recv_from(&mut buf) {
        Ok((len, _)) if len > 0 => {
            let ping_ms = start_instant.elapsed().as_millis() as u64;
            serde_json::json!({
                "online": true,
                "pingMs": ping_ms,
                "bytes": len
            })
        }
        _ => {
            serde_json::json!({
                "online": false,
                "pingMs": 0,
                "error": "Timeout"
            })
        }
    }
}

#[cfg(windows)]
use std::os::windows::process::CommandExt;

/// Server-authoritative world state (time, weather, AI traffic) queried before game launch.
#[derive(Debug, Clone, Copy)]
#[allow(dead_code)]
pub struct WorldStateInfo {
    pub game_time_minutes: u32, // 0..1439
    pub weather_id: u8,          // 0=Clear, 1=Cloudy, 2=Rain, 3=Storm
    pub rain_intensity: f32,     // 0..1
    pub fog_intensity: f32,      // 0..1
    pub temperature_c: i8,
    pub ai_traffic_enabled: bool,
}

/// Queries the server for its current authoritative world state.
/// Returns `None` on timeout, send failure or malformed reply (never panics).
pub fn query_world_state(host: &str, port: u16) -> Option<WorldStateInfo> {
    let clean_host = if host.trim().is_empty() { "olivia.hidencloud.com" } else { host.trim() };
    let clean_port = if port == 0 { 24699 } else { port };
    let addr = format!("{}:{}", clean_host, clean_port);

    let socket = UdpSocket::bind("0.0.0.0:0").ok()?;
    socket.set_read_timeout(Some(Duration::from_millis(1200))).ok()?;

    let now_ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as u64;

    let query = WorldStateQueryPacket {
        magic: MAGIC_HEADER,
        packet_type: PacketType::WorldStateQuery as u8,
        sequence: 1,
        timestamp_ms: now_ms,
    };

    socket.send_to(&query.to_bytes(), &addr).ok()?;

    let mut buf = [0u8; 64];
    let (len, _) = socket.recv_from(&mut buf).ok()?;
    if len < WorldStateSyncPacket::SIZE {
        return None;
    }

    let ws = WorldStateSyncPacket::from_bytes(&buf[..len])?;
    Some(WorldStateInfo {
        game_time_minutes: ws.game_time_minutes,
        weather_id: ws.weather_id,
        rain_intensity: ws.rain_intensity,
        fog_intensity: ws.fog_intensity,
        temperature_c: ws.temperature_c,
        ai_traffic_enabled: ws.ai_traffic_enabled != 0,
    })
}

pub fn check_server_running() -> bool {
    let mut cmd = Command::new("netstat.exe");
    cmd.args(["-ano"]);
    #[cfg(windows)]
    cmd.creation_flags(0x08000000);
    let output = cmd.output();
    if let Ok(out) = output {
        let text = String::from_utf8_lossy(&out.stdout);
        text.contains(":7777")
    } else {
        false
    }
}

pub fn start_local_server(root_dir: &Path) -> serde_json::Value {
    let server_exe = root_dir.join("bin").join("truckroad-server.exe");
    if !server_exe.exists() {
        return serde_json::json!({ "success": false, "error": "truckroad-server.exe not found" });
    }

    let bin_dir = root_dir.join("bin");
    match Command::new(&server_exe)
        .current_dir(&bin_dir)
        .spawn()
    {
        Ok(_) => serde_json::json!({ "success": true, "message": "Local server started" }),
        Err(e) => serde_json::json!({ "success": false, "error": e.to_string() }),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_ping_packet_structure() {
        let now_ms = 1700000000000u64;
        let mut packet = [0u8; 17];
        packet[0..4].copy_from_slice(&0x504D5254u32.to_le_bytes()); // "TRMP"
        packet[4] = 0x03; // Ping opcode
        packet[5..9].copy_from_slice(&1u32.to_le_bytes()); // Sequence 1
        packet[9..17].copy_from_slice(&now_ms.to_le_bytes()); // Timestamp

        assert_eq!(&packet[0..4], b"TRMP");
        assert_eq!(packet[4], 0x03);
        assert_eq!(u32::from_le_bytes(packet[5..9].try_into().unwrap()), 1);
        assert_eq!(u64::from_le_bytes(packet[9..17].try_into().unwrap()), now_ms);
    }

    #[test]
    fn test_ping_server_unreachable() {
        let res = ping_server("127.0.0.1", 1);
        assert_eq!(res.get("online").and_then(|v| v.as_bool()), Some(false));
    }

    #[test]
    fn test_world_state_query_packet_layout() {
        let now_ms = 1700000000000u64;
        let query = WorldStateQueryPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::WorldStateQuery as u8,
            sequence: 1,
            timestamp_ms: now_ms,
        };

        let bytes = query.to_bytes();
        assert_eq!(bytes.len(), 17);
        assert_eq!(&bytes[0..4], b"TRMP");
        assert_eq!(bytes[4], 0x0F);
        assert_eq!(u32::from_le_bytes(bytes[5..9].try_into().unwrap()), 1);
        assert_eq!(u64::from_le_bytes(bytes[9..17].try_into().unwrap()), now_ms);

        // A WorldStateSync reply must round-trip into WorldStateInfo
        let ws = WorldStateSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::WorldStateSync as u8,
            server_tick: 42,
            game_time_minutes: 840,
            time_scale: 6.0,
            weather_id: 2,
            rain_intensity: 0.75,
            fog_intensity: 0.25,
            temperature_c: 16,
            ai_traffic_enabled: 1,
        };
        let parsed = WorldStateSyncPacket::from_bytes(&ws.to_bytes()).expect("Should parse WorldStateSyncPacket");
        let gtime = parsed.game_time_minutes;
        let wid = parsed.weather_id;
        let traffic = parsed.ai_traffic_enabled;
        assert_eq!(gtime, 840);
        assert_eq!(wid, 2);
        assert_eq!(traffic, 1);
    }

    #[test]
    fn test_query_world_state_unreachable() {
        assert!(query_world_state("127.0.0.1", 1).is_none());
    }
}

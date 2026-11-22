use std::net::UdpSocket;
use std::path::Path;
use std::process::Command;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};
use truckroad_shared::packet::{PacketType, WorldStateQueryPacket, WorldStateSyncPacket, MAGIC_HEADER};

pub fn is_loopback_host(host: &str) -> bool {
    let h = host.trim();
    h == "127.0.0.1" || h.eq_ignore_ascii_case("localhost") || h == "::1"
}

/// Parses a `"host"` or `"host:port"` string into `(host, port)`, using `default_port`
/// when no `:port` suffix is provided. Rejects empty hosts or ports `0` / `>65535`.
pub fn parse_host_port(input: &str, default_port: u16) -> Option<(String, u16)> {
    let trimmed = input.trim();
    if trimmed.is_empty() {
        return None;
    }
    if let Some((h, p_str)) = trimmed.rsplit_once(':') {
        let host = h.trim();
        let port_str = p_str.trim();
        if host.is_empty() || host.contains(char::is_whitespace) {
            return None;
        }
        let port: u32 = port_str.parse().ok()?;
        if port == 0 || port > 65535 {
            return None;
        }
        Some((host.to_string(), port as u16))
    } else {
        if trimmed.contains(char::is_whitespace) || default_port == 0 {
            return None;
        }
        Some((trimmed.to_string(), default_port))
    }
}

pub fn ping_server(host: &str, port: u16) -> serde_json::Value {
    let clean_host = if host.trim().is_empty() { "olivia.hidencloud.com" } else { host.trim() };
    let clean_port = if port == 0 { 24699 } else { port };
    let addr = format!("{}:{}", clean_host, clean_port);

    let socket = match UdpSocket::bind("0.0.0.0:0") {
        Ok(s) => s,
        Err(_) => return serde_json::json!({ "host": clean_host, "port": clean_port, "online": false, "pingMs": 0, "error": "Bind failed" }),
    };

    let timeout_ms = if is_loopback_host(clean_host) { 300 } else { 1200 };
    if socket.set_read_timeout(Some(Duration::from_millis(timeout_ms))).is_err() {
        return serde_json::json!({ "host": clean_host, "port": clean_port, "online": false, "pingMs": 0, "error": "Timeout set failed" });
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
        return serde_json::json!({ "host": clean_host, "port": clean_port, "online": false, "pingMs": 0, "error": "Send failed" });
    }

    let mut buf = [0u8; 64];
    match socket.recv_from(&mut buf) {
        Ok((len, _)) if len > 0 => {
            let ping_ms = start_instant.elapsed().as_millis() as u64;
            serde_json::json!({
                "host": clean_host,
                "port": clean_port,
                "online": true,
                "pingMs": ping_ms,
                "bytes": len
            })
        }
        _ => {
            serde_json::json!({
                "host": clean_host,
                "port": clean_port,
                "online": false,
                "pingMs": 0,
                "error": "Timeout"
            })
        }
    }
}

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

const PKT_LIVE_DIRECTORY_QUERY: u8 = 0x17;
const PKT_LIVE_DIRECTORY_RESPONSE: u8 = 0x18;

/// Local server ports probed in priority order (24699 primary, 7777 fallback).
pub const LOCAL_SERVER_PORTS: [u16; 2] = [24699, 7777];

pub fn is_local_probe_port(port: u16) -> bool {
    LOCAL_SERVER_PORTS.contains(&port)
}

/// Probes `host` across `ports` in order, returning the first online snapshot
/// (preserving its detected `"port"`), or the primary port's offline snapshot.
pub fn query_local_live_directory_ports(host: &str, ports: &[u16]) -> serde_json::Value {
    let mut first_offline: Option<serde_json::Value> = None;
    for &port in ports {
        let res = query_live_directory(host, port);
        if res.get("online").and_then(|v| v.as_bool()).unwrap_or(false) {
            return res;
        }
        if first_offline.is_none() {
            first_offline = Some(res);
        }
    }
    first_offline.unwrap_or_else(|| query_live_directory(host, LOCAL_SERVER_PORTS[0]))
}

/// Probes `127.0.0.1:24699` first and automatically falls back to `127.0.0.1:7777`.
pub fn query_local_live_directory() -> serde_json::Value {
    query_local_live_directory_ports("127.0.0.1", &LOCAL_SERVER_PORTS)
}

/// Queries the server's live directory snapshot over UDP `0x17`/`0x18`.
///
/// Wire format:
/// - Request (17 bytes): `[MAGIC_HEADER LE][0x17][seq u32 LE][timestamp_ms u64 LE]`
/// - Response (5 + N bytes, <= 16384 B): `[MAGIC_HEADER LE][0x18]<UTF-8 JSON>`
///
/// If the server is older or `0x17` times out, gracefully falls back to `ping_server`
/// so online status & ping still work cleanly.
pub fn query_live_directory(host: &str, port: u16) -> serde_json::Value {
    let clean_host = if host.trim().is_empty() { "olivia.hidencloud.com" } else { host.trim() };
    let clean_port = if port == 0 { 24699 } else { port };
    let addr = format!("{}:{}", clean_host, clean_port);

    let socket = match UdpSocket::bind("0.0.0.0:0") {
        Ok(s) => s,
        Err(_) => return serde_json::json!({ "host": clean_host, "port": clean_port, "online": false, "pingMs": 0, "error": "Bind failed", "data": null }),
    };

    let timeout_ms = if is_loopback_host(clean_host) { 300 } else { 1200 };
    if socket.set_read_timeout(Some(Duration::from_millis(timeout_ms))).is_err() {
        return serde_json::json!({ "host": clean_host, "port": clean_port, "online": false, "pingMs": 0, "error": "Timeout set failed", "data": null });
    }

    let start_instant = Instant::now();
    let now_ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as u64;

    let mut packet = [0u8; 17];
    packet[0..4].copy_from_slice(&MAGIC_HEADER.to_le_bytes());
    packet[4] = PKT_LIVE_DIRECTORY_QUERY;
    packet[5..9].copy_from_slice(&1u32.to_le_bytes());
    packet[9..17].copy_from_slice(&now_ms.to_le_bytes());

    if socket.send_to(&packet, &addr).is_ok() {
        let mut buf = vec![0u8; 16384];
        if let Ok((len, _)) = socket.recv_from(&mut buf) {
            if len >= 5
                && buf[0..4] == MAGIC_HEADER.to_le_bytes()
                && buf[4] == PKT_LIVE_DIRECTORY_RESPONSE
            {
                if let Ok(parsed) = serde_json::from_slice::<serde_json::Value>(&buf[5..len]) {
                    let ping_ms = start_instant.elapsed().as_millis() as u64;
                    return serde_json::json!({
                        "host": clean_host,
                        "port": clean_port,
                        "online": true,
                        "pingMs": ping_ms,
                        "fallback": false,
                        "data": parsed
                    });
                }
            }
        }
    }

    // Graceful fallback to legacy Ping (0x03) for older servers
    let ping = ping_server(clean_host, clean_port);
    if ping.get("online").and_then(|v| v.as_bool()).unwrap_or(false) {
        let ping_ms = ping.get("pingMs").and_then(|v| v.as_u64()).unwrap_or(0);
        return serde_json::json!({
            "host": clean_host,
            "port": clean_port,
            "online": true,
            "pingMs": ping_ms,
            "fallback": true,
            "data": {
                "name": if is_loopback_host(clean_host) { "Yerel Sunucu" } else { "TruckRoad Europe 1" },
                "version": "v0.3.13",
                "players_online": 0,
                "max_players": 128,
                "ai_traffic": true,
                "speed_limit_kph": 130,
                "game_time_minutes": 720,
                "weather": "clear",
                "weather_id": 0,
                "rain": 0.0,
                "players": [],
                "events": []
            }
        });
    }

    serde_json::json!({
        "host": clean_host,
        "port": clean_port,
        "online": false,
        "pingMs": 0,
        "fallback": false,
        "error": ping.get("error").and_then(|v| v.as_str()).unwrap_or("Timeout"),
        "data": null
    })
}

pub fn check_server_running() -> bool {
    // Native Win32 process snapshot — zero `netstat.exe` child process spawn.
    crate::game::is_process_running("truckroad-server.exe")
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
    fn test_parse_host_port() {
        assert_eq!(
            parse_host_port("127.0.0.1:24699", 24699),
            Some(("127.0.0.1".to_string(), 24699))
        );
        assert_eq!(
            parse_host_port("  127.0.0.1:24700  ", 24699),
            Some(("127.0.0.1".to_string(), 24700))
        );
        assert_eq!(
            parse_host_port("olivia.hidencloud.com", 24699),
            Some(("olivia.hidencloud.com".to_string(), 24699))
        );
        assert_eq!(parse_host_port("", 24699), None);
        assert_eq!(parse_host_port("   ", 24699), None);
        assert_eq!(parse_host_port(":24699", 24699), None);
        assert_eq!(parse_host_port("127.0.0.1:0", 24699), None);
        assert_eq!(parse_host_port("127.0.0.1:70000", 24699), None);
        assert_eq!(parse_host_port("127.0.0.1:abc", 24699), None);
    }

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

    #[test]
    fn test_live_directory_query_roundtrip() {
        let mock = UdpSocket::bind("127.0.0.1:0").expect("bind mock live directory server");
        let port = mock.local_addr().unwrap().port();
        mock.set_read_timeout(Some(Duration::from_secs(3))).unwrap();

        let handle = std::thread::spawn(move || {
            let mut req = [0u8; 64];
            let (n, src) = mock.recv_from(&mut req).expect("recv 0x17 query");
            assert_eq!(n, 17, "LiveDirectoryQuery must be exactly 17 bytes");
            assert_eq!(&req[0..4], &MAGIC_HEADER.to_le_bytes());
            assert_eq!(req[4], PKT_LIVE_DIRECTORY_QUERY);
            assert_eq!(u32::from_le_bytes(req[5..9].try_into().unwrap()), 1);

            let payload = serde_json::json!({
                "name": "TruckRoad Europe 1",
                "version": "v0.3.13",
                "players_online": 2,
                "max_players": 128,
                "ai_traffic": true,
                "speed_limit_kph": 130,
                "game_time_minutes": 750,
                "weather": "clear",
                "weather_id": 0,
                "rain": 0.0,
                "players": [
                    { "id": 1, "name": "KaptanTR", "x": -1234.5, "z": 5678.9, "yaw": 1.57, "speed": 85, "ncz": false },
                    { "id": 2, "name": "DuisburgKing", "x": -14500.0, "z": -6200.0, "yaw": 0.0, "speed": 0, "ncz": true }
                ],
                "events": [
                    { "id": 1001, "kind": "accident", "x": 1200.0, "z": -3400.0, "ttl": 420 }
                ]
            });
            let json_bytes = serde_json::to_vec(&payload).unwrap();
            let mut resp = Vec::with_capacity(5 + json_bytes.len());
            resp.extend_from_slice(&MAGIC_HEADER.to_le_bytes());
            resp.push(PKT_LIVE_DIRECTORY_RESPONSE);
            resp.extend_from_slice(&json_bytes);
            mock.send_to(&resp, src).unwrap();
        });

        let res = query_live_directory("127.0.0.1", port);
        handle.join().unwrap();

        assert_eq!(res.get("online").and_then(|v| v.as_bool()), Some(true));
        assert_eq!(res.get("fallback").and_then(|v| v.as_bool()), Some(false));
        let data = res.get("data").expect("data object must be present");
        assert_eq!(data.get("name").and_then(|v| v.as_str()), Some("TruckRoad Europe 1"));
        assert_eq!(data.get("players_online").and_then(|v| v.as_u64()), Some(2));
        assert_eq!(data.get("players").and_then(|v| v.as_array()).map(|a| a.len()), Some(2));
        assert_eq!(data.get("events").and_then(|v| v.as_array()).map(|a| a.len()), Some(1));
    }

    #[test]
    fn test_live_directory_query_fallback_to_ping() {
        let mock = UdpSocket::bind("127.0.0.1:0").expect("bind legacy mock server");
        let port = mock.local_addr().unwrap().port();
        mock.set_read_timeout(Some(Duration::from_secs(4))).unwrap();

        let handle = std::thread::spawn(move || {
            let mut req = [0u8; 64];
            // 1. Receive 0x17 and ignore (simulating legacy server)
            let (n1, _) = mock.recv_from(&mut req).expect("recv 0x17");
            assert_eq!(n1, 17);
            assert_eq!(req[4], PKT_LIVE_DIRECTORY_QUERY);
            // 2. Receive fallback 0x03 Ping and reply with Pong
            let (n2, src) = mock.recv_from(&mut req).expect("recv fallback 0x03 Ping");
            assert_eq!(n2, 17);
            assert_eq!(req[4], 0x03);
            let mut pong = [0u8; 17];
            pong[0..4].copy_from_slice(&MAGIC_HEADER.to_le_bytes());
            pong[4] = 0x04;
            mock.send_to(&pong, src).unwrap();
        });

        let res = query_live_directory("127.0.0.1", port);
        handle.join().unwrap();

        assert_eq!(res.get("online").and_then(|v| v.as_bool()), Some(true));
        assert_eq!(res.get("fallback").and_then(|v| v.as_bool()), Some(true));
    }

    #[test]
    fn test_local_dual_port_fallback_24699_to_7777() {
        assert_eq!(LOCAL_SERVER_PORTS, [24699, 7777]);
        assert!(is_local_probe_port(24699));
        assert!(is_local_probe_port(7777));
        assert!(!is_local_probe_port(12345));

        // Simulate primary port offline (unreachable port 1) and secondary port online
        let mock = UdpSocket::bind("127.0.0.1:0").expect("bind secondary mock local server");
        let fallback_port = mock.local_addr().unwrap().port();
        mock.set_read_timeout(Some(Duration::from_secs(4))).unwrap();

        let handle = std::thread::spawn(move || {
            let mut req = [0u8; 64];
            let (n, src) = mock.recv_from(&mut req).expect("recv fallback port 0x17 query");
            assert_eq!(n, 17);
            assert_eq!(req[4], PKT_LIVE_DIRECTORY_QUERY);
            let payload = serde_json::json!({
                "name": "Yerel Sunucu",
                "version": "v0.3.15",
                "players_online": 1,
                "max_players": 64,
                "game_time_minutes": 720,
                "weather": "clear",
                "speed_limit_kph": 130,
                "players": [
                    { "id": 1, "name": "LocalDriver", "x": -31967.0, "z": 4844.0, "yaw": 0.5, "speed": 90, "ncz": false }
                ],
                "events": []
            });
            let json_bytes = serde_json::to_vec(&payload).unwrap();
            let mut resp = Vec::with_capacity(5 + json_bytes.len());
            resp.extend_from_slice(&MAGIC_HEADER.to_le_bytes());
            resp.push(PKT_LIVE_DIRECTORY_RESPONSE);
            resp.extend_from_slice(&json_bytes);
            mock.send_to(&resp, src).unwrap();
        });

        let res = query_local_live_directory_ports("127.0.0.1", &[1, fallback_port]);
        handle.join().unwrap();

        assert_eq!(res.get("online").and_then(|v| v.as_bool()), Some(true));
        assert_eq!(res.get("host").and_then(|v| v.as_str()), Some("127.0.0.1"));
        assert_eq!(res.get("port").and_then(|v| v.as_u64()), Some(fallback_port as u64));
        assert_eq!(
            res.get("data").and_then(|d| d.get("players_online")).and_then(|v| v.as_u64()),
            Some(1)
        );
    }
}

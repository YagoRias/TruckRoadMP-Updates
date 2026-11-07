use std::net::UdpSocket;
use std::path::Path;
use std::process::Command;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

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
}

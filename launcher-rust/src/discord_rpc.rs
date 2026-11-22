// TruckRoadMP Discord Rich Presence (IPC Pipe) Module
// Connects directly to local Discord client via Windows Named Pipes (\\.\pipe\discord-ipc-0..9)
// Provides live status in launcher and in-game (server name, route, driving state, elapsed time)

use std::fs::{File, OpenOptions};
use std::io::{Read, Write};
use std::sync::atomic::{AtomicBool, Ordering};
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

pub const DEFAULT_DISCORD_CLIENT_ID: &str = "1306352014522814575";

static WORKER_STARTED: AtomicBool = AtomicBool::new(false);
static IS_RPC_CONNECTED: AtomicBool = AtomicBool::new(false);

pub struct DiscordIpc {
    pipe: Option<File>,
    client_id: String,
    pub connected: bool,
}

impl DiscordIpc {
    pub fn new(client_id: &str) -> Self {
        Self {
            pipe: None,
            client_id: client_id.to_string(),
            connected: false,
        }
    }

    pub fn connect(&mut self) -> bool {
        self.disconnect();

        #[cfg(windows)]
        {
            for i in 0..10 {
                let pipe_name = format!(r"\\.\pipe\discord-ipc-{}", i);
                if let Ok(mut file) = OpenOptions::new().read(true).write(true).open(&pipe_name) {
                    // Send Handshake (opcode 0)
                    let payload = serde_json::json!({
                        "v": 1,
                        "client_id": self.client_id
                    })
                    .to_string();

                    if Self::raw_send_packet(&mut file, 0, &payload) {
                        // Read handshake response
                        if let Ok((opcode, _)) = Self::raw_read_packet(&mut file) {
                            if opcode == 1 {
                                self.pipe = Some(file);
                                self.connected = true;
                                IS_RPC_CONNECTED.store(true, Ordering::SeqCst);
                                return true;
                            }
                        }
                    }
                }
            }
        }

        self.disconnect();
        false
    }

    pub fn disconnect(&mut self) {
        self.pipe = None;
        self.connected = false;
        IS_RPC_CONNECTED.store(false, Ordering::SeqCst);
    }

    pub fn send_packet(&mut self, opcode: u32, payload: &str) -> bool {
        let file = match self.pipe.as_mut() {
            Some(f) => f,
            None => return false,
        };

        if !Self::raw_send_packet(file, opcode, payload) {
            self.disconnect();
            return false;
        }
        true
    }

    pub fn read_packet(&mut self) -> Result<(u32, String), std::io::Error> {
        let file = match self.pipe.as_mut() {
            Some(f) => f,
            None => return Err(std::io::Error::new(std::io::ErrorKind::NotConnected, "Pipe closed")),
        };

        Self::raw_read_packet(file)
    }

    fn raw_send_packet(file: &mut File, opcode: u32, payload: &str) -> bool {
        let bytes = payload.as_bytes();
        let len = bytes.len() as u32;

        let mut header = [0u8; 8];
        header[0..4].copy_from_slice(&opcode.to_le_bytes());
        header[4..8].copy_from_slice(&len.to_le_bytes());

        if file.write_all(&header).is_err() {
            return false;
        }
        if file.write_all(bytes).is_err() {
            return false;
        }
        file.flush().is_ok()
    }

    fn raw_read_packet(file: &mut File) -> Result<(u32, String), std::io::Error> {
        let mut header = [0u8; 8];
        file.read_exact(&mut header)?;

        let opcode = u32::from_le_bytes([header[0], header[1], header[2], header[3]]);
        let len = u32::from_le_bytes([header[4], header[5], header[6], header[7]]) as usize;

        if len > 65536 {
            return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, "Packet exceeds maximum allowed size"));
        }

        let mut buf = vec![0u8; len];
        file.read_exact(&mut buf)?;

        let payload = String::from_utf8_lossy(&buf).to_string();
        Ok((opcode, payload))
    }

    pub fn set_activity(&mut self, details: &str, state: &str, start_ts: Option<u64>, is_in_game: bool) -> bool {
        if !self.connected && !self.connect() {
            return false;
        }

        let pid = std::process::id();
        let nonce = format!("{}", SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_millis());

        let mut activity = serde_json::json!({
            "details": details,
            "state": state,
            "assets": {
                "large_image": "truckroad_logo",
                "large_text": "TruckRoadMP Multiplayer v0.3.13",
                "small_image": if is_in_game { "ets2" } else { "garage" },
                "small_text": if is_in_game { "Euro Truck Simulator 2" } else { "TruckRoadMP Launcher" }
            },
            "buttons": [
                {
                    "label": "TruckRoadMP İndir",
                    "url": "https://truckroadmp.com"
                },
                {
                    "label": "Discord Topluluğu",
                    "url": "https://discord.gg/truckroadmp"
                }
            ]
        });

        if let Some(ts) = start_ts {
            if let Some(obj) = activity.as_object_mut() {
                obj.insert("timestamps".to_string(), serde_json::json!({ "start": ts }));
            }
        }

        let frame = serde_json::json!({
            "cmd": "SET_ACTIVITY",
            "args": {
                "pid": pid,
                "activity": activity
            },
            "nonce": nonce
        })
        .to_string();

        if !self.send_packet(1, &frame) {
            return false;
        }

        // Drain acknowledgement non-blockingly or ignore if ready
        let _ = self.read_packet();
        true
    }

    pub fn clear_activity(&mut self) -> bool {
        if !self.connected {
            return true;
        }

        let pid = std::process::id();
        let nonce = format!("{}", SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_millis());

        let frame = serde_json::json!({
            "cmd": "SET_ACTIVITY",
            "args": {
                "pid": pid,
                "activity": null
            },
            "nonce": nonce
        })
        .to_string();

        let ok = self.send_packet(1, &frame);
        let _ = self.read_packet();
        ok
    }
}

pub fn is_discord_connected() -> bool {
    IS_RPC_CONNECTED.load(Ordering::SeqCst)
}

#[allow(dead_code)]
pub fn build_ipc_packet(opcode: u32, payload: &str) -> Vec<u8> {
    let bytes = payload.as_bytes();
    let len = bytes.len() as u32;
    let mut pkt = Vec::with_capacity(8 + bytes.len());
    pkt.extend_from_slice(&opcode.to_le_bytes());
    pkt.extend_from_slice(&len.to_le_bytes());
    pkt.extend_from_slice(bytes);
    pkt
}

#[allow(dead_code)]
pub fn parse_ipc_packet(bytes: &[u8]) -> Result<(u32, String), &'static str> {
    if bytes.len() < 8 {
        return Err("Buffer too small for IPC header");
    }
    let opcode = u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]);
    let len = u32::from_le_bytes([bytes[4], bytes[5], bytes[6], bytes[7]]) as usize;
    if bytes.len() < 8 + len {
        return Err("Payload incomplete");
    }
    let payload = String::from_utf8_lossy(&bytes[8..8 + len]).to_string();
    Ok((opcode, payload))
}

pub fn start_discord_rpc_worker() {
    if WORKER_STARTED.swap(true, Ordering::SeqCst) {
        return; // Already initialized
    }

    thread::spawn(move || {
        let launcher_start_time = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_secs();

        let mut client = DiscordIpc::new(DEFAULT_DISCORD_CLIENT_ID);
        let mut was_in_game = false;
        let mut game_start_time = launcher_start_time;
        let mut last_sent_key: Option<(bool, String, String)> = None;
        let mut last_sent_at = std::time::Instant::now() - Duration::from_secs(120);
        let mut failed_attempts: u32 = 0;

        loop {
            // Back off cleanly when Discord is not running (10s -> 20s -> 30s) to avoid
            // opening 10 named pipes and reading config.json from disk every 4 seconds.
            let sleep_secs = if client.connected {
                10
            } else {
                match failed_attempts {
                    0 => 3,
                    1 => 10,
                    2 => 20,
                    _ => 30,
                }
            };
            thread::sleep(Duration::from_secs(sleep_secs));

            let cfg = crate::config::load_config();
            if !cfg.discord_rpc {
                if client.connected {
                    client.clear_activity();
                    client.disconnect();
                }
                last_sent_key = None;
                failed_attempts = 2;
                continue;
            }

            let in_game = crate::game::IS_GAME_RUNNING.load(Ordering::SeqCst);
            if in_game && !was_in_game {
                game_start_time = SystemTime::now()
                    .duration_since(UNIX_EPOCH)
                    .unwrap_or_default()
                    .as_secs();
            }
            was_in_game = in_game;

            let is_en = cfg.language.to_lowercase().starts_with("en");

            let (details, state, start_ts) = if in_game {
                let d = if is_en {
                    "TruckRoad Europe 1 [60 Hz]".to_string()
                } else {
                    "TruckRoad Europe 1 Sunucusu [60 Hz]".to_string()
                };
                let s = if is_en {
                    "On the Road • Driving".to_string()
                } else {
                    "Yolda • Sürüş Halinde".to_string()
                };
                (d, s, Some(game_start_time))
            } else {
                let d = if is_en {
                    "TruckRoadMP Launcher".to_string()
                } else {
                    "TruckRoadMP Başlatıcı".to_string()
                };
                let s = if is_en {
                    "Ready in Garage • v0.3.13".to_string()
                } else {
                    "Garajda Hazır • v0.3.13".to_string()
                };
                (d, s, Some(launcher_start_time))
            };

            let key = (in_game, details.clone(), state.clone());
            // Skip redundant SET_ACTIVITY IPC writes if nothing changed within the last 60s.
            if client.connected
                && last_sent_key.as_ref() == Some(&key)
                && last_sent_at.elapsed() < Duration::from_secs(60)
            {
                continue;
            }

            let ok = client.set_activity(&details, &state, start_ts, in_game);
            if ok {
                failed_attempts = 0;
                last_sent_key = Some(key);
                last_sent_at = std::time::Instant::now();
            } else {
                failed_attempts = failed_attempts.saturating_add(1);
                last_sent_key = None;
                client.disconnect();
            }
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_ipc_packet_serialization_roundtrip() {
        let payload = r#"{"v":1,"client_id":"1306352014522814575"}"#;
        let bytes = build_ipc_packet(0, payload);

        assert_eq!(bytes.len(), 8 + payload.len());
        let (opcode, parsed) = parse_ipc_packet(&bytes).expect("Should parse");
        assert_eq!(opcode, 0);
        assert_eq!(parsed, payload);
    }

    #[test]
    fn test_activity_json_structure() {
        let details = "Simulation 1 Sunucusu";
        let state = "Yolda • Sürüş Halinde";
        let frame = serde_json::json!({
            "cmd": "SET_ACTIVITY",
            "args": {
                "pid": 1234,
                "activity": {
                    "details": details,
                    "state": state
                }
            }
        });

        assert_eq!(frame["cmd"], "SET_ACTIVITY");
        assert_eq!(frame["args"]["activity"]["details"], details);
        assert_eq!(frame["args"]["activity"]["state"], state);
    }

    #[test]
    fn test_ipc_packet_rejects_truncated() {
        let truncated = vec![0u8, 0u8, 0u8];
        assert!(parse_ipc_packet(&truncated).is_err());
    }
}

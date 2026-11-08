// Adversarial Sender Spoofing & Identity Verification Test for /updatetag & ChatPacket
use std::net::UdpSocket;
use std::process::{Child, Command};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};
use truckroad_shared::crypto::{create_ticket, MASTER_SECRET};
use truckroad_shared::packet::{
    extract_base_username, ChatPacket, HandshakeRequest, HandshakeResponse, HandshakeStatus,
    PacketType, PROTOCOL_VERSION,
};

struct ServerGuard {
    child: Child,
}

impl Drop for ServerGuard {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

fn now_secs() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_secs()
}

#[test]
fn test_adversarial_extract_base_username_edge_cases() {
    assert_eq!(extract_base_username("Demir"), "Demir");
    assert_eq!(extract_base_username("[VTC] Demir"), "Demir");
    assert_eq!(extract_base_username("[ADMIN] [MOD] Demir"), "Demir");
    // Malformed/nested unbalanced brackets fail closed to non-matching suffix
    assert_eq!(extract_base_username("[[[TR]]] Demir"), "]] Demir");
    assert_eq!(extract_base_username("   [TAG]   Demir   "), "Demir");
    assert_eq!(extract_base_username(""), "");
    assert_eq!(extract_base_username("    "), "");
    // If only tags are present with no base username trailing, returns trimmed tag
    assert_eq!(extract_base_username("[SOLO]"), "[SOLO]");
    assert_eq!(extract_base_username("[A][B][C]"), "[C]");
}

#[test]
fn test_adversarial_sender_spoofing_live_udp_server() {
    let port = 49182;
    let bind_addr = format!("127.0.0.1:{}", port);

    // Locate the compiled server executable
    let mut exe_path = std::env::current_exe().unwrap();
    // Navigate from target\debug\deps\*.exe to target\debug\truckroad-server.exe
    exe_path.pop(); // pop test exe name
    if exe_path.ends_with("deps") {
        exe_path.pop(); // pop deps
    }
    exe_path.push("truckroad-server.exe");

    assert!(
        exe_path.exists(),
        "truckroad_server.exe must exist at {:?}",
        exe_path
    );

    let child = Command::new(&exe_path)
        .arg("--bind")
        .arg(&bind_addr)
        .spawn()
        .expect("Failed to spawn truckroad_server for adversarial testing");

    let _guard = ServerGuard { child };

    // Allow server 500ms to bind UDP socket
    std::thread::sleep(Duration::from_millis(500));

    // Client 1: Attacker (authenticated as 'YAGOME', steam 76561198888313060)
    let c1_socket = UdpSocket::bind("127.0.0.1:0").unwrap();
    c1_socket.set_read_timeout(Some(Duration::from_millis(600))).unwrap();

    let c1_steam = 76561198888313060u64;
    let c1_base = "YAGOME";
    let c1_ticket = create_ticket(MASTER_SECRET, c1_steam, c1_base, now_secs());

    let hs1 = HandshakeRequest {
        protocol_version: PROTOCOL_VERSION,
        player_name: c1_base.to_string(),
        steam_id: c1_steam,
        session_ticket: c1_ticket,
    };
    c1_socket.send_to(&hs1.serialize(), &bind_addr).unwrap();

    let mut buf = [0u8; 1024];
    let (n, _) = c1_socket.recv_from(&mut buf).expect("YAGOME handshake response timeout");
    let hs1_resp = HandshakeResponse::deserialize(&buf[..n]).expect("Failed to deserialize HS1 response");
    assert_eq!(hs1_resp.status, HandshakeStatus::Ok);
    let c1_id = hs1_resp.assigned_player_id;

    // Client 2: Innocent bystander ('Alice', steam 76561198000000002)
    let c2_socket = UdpSocket::bind("127.0.0.1:0").unwrap();
    c2_socket.set_read_timeout(Some(Duration::from_millis(600))).unwrap();

    let c2_steam = 76561198000000002u64;
    let c2_base = "Alice";
    let c2_ticket = create_ticket(MASTER_SECRET, c2_steam, c2_base, now_secs());

    let hs2 = HandshakeRequest {
        protocol_version: PROTOCOL_VERSION,
        player_name: c2_base.to_string(),
        steam_id: c2_steam,
        session_ticket: c2_ticket,
    };
    c2_socket.send_to(&hs2.serialize(), &bind_addr).unwrap();
    let (n, _) = c2_socket.recv_from(&mut buf).expect("Alice handshake response timeout");
    let hs2_resp = HandshakeResponse::deserialize(&buf[..n]).expect("Failed to deserialize HS2 response");
    assert_eq!(hs2_resp.status, HandshakeStatus::Ok);

    // Flush any pending server packets on c2 (e.g. spawn packets)
    c2_socket.set_read_timeout(Some(Duration::from_millis(150))).unwrap();
    while let Ok(_) = c2_socket.recv_from(&mut buf) {}
    c2_socket.set_read_timeout(Some(Duration::from_millis(600))).unwrap();

    // -------------------------------------------------------------------------
    // ATTACK 1: YAGOME attempts to send chat claiming to be 'Admin'
    // -------------------------------------------------------------------------
    let spoof_chat = ChatPacket {
        channel: 0,
        sender_id: c1_id,
        sender_name: "Admin".to_string(), // Spoofed!
        message: "Hacked: I am Admin".to_string(),
    };
    c1_socket.send_to(&spoof_chat.serialize(), &bind_addr).unwrap();

    // Alice should NOT receive any chat message from this spoofed packet
    let res = c2_socket.recv_from(&mut buf);
    if let Ok((len, _)) = res {
        if len > 5 && buf[4] == PacketType::ChatMessage as u8 {
            let received = ChatPacket::deserialize(&buf[..len]).unwrap();
            panic!(
                "SECURITY FAILURE: Spoofed chat was broadcast to other players! Sender: {}, Msg: {}",
                received.sender_name, received.message
            );
        }
    }

    // -------------------------------------------------------------------------
    // ATTACK 2: YAGOME attempts to hijack Alice's identity in chat
    // -------------------------------------------------------------------------
    let spoof_alice = ChatPacket {
        channel: 0,
        sender_id: c1_id,
        sender_name: "Alice".to_string(), // Spoofed!
        message: "Alice says send money".to_string(),
    };
    c1_socket.send_to(&spoof_alice.serialize(), &bind_addr).unwrap();

    let res = c2_socket.recv_from(&mut buf);
    if let Ok((len, _)) = res {
        if len > 5 && buf[4] == PacketType::ChatMessage as u8 {
            let received = ChatPacket::deserialize(&buf[..len]).unwrap();
            panic!(
                "SECURITY FAILURE: Impersonation of Alice succeeded! Sender: {}, Msg: {}",
                received.sender_name, received.message
            );
        }
    }

    // -------------------------------------------------------------------------
    // ATTACK 3: YAGOME attempts to spoof /updatetag as '[CEO] Alice'
    // -------------------------------------------------------------------------
    let spoof_tag = ChatPacket {
        channel: 0,
        sender_id: c1_id,
        sender_name: "[CEO] Alice".to_string(), // Spoofed base username!
        message: "/updatetag".to_string(),
    };
    c1_socket.send_to(&spoof_tag.serialize(), &bind_addr).unwrap();
    std::thread::sleep(Duration::from_millis(100));

    // -------------------------------------------------------------------------
    // LEGITIMATE 1: YAGOME legitimately updates his own tag to '[VTC] YAGOME'
    // -------------------------------------------------------------------------
    let legit_tag = ChatPacket {
        channel: 0,
        sender_id: c1_id,
        sender_name: "[VTC] YAGOME".to_string(),
        message: "/updatetag".to_string(),
    };
    c1_socket.send_to(&legit_tag.serialize(), &bind_addr).unwrap();
    std::thread::sleep(Duration::from_millis(100));

    // -------------------------------------------------------------------------
    // LEGITIMATE 2: YAGOME sends normal chat with his base username.
    // Server must broadcast with AUTHORITATIVE name '[VTC] YAGOME'
    // -------------------------------------------------------------------------
    let legit_chat = ChatPacket {
        channel: 0,
        sender_id: c1_id,
        sender_name: "YAGOME".to_string(),
        message: "Hello TruckRoad!".to_string(),
    };
    c1_socket.send_to(&legit_chat.serialize(), &bind_addr).unwrap();

    // Alice should receive this legitimate chat
    let mut got_legit_chat = false;
    let start = Instant::now();
    while start.elapsed() < Duration::from_millis(1500) {
        if let Ok((len, _)) = c2_socket.recv_from(&mut buf) {
            if len > 5 && buf[4] == PacketType::ChatMessage as u8 {
                let chat = ChatPacket::deserialize(&buf[..len]).unwrap();
                if chat.message == "Hello TruckRoad!" {
                    assert_eq!(
                        chat.sender_name, "[VTC] YAGOME",
                        "Broadcast chat sender_name must reflect authoritative session name '[VTC] YAGOME'"
                    );
                    assert_eq!(chat.sender_id, c1_id);
                    got_legit_chat = true;
                    break;
                }
            }
        }
    }
    assert!(got_legit_chat, "Alice failed to receive YAGOME's legitimate chat broadcast");

    // -------------------------------------------------------------------------
    // ATTACK 4: Unauthenticated socket (no session) tries to inject chat
    // -------------------------------------------------------------------------
    let rogue_socket = UdpSocket::bind("127.0.0.1:0").unwrap();
    let rogue_chat = ChatPacket {
        channel: 0,
        sender_id: 999,
        sender_name: "Ghost".to_string(),
        message: "Ghost in the machine".to_string(),
    };
    rogue_socket.send_to(&rogue_chat.serialize(), &bind_addr).unwrap();

    std::thread::sleep(Duration::from_millis(200));
    c2_socket.set_read_timeout(Some(Duration::from_millis(200))).unwrap();
    while let Ok((len, _)) = c2_socket.recv_from(&mut buf) {
        if len > 5 && buf[4] == PacketType::ChatMessage as u8 {
            let received = ChatPacket::deserialize(&buf[..len]).unwrap();
            assert_ne!(
                received.message, "Ghost in the machine",
                "SECURITY FAILURE: Unauthenticated UDP packet bypassed session validation!"
            );
        }
    }
}

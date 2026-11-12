mod anticheat;
mod config;
mod db;
mod rate_limiter;
mod session;
mod spatial;
mod world;
mod zones;

use std::io;
use std::net::{SocketAddr, UdpSocket};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

use config::ServerConfig;
use db::{AccountDatabase, BanDatabase, BanEntry};
use rate_limiter::IpRateLimiter;
use session::SessionManager;
use spatial::SpatialGrid;
use truckroad_shared::{
    AdminAction, AdminCommandPacket, AiTrafficVehicleEntry, ChatPacket, HandshakeRequest, HandshakeResponse,
    HandshakeStatus, PacketType, PingPongPacket, PlayerDespawnPacket, PlayerSpawnPacket, PlayerSyncPacket,
    PlayerTuningPacket, ServerNoticePacket, VehicleCustomizationPacket, VehicleDefinitionPacket, VoicePacket,
    WorldStateQueryPacket, MAGIC_HEADER, PROTOCOL_VERSION, VEHICLE_CUSTOMIZATION_CHUNK_SIZE,
    VEHICLE_CUSTOMIZATION_MAX_CHUNKS, VEHICLE_DEFINITION_CHUNK_SIZE,
};
use world::ServerWorld;

/// İlk girişte hayalet modu süresi (sn).
const SPAWN_GRACE_S: u64 = 15;
/// NCZ / servis çıkışı sonrası hayalet modu süresi (sn).
const ZONE_EXIT_GRACE_S: u64 = 12;
/// Servis ışınlanma yetkisi için iki yetki arası asgari süre (sn) - kötüye kullanım sınırı.
const ZONE_TP_COOLDOWN_S: u64 = 20;
/// Bu mesafeden kısa konum değişimi ışınlanma sayılmaz (m).
const ZONE_TP_MIN_JUMP_M: f64 = 50.0;

fn main() -> io::Result<()> {
    println!("============================================================");
    println!("           TRUCKROAD MULTIPLAYER DEDICATED SERVER           ");
    println!("                       v0.3.6-stable                        ");
    println!("============================================================");

    let config = ServerConfig::from_env_and_args();
    let socket = UdpSocket::bind(&config.bind_address)?;
    socket.set_nonblocking(true)?;

    println!("[INFO] Server listening on UDP: {}", config.bind_address);
    println!("[INFO] Tick rate: {} Hz ({} ms interval)", config.tick_rate_hz, 1000 / config.tick_rate_hz as u64);
    println!("[INFO] Speed limit: {:.0} km/h (Anti-Cheat Server-Authoritative)", config.max_speed_kph);
    println!("[INFO] Max players: {}", config.max_players);
    println!("[INFO] Area-of-Interest (AOI) Radius: {} meters", config.aoi_radius_m);
    println!("[INFO] Server-Authoritative World: AI Traffic + Game Time + Weather/Rain ENABLED");
    println!("------------------------------------------------------------");

    let running = Arc::new(AtomicBool::new(true));
    let r = running.clone();

    ctrlc_handler(move || {
        println!("\n[INFO] Shutdown signal received. Stopping server...");
        r.store(false, Ordering::SeqCst);
    });

    let mut sessions = SessionManager::new();
    let mut spatial_grid = SpatialGrid::new(config.aoi_radius_m as f64);
    let mut anticheat_cfg = anticheat::AntiCheatConfig::default();
    anticheat_cfg.max_speed_kph = config.max_speed_kph;
    let anticheat = anticheat::AntiCheatEngine::new(anticheat_cfg);
    let zones = zones::ZoneRegistry::load("ncz_zones.txt");
    println!("[INFO] NCZ zones loaded: {} (ncz_zones.txt)", zones.len());
    let mut world = ServerWorld::new();
    let mut server_tick_counter: u64 = 0;
    let mut buf = [0u8; 2048];

    // Initialize Persistent Ban & Role Database
    let mut db = BanDatabase::new("bans_and_roles.json");
    if let Err(e) = db.load_or_init() {
        eprintln!("[WARN] Could not load bans_and_roles.json: {}", e);
    }
    println!("[INFO] Persistent Ban & Role Database loaded: {} active bans, {} staff roles", db.bans.len(), db.roles.len());

    // Initialize Persistent Account Database (Driver Anti-Impersonation & Hijack Protection)
    let mut accounts = AccountDatabase::new("accounts.json");
    if let Err(e) = accounts.load_or_init() {
        eprintln!("[WARN] Could not load accounts.json: {}", e);
    }
    println!("[INFO] Persistent Account Database loaded: {} registered drivers", accounts.accounts.len());

    // Initialize fast per-IP UDP rate limiter (180 pkts/s, 5 handshakes/s)
    let mut rate_limiter = IpRateLimiter::new(180, 5);

    let tick_interval = Duration::from_micros(1_000_000 / config.tick_rate_hz as u64);
    let mut last_tick = Instant::now();
    let mut last_prune = Instant::now();
    let mut last_status_write = Instant::now();
    let server_start_time = Instant::now();

    while running.load(Ordering::SeqCst) {
        // 1. Drain incoming UDP packets with per-IP rate limiting
        while let Ok((amt, src_addr)) = socket.recv_from(&mut buf) {
            let is_handshake = amt >= 5 && &buf[0..4] == &MAGIC_HEADER.to_le_bytes() && buf[4] == (PacketType::HandshakeRequest as u8);
            let now = Instant::now();
            if !rate_limiter.check_packet(src_addr.ip(), is_handshake, now) {
                // Rate-limited; drop flood packet
                continue;
            }

            handle_packet(
                &buf[..amt],
                src_addr,
                &socket,
                &mut sessions,
                &config,
                &anticheat,
                &zones,
                &mut db,
                &mut accounts,
                &mut world,
            );
        }

        // 2. High-precision Tick Loop
        let now = Instant::now();
        let elapsed_tick = now.duration_since(last_tick);
        if elapsed_tick >= tick_interval {
            let dt_sec = elapsed_tick.as_secs_f64().clamp(0.001, 0.25);
            last_tick = now;
            server_tick_counter = server_tick_counter.wrapping_add(1);

            // Rebuild spatial grid for active players & collect syncs for AI traffic simulation
            spatial_grid.clear();
            let mut active_syncs = Vec::with_capacity(sessions.active_count());
            for player in sessions.iter() {
                if let Some(sync) = &player.last_sync {
                    spatial_grid.insert(player.id, sync.pos_x, sync.pos_z);
                    active_syncs.push(*sync);
                }
            }

            // Step server-authoritative Game Time, Weather/Rain, and AI Traffic
            world.step(dt_sec, &active_syncs, now);

            let broadcast_world_state = server_tick_counter % 30 == 0; // 2 Hz (every 500ms at 60Hz)
            let broadcast_ai_traffic = server_tick_counter % 3 == 0;   // 20 Hz (every 50ms at 60Hz)
            let world_pkt_bytes = if broadcast_world_state {
                Some(world.build_world_state_packet().to_bytes())
            } else {
                None
            };

            // Distribute AOI updates to each player
            let active_ids: Vec<u32> = sessions.iter().map(|p| p.id).collect();
            for &player_id in &active_ids {
                let (player_addr, sync_opt, local_spawned_at, prev_aoi, local_in_zone_flag, local_ghost_until) = match sessions.get_by_id(player_id) {
                    Some(p) => (p.addr, p.last_sync, p.spawned_at, p.aoi_known_players.clone(), p.in_zone, p.ghost_until),
                    None => continue,
                };

                if let Some(ref wb) = world_pkt_bytes {
                    let _ = socket.send_to(wb, player_addr);
                }

                let mut current_aoi = std::collections::HashSet::new();

                if let Some(local_sync) = sync_opt {
                    if broadcast_ai_traffic {
                        let ai_pkt = world.build_ai_traffic_packet_for_player(
                            local_sync.pos_x,
                            local_sync.pos_y,
                            local_sync.pos_z,
                            config.aoi_radius_m,
                        );
                        let ai_bytes = ai_pkt.to_bytes();
                        let send_len = 10 + (ai_pkt.count as usize) * AiTrafficVehicleEntry::SIZE;
                        let _ = socket.send_to(&ai_bytes[..send_len], player_addr);
                    }

                    let nearby_ids = spatial_grid.query_nearby(
                        local_sync.pos_x,
                        local_sync.pos_z,
                        config.aoi_radius_m,
                    );

                    let max_aoi_sq = (config.aoi_radius_m as f64) * (config.aoi_radius_m as f64);

                    for other_id in nearby_ids {
                        if other_id == player_id {
                            continue;
                        }
                        if let Some(other_player) = sessions.get_by_id(other_id) {
                            if let Some(mut other_sync) = other_player.last_sync {
                                // Sunucu Yetkili NCZ ve Hayalet Koruması (Server-Authoritative NCZ)
                                let dx = local_sync.pos_x - other_sync.pos_x;
                                let dy = local_sync.pos_y - other_sync.pos_y;
                                let dz = local_sync.pos_z - other_sync.pos_z;
                                let horiz_dist_sq = dx * dx + dz * dz;
                                let dist_sq = horiz_dist_sq + dy * dy;

                                // Strict 500m AOI Isolation: Never broadcast vehicle sync outside aoi_radius_m in 3D Euclidean space
                                if dist_sq > max_aoi_sq {
                                    continue;
                                }

                                current_aoi.insert(other_id);

                                let local_spawn_age_s = now.duration_since(local_spawned_at).as_secs();
                                let other_spawn_age_s = now.duration_since(other_player.spawned_at).as_secs();

                                // 1) Standart Doğma Koruması: ilk SPAWN_GRACE_S saniye hayalet modu
                                let spawn_active = local_spawn_age_s < SPAWN_GRACE_S || other_spawn_age_s < SPAWN_GRACE_S;

                                // 1b) NCZ (servis / yükleme sahası) ve çıkış sonrası geçici hayalet:
                                // Çiftten biri bölgedeyse veya bölgeden yeni çıktıysa iki araç birbirinin
                                // içinden geçer (aynı tamir yuvasında üst üste doğma = fizik patlaması engeli).
                                let local_in_zone = local_in_zone_flag;
                                let other_in_zone = other_player.in_zone;
                                let zone_grace_active = local_ghost_until.map_or(false, |t| now < t)
                                    || other_player.ghost_until.map_or(false, |t| now < t);
                                let ncz_active = local_in_zone || other_in_zone || zone_grace_active;

                                // 2) Anti-Fuse / Çarpışma Tuzağı Koruması:
                                // Sadece doğma sürecindeki bir oyuncu başka bir aracın tam merkezinde
                                // (koordinat çakışması < 5 cm / 0.05 metre) doğmuşsa devreye girer.
                                // 5 santimetrenin üzerindeki tüm mesafelerde (10 cm, tampon tampona duruş,
                                // yan yana şeritler) çarpışma %100 açıktır ve asla hayalet modu devreye girmez!
                                let is_cabin_fused = horiz_dist_sq < (0.05 * 0.05) && dy.abs() < 2.0;
                                let anti_fuse_active = is_cabin_fused && (local_spawn_age_s < 45 || other_spawn_age_s < 45);

                                if spawn_active || anti_fuse_active || ncz_active {
                                    other_sync.flags |= truckroad_shared::FLAG_GHOST_MODE;
                                    if ncz_active {
                                        other_sync.flags |= truckroad_shared::FLAG_IN_NCZ;
                                    }
                                } else {
                                    other_sync.flags &= !(truckroad_shared::FLAG_GHOST_MODE | truckroad_shared::FLAG_IN_NCZ);
                                }

                                let bytes = other_sync.to_bytes();
                                let _ = socket.send_to(&bytes, player_addr);

                                // Send authoritative PlayerSpawnPacket ONLY when newly visible in AOI or once every 300 server ticks (5s)
                                let is_newly_visible = !prev_aoi.contains(&other_id);
                                if is_newly_visible || server_tick_counter % 300 == 0 {
                                    let mut name_buf = [0u8; 32];
                                    let n_bytes = other_player.name.as_bytes();
                                    let n_len = n_bytes.len().min(31);
                                    name_buf[..n_len].copy_from_slice(&n_bytes[..n_len]);

                                    let mut model_buf = [0u8; 32];
                                    let m_len = other_sync.truck_model_id.len().min(31);
                                    model_buf[..m_len].copy_from_slice(&other_sync.truck_model_id[..m_len]);

                                    let spawn_pkt = PlayerSpawnPacket {
                                        magic: MAGIC_HEADER,
                                        packet_type: PacketType::PlayerSpawn as u8,
                                        player_id: other_player.id,
                                        steam_id: other_player.steam_id,
                                        player_name: name_buf,
                                        truck_model: model_buf,
                                        trailer_model: [0u8; 32],
                                        initial_pos_x: other_sync.pos_x,
                                        initial_pos_y: other_sync.pos_y,
                                        initial_pos_z: other_sync.pos_z,
                                        initial_heading: other_sync.heading,
                                    };
                                    let _ = socket.send_to(&spawn_pkt.to_bytes(), player_addr);

                                    // A newly visible player also receives the cached
                                    // vehicle configuration, so the truck and the trailer
                                    // show up in their original shape right away.
                                    if is_newly_visible {
                                        if let Some(blob) = other_player.customization.as_ref() {
                                            let chunks = build_customization_chunks(
                                                blob,
                                                other_player.id,
                                                other_player.customization_hash,
                                            );
                                            for chunk in chunks {
                                                let _ = socket.send_to(&chunk, player_addr);
                                            }
                                        }
                                        // The complete vehicle definition (the .sii the game
                                        // exports) is sent as well so the receiver can recreate
                                        // the vehicle in its original shape.
                                        if let Some(def) = other_player.definition_truck.as_ref() {
                                            for chunk in build_definition_chunks(
                                                def,
                                                other_player.id,
                                                truckroad_shared::VEHICLE_DEFINITION_STREAM_TRUCK,
                                            ) {
                                                let _ = socket.send_to(&chunk, player_addr);
                                            }
                                        }
                                        if let Some(def) = other_player.definition_trailer.as_ref() {
                                            for chunk in build_definition_chunks(
                                                def,
                                                other_player.id,
                                                truckroad_shared::VEHICLE_DEFINITION_STREAM_TRAILER,
                                            ) {
                                                let _ = socket.send_to(&chunk, player_addr);
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Send PlayerDespawnPacket for any player that left this player's 500m AOI bubble
                // (Dual transmission for zero-lag redundancy over lossy UDP networks)
                for &old_id in &prev_aoi {
                    if !current_aoi.contains(&old_id) {
                        let despawn_pkt = PlayerDespawnPacket {
                            magic: MAGIC_HEADER,
                            packet_type: PacketType::PlayerDespawn as u8,
                            player_id: old_id,
                        };
                        let despawn_bytes = despawn_pkt.to_bytes();
                        let _ = socket.send_to(&despawn_bytes, player_addr);
                        let _ = socket.send_to(&despawn_bytes, player_addr);
                    }
                }

                // Save updated AOI set for next tick comparison
                if let Some(p) = sessions.get_by_id_mut(player_id) {
                    p.aoi_known_players = current_aoi;
                }
            }

            // Timeout prune every 3 seconds
            if now.duration_since(last_prune).as_secs() >= 3 {
                last_prune = now;
                let timed_out = sessions.prune_timeouts(config.timeout_seconds);
                for player in timed_out {
                    anticheat.remove_player(player.id);
                    println!("[TIMEOUT] Player '{}' (ID: {}) timed out from {}", player.name, player.id, player.addr);
                    broadcast_despawn(&socket, &sessions, player.id);
                }

                // Prune expired bans
                let now_unix = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map(|d| d.as_secs())
                    .unwrap_or(0);
                db.prune_expired(now_unix);
            }

            // Periodic Status JSON dump every 2 seconds for Discord bot, Launcher & external monitors
            if now.duration_since(last_status_write).as_secs() >= 2 {
                last_status_write = now;
                write_server_status_json(&config, &sessions, &accounts, &db, server_start_time.elapsed().as_secs());
            }
        }

        // Avoid pegging CPU when idle
        std::thread::sleep(Duration::from_millis(1));
    }

    println!("[INFO] TruckRoad Server safely stopped.");
    Ok(())
}

/// Splits a cached vehicle configuration into UDP sized protocol chunks.
fn build_customization_chunks(blob: &[u8], player_id: u32, hash: u32) -> Vec<Vec<u8>> {
    let mut out: Vec<Vec<u8>> = Vec::new();
    if blob.is_empty() {
        return out;
    }
    let chunk_count = ((blob.len() + VEHICLE_CUSTOMIZATION_CHUNK_SIZE - 1) / VEHICLE_CUSTOMIZATION_CHUNK_SIZE)
        .max(1)
        .min(VEHICLE_CUSTOMIZATION_MAX_CHUNKS);

    for i in 0..chunk_count {
        let offset = i * VEHICLE_CUSTOMIZATION_CHUNK_SIZE;
        let len = blob.len().saturating_sub(offset).min(VEHICLE_CUSTOMIZATION_CHUNK_SIZE);
        let mut pkt = VehicleCustomizationPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::VehicleCustomization as u8,
            chunk_index: i as u8,
            chunk_count: chunk_count as u8,
            payload_len: len as u16,
            player_id,
            config_hash: hash,
            payload: [0u8; VEHICLE_CUSTOMIZATION_CHUNK_SIZE],
        };
        pkt.payload[..len].copy_from_slice(&blob[offset..offset + len]);
        out.push(pkt.to_bytes().to_vec());
    }
    out
}

/// Splits a cached vehicle definition into UDP sized protocol chunks.
fn build_definition_chunks(blob: &[u8], player_id: u32, stream_id: u8) -> Vec<Vec<u8>> {
    let mut out: Vec<Vec<u8>> = Vec::new();
    if blob.is_empty() {
        return out;
    }
    let chunk_count = ((blob.len() + VEHICLE_DEFINITION_CHUNK_SIZE - 1) / VEHICLE_DEFINITION_CHUNK_SIZE)
        .max(1)
        .min(truckroad_shared::VEHICLE_DEFINITION_MAX_CHUNKS);

    for i in 0..chunk_count {
        let offset = i * VEHICLE_DEFINITION_CHUNK_SIZE;
        let len = blob.len().saturating_sub(offset).min(VEHICLE_DEFINITION_CHUNK_SIZE);
        let mut pkt = VehicleDefinitionPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::VehicleDefinition as u8,
            stream_id,
            chunk_index: i as u8,
            chunk_count: chunk_count as u8,
            payload_len: len as u16,
            player_id,
            payload: [0u8; VEHICLE_DEFINITION_CHUNK_SIZE],
        };
        pkt.payload[..len].copy_from_slice(&blob[offset..offset + len]);
        out.push(pkt.to_bytes().to_vec());
    }
    out
}

/// Builds a kick/ban notice for the client side notification panel.
fn build_server_notice(notice_type: u8, reason: &str, duration_seconds: u32) -> ServerNoticePacket {
    let mut pkt = ServerNoticePacket {
        magic: MAGIC_HEADER,
        packet_type: PacketType::ServerNotice as u8,
        notice_type,
        reason_len: 0,
        duration_seconds,
        reason: [0u8; 128],
    };
    let bytes = reason.as_bytes();
    let len = bytes.len().min(127);
    pkt.reason[..len].copy_from_slice(&bytes[..len]);
    pkt.reason_len = len as u16;
    pkt
}

fn handle_packet(
    data: &[u8],
    src_addr: SocketAddr,
    socket: &UdpSocket,
    sessions: &mut SessionManager,
    config: &ServerConfig,
    anticheat: &anticheat::AntiCheatEngine,
    zones: &zones::ZoneRegistry,
    db: &mut BanDatabase,
    accounts: &mut AccountDatabase,
    world: &mut ServerWorld,
) {
    if data.len() < 5 {
        return;
    }

    let magic = u32::from_le_bytes(match data[0..4].try_into() {
        Ok(b) => b,
        Err(_) => return,
    });
    if magic != MAGIC_HEADER {
        return;
    }

    let packet_type = PacketType::from(data[4]);

    match packet_type {
        PacketType::HandshakeRequest => {
            if let Some(req) = HandshakeRequest::deserialize(data) {
                println!(
                    "[CONNECT] Connection request from '{}' (SteamID: {}, Protocol: {}) from {}",
                    req.player_name, req.steam_id, req.protocol_version, src_addr
                );

                let now_unix = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map(|d| d.as_secs())
                    .unwrap_or(0);

                let is_banned = db.is_banned(req.steam_id, now_unix).is_some();

                let mut status = if req.protocol_version != PROTOCOL_VERSION {
                    println!(
                        "[REJECT OUTDATED] Player '{}' rejected with VersionMismatch (Client: {}, Server: {})",
                        req.player_name, req.protocol_version, PROTOCOL_VERSION
                    );
                    HandshakeStatus::VersionMismatch
                } else if is_banned {
                    println!(
                        "[REJECT BANNED] Connection rejected for active ban on SteamID {}: '{}'",
                        req.steam_id, req.player_name
                    );
                    HandshakeStatus::Banned
                } else if sessions.active_count() >= config.max_players {
                    println!("[REJECT FULL] Server is full ({}/{}). Rejected '{}'", sessions.active_count(), config.max_players, req.player_name);
                    HandshakeStatus::ServerFull
                } else if req.player_name.trim().len() < 3 || req.player_name.trim().len() > 31 {
                    println!("[REJECT NAME] Invalid player name length: '{}'", req.player_name);
                    HandshakeStatus::InvalidName
                } else {
                    HandshakeStatus::Ok
                };

                let base_player_name = truckroad_shared::packet::extract_base_username(&req.player_name).to_string();

                // Ultra-Secure Cryptographic Ticket & Anti-Impersonation Protection
                if status == HandshakeStatus::Ok {
                    if !req.session_ticket.is_empty() {
                        let effective_secret = truckroad_shared::crypto::get_effective_master_secret();
                        let ticket_res = truckroad_shared::crypto::verify_ticket(
                            &effective_secret,
                            &req.session_ticket,
                            req.steam_id,
                            &base_player_name,
                            300,
                        ).or_else(|_| {
                            truckroad_shared::crypto::verify_ticket(
                                &effective_secret,
                                &req.session_ticket,
                                req.steam_id,
                                &req.player_name,
                                300,
                            )
                        });

                        if let Err(ticket_err) = ticket_res {
                            println!("[REJECT TICKET] Cryptographic ticket rejected for '{}' (SteamID: {}): {}", req.player_name, req.steam_id, ticket_err);
                            status = HandshakeStatus::InvalidTicket;
                        } else {
                            println!("[AUTH-OK] Valid cryptographic ticket verified for '{}' (SteamID: {})", req.player_name, req.steam_id);
                        }
                    } else if !src_addr.ip().is_loopback() {
                        println!("[REJECT NO-TICKET] Remote connection without cryptographic ticket rejected from {}: '{}' (SteamID: {})", src_addr, req.player_name, req.steam_id);
                        status = HandshakeStatus::InvalidTicket;
                    }

                    if status == HandshakeStatus::Ok {
                        if let Err(hijack_err) = accounts.register_or_update(req.steam_id, &req.player_name, "", "", now_unix) {
                            println!("[REJECT HIJACK] {}", hijack_err);
                            status = HandshakeStatus::AccountHijackBlocked;
                        }
                    }
                }

                let assigned_id = if status == HandshakeStatus::Ok {
                    sessions.register(src_addr, req.player_name.clone(), base_player_name, req.steam_id)
                } else {
                    0
                };

                let resp = HandshakeResponse {
                    status,
                    assigned_player_id: assigned_id,
                    tick_rate: config.tick_rate_hz,
                    aoi_radius_m: config.aoi_radius_m as u16,
                    server_name: config.server_name.clone(),
                };

                let _ = socket.send_to(&resp.serialize(), src_addr);
                if status == HandshakeStatus::Ok {
                    anticheat.register_player(assigned_id, false);
                    // Immediately send authoritative WorldStateSyncPacket upon join
                    let ws_bytes = world.build_world_state_packet().to_bytes();
                    let _ = socket.send_to(&ws_bytes, src_addr);
                    println!("[JOIN] Player '{}' joined! (Assigned ID: {}) Active: {}", req.player_name, assigned_id, sessions.active_count());
                }
            }
        }

        PacketType::PlayerSync => {
            if let Some(mut sync) = PlayerSyncPacket::from_bytes(data) {
                if let Some(player_id) = sessions.get_id_by_addr(&src_addr) {
                    sync.player_id = player_id; // Guarantee authoritative ID
                    let now = Instant::now();
                    if let Some(player) = sessions.get_by_id_mut(player_id) {
                        player.last_seen = now;
                    }

                    // NCZ geçiş tespiti (doğrulamadan ÖNCE): F7 + Enter ile servise ışınlanma
                    // yalnızca kayıtlı `service` bölgesine meşrudur ve cooldown ile sınırlıdır.
                    let new_zone = zones.find(sync.pos_x, sync.pos_z);
                    let mut authorized_tp = false;
                    if let (Some(zn), Some(player)) = (new_zone, sessions.get_by_id(player_id)) {
                        if !player.in_zone && zn.kind.allows_teleport() {
                            let cooled = player
                                .last_zone_tp
                                .map_or(true, |t| now.duration_since(t).as_secs() >= ZONE_TP_COOLDOWN_S);
                            let jump = player.last_sync.map_or(0.0, |o| {
                                let (dx, dz) = (sync.pos_x - o.pos_x, sync.pos_z - o.pos_z);
                                (dx * dx + dz * dz).sqrt()
                            });
                            if cooled && jump > ZONE_TP_MIN_JUMP_M {
                                anticheat.authorize_teleport(player_id);
                                authorized_tp = true;
                                println!("[NCZ] Player ID {} servis ışınlanması yetkilendirildi -> '{}' ({:.0} m)", player_id, zn.name, jump);
                            }
                        }
                    }

                    let (action, violation) = anticheat.validate_verbose(player_id, &sync, now);
                    match action {
                        anticheat::Action::Accept => {
                            if let Some(player) = sessions.get_by_id_mut(player_id) {
                                // Bölge durumu yalnızca DOĞRULANMIŞ paketle güncellenir.
                                let is_in = new_zone.is_some();
                                if authorized_tp {
                                    player.last_zone_tp = Some(now);
                                }
                                if player.in_zone && !is_in {
                                    player.ghost_until = Some(now + Duration::from_secs(ZONE_EXIT_GRACE_S));
                                    println!("[NCZ] Player ID {} bölgeden çıktı: {} sn hayalet modu", player_id, ZONE_EXIT_GRACE_S);
                                }
                                player.in_zone = is_in;

                                player.last_seen = now;
                                let old_sync = player.last_sync;
                                player.last_sync = Some(sync);

                                let should_log = now.duration_since(player.last_telemetry_log) >= Duration::from_millis(500)
                                    && (match old_sync {
                                        Some(o) => (o.pos_x - sync.pos_x).abs() > 0.05 
                                            || (o.pos_z - sync.pos_z).abs() > 0.05 
                                            || (o.speed_kph - sync.speed_kph).abs() > 0.5
                                            || sync.speed_kph > 0.5,
                                        None => true,
                                    });

                                if should_log {
                                    player.last_telemetry_log = now;
                                    let px = sync.pos_x;
                                    let py = sync.pos_y;
                                    let pz = sync.pos_z;
                                    let spd = sync.speed_kph;
                                    let str_ang = sync.steer_angle;
                                    let hdg = sync.heading;
                                    let flg = sync.flags;
                                    println!(
                                        "[TELEMETRY {}Hz] #{} '{}' -> X: {:.2}, Y: {:.2}, Z: {:.2} | Hız: {:.1} km/h | Direksiyon: {:.2} | Yaw: {:.1}° | Far/Bayrak: 0x{:04X}",
                                        config.tick_rate_hz, player.id, player.name, px, py, pz, spd, str_ang, hdg, flg
                                    );
                                }
                            }
                        }
                        anticheat::Action::Drop => {
                            if let Some(v) = violation {
                                println!("[ANTICHEAT] Dropped packet from Player ID {} ({})", player_id, v);
                            }
                        }
                        anticheat::Action::Rollback(valid_pkt) => {
                            if let Some(v) = violation {
                                println!("[ANTICHEAT ROLLBACK] Player ID {} ({}) snapped back", player_id, v);
                            } else {
                                println!("[GLITCH RESCUE] Player ID {} rescued from physics bug (void/catapult) to safe road (0 strikes)", player_id);
                            }
                            let _ = socket.send_to(&valid_pkt.to_bytes(), src_addr);
                        }
                        anticheat::Action::Kick(v) => {
                            println!("[ANTICHEAT KICK] Player ID {} kicked: {}", player_id, v);
                            anticheat.remove_player(player_id);
                            sessions.remove(player_id);
                            broadcast_despawn(socket, sessions, player_id);
                        }
                    }
                }
            }
        }

        PacketType::Ping => {
            if let Some(ping) = PingPongPacket::from_bytes(data, PacketType::Ping) {
                if let Some(player_id) = sessions.get_id_by_addr(&src_addr) {
                    if let Some(player) = sessions.get_by_id_mut(player_id) {
                        player.last_seen = Instant::now();
                    }
                }
                let pong = PingPongPacket {
                    magic: MAGIC_HEADER,
                    packet_type: PacketType::Pong as u8,
                    sequence: ping.sequence,
                    timestamp_ms: ping.timestamp_ms,
                };
                let _ = socket.send_to(&pong.to_bytes(), src_addr);
            }
        }

        PacketType::WorldStateQuery => {
            // Authoritative world state request (works for clients that are not joined yet).
            // Answer with the current WorldStateSyncPacket bytes (unchanged layout).
            if WorldStateQueryPacket::from_bytes(data).is_some() {
                let ws_bytes = world.build_world_state_packet().to_bytes();
                let _ = socket.send_to(&ws_bytes, src_addr);
            }
        }

        PacketType::ChatMessage => {
            if let Some(chat) = ChatPacket::deserialize(data) {
                if let Some(sender_id) = sessions.get_id_by_addr(&src_addr) {
                    let sender_session = match sessions.get_by_id(sender_id) {
                        Some(p) => p.clone(),
                        None => return,
                    };

                    let raw_sender = chat.sender_name.trim();
                    let candidate_base = truckroad_shared::packet::extract_base_username(raw_sender);

                    // Strictly enforce that sender_name matches the session's authenticated base_username
                    if !candidate_base.eq_ignore_ascii_case(&sender_session.base_username) {
                        println!(
                            "[SECURITY REJECT] Player ID {} ('{}') sender_name spoof rejected: '{}'",
                            sender_id, sender_session.base_username, raw_sender
                        );
                        return;
                    }

                    let msg_trim = chat.message.trim();

                    if msg_trim == "/updatetag" {
                        if !raw_sender.is_empty() && raw_sender.len() <= 31 {
                            sessions.update_name(sender_id, raw_sender.to_string());
                            println!(
                                "[TAG-UPDATE] Player ID {} ('{}') updated nametag to '{}'",
                                sender_id, sender_session.base_username, raw_sender
                            );
                        }
                        // Silent tag synchronization packet: name updated in session, no broadcast needed
                        return;
                    }

                    // Authoritative sender name and credentials from session
                    let sender_name = sender_session.name;
                    let sender_steam = sender_session.steam_id;

                    println!("[CHAT] <{}> (ID: {}): {}", sender_name, sender_id, chat.message);

                    // Server-side environment commands (/weather, /time, /traffic)
                    let msg_trim = chat.message.trim();
                    if msg_trim.starts_with("/weather ") || msg_trim.starts_with("/hava ") {
                        let arg = msg_trim.split_whitespace().nth(1).unwrap_or("").to_lowercase();
                        let wid = match arg.as_str() {
                            "0" | "clear" | "acik" | "gunesli" => Some((0u8, "Açık / Güneşli")),
                            "1" | "cloudy" | "bulutlu" => Some((1u8, "Bulutlu")),
                            "2" | "rain" | "yagmur" | "yagmurlu" => Some((2u8, "Yağmurlu")),
                            "3" | "storm" | "firtina" => Some((3u8, "Sağanak Fırtına")),
                            _ => None,
                        };
                        if let Some((w, label)) = wid {
                            if db.is_admin(sender_steam) || sessions.active_count() <= 4 {
                                world.set_weather(w);
                                let ws_bytes = world.build_world_state_packet().to_bytes();
                                for p in sessions.iter() {
                                    let _ = socket.send_to(&ws_bytes, p.addr);
                                }
                                broadcast_system_chat(socket, sessions, &format!("[Sunucu Hava Durumu] '{}' tarafından {} olarak değiştirildi.", sender_name, label));
                                return;
                            }
                        }
                    } else if msg_trim.starts_with("/time ") || msg_trim.starts_with("/saat ") {
                        if let Some(arg) = msg_trim.split_whitespace().nth(1) {
                            let mins_opt = if let Some((h_str, m_str)) = arg.split_once(':') {
                                match (h_str.parse::<u32>(), m_str.parse::<u32>()) {
                                    (Ok(h), Ok(m)) if h < 24 && m < 60 => Some(h * 60 + m),
                                    _ => None,
                                }
                            } else if let Ok(h) = arg.parse::<u32>() {
                                if h < 24 { Some(h * 60) } else if h < 1440 { Some(h) } else { None }
                            } else {
                                None
                            };
                            if let Some(mins) = mins_opt {
                                if db.is_admin(sender_steam) || sessions.active_count() <= 4 {
                                    world.set_time_minutes(mins);
                                    let ws_bytes = world.build_world_state_packet().to_bytes();
                                    for p in sessions.iter() {
                                        let _ = socket.send_to(&ws_bytes, p.addr);
                                    }
                                    broadcast_system_chat(socket, sessions, &format!("[Sunucu Saati] '{}' tarafından {:02}:{:02} olarak ayarlandı.", sender_name, mins / 60, mins % 60));
                                    return;
                                }
                            }
                        }
                    } else if msg_trim.starts_with("/traffic ") || msg_trim.starts_with("/trafik ") {
                        if let Some(arg) = msg_trim.split_whitespace().nth(1) {
                            if db.is_admin(sender_steam) || sessions.active_count() <= 4 {
                                let enable = matches!(arg.to_lowercase().as_str(), "1" | "on" | "ac" | "aktif" | "true");
                                world.ai_traffic_enabled = enable;
                                let ws_bytes = world.build_world_state_packet().to_bytes();
                                for p in sessions.iter() {
                                    let _ = socket.send_to(&ws_bytes, p.addr);
                                }
                                broadcast_system_chat(socket, sessions, &format!("[Sunucu AI Trafik] '{}' tarafından {} edildi.", sender_name, if enable { "AKTİF" } else { "DEVRE DIŞI" }));
                                return;
                            }
                        }
                    }

                    // Rebroadcast to players
                    let broadcast_chat = ChatPacket {
                        channel: chat.channel,
                        sender_id,
                        sender_name,
                        message: chat.message,
                    };
                    let bytes = broadcast_chat.serialize();

                    if chat.channel == 0 {
                        // Global chat - send to all
                        for player in sessions.iter() {
                            let _ = socket.send_to(&bytes, player.addr);
                        }
                    } else {
                        // Proximity chat (within 500m - Kanal 19)
                        if let Some(sender) = sessions.get_by_id(sender_id) {
                            // Always deliver to sender so their chat UI echoes their message
                            let _ = socket.send_to(&bytes, sender.addr);

                            if let Some(sender_sync) = sender.last_sync {
                                let max_chat_sq = (config.aoi_radius_m as f64) * (config.aoi_radius_m as f64);
                                for target in sessions.iter() {
                                    if target.id == sender_id {
                                        continue;
                                    }
                                    if let Some(target_sync) = target.last_sync {
                                        let dx = sender_sync.pos_x - target_sync.pos_x;
                                        let dy = sender_sync.pos_y - target_sync.pos_y;
                                        let dz = sender_sync.pos_z - target_sync.pos_z;
                                        let dist_sq = dx * dx + dy * dy + dz * dz;
                                        if dist_sq <= max_chat_sq {
                                            let _ = socket.send_to(&bytes, target.addr);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        PacketType::VoiceData => {
            if let Some(voice) = VoicePacket::from_bytes(data) {
                if voice.data_len > 0 {
                    if let Some(sender_id) = sessions.get_id_by_addr(&src_addr) {
                        if let Some(sender) = sessions.get_by_id(sender_id) {
                            if let Some(sender_sync) = sender.last_sync {
                                let mut relayed = voice;
                                relayed.sender_id = sender_id; // Server-authoritative speaker ID
                                let bytes = relayed.to_bytes();
                                let send_len = (15 + (relayed.data_len as usize).min(960)).min(VoicePacket::SIZE);
                                let send_slice = &bytes[..send_len];

                                // Relay voice packet exclusively to active drivers within 500 meters
                                let max_voice_sq = (config.aoi_radius_m as f64) * (config.aoi_radius_m as f64);
                                for target in sessions.iter() {
                                    if target.id == sender_id {
                                        continue;
                                    }
                                    if let Some(target_sync) = target.last_sync {
                                        let dx = sender_sync.pos_x - target_sync.pos_x;
                                        let dy = sender_sync.pos_y - target_sync.pos_y;
                                        let dz = sender_sync.pos_z - target_sync.pos_z;
                                        let dist_sq = dx * dx + dy * dy + dz * dz;
                                        if dist_sq <= max_voice_sq {
                                            let _ = socket.send_to(send_slice, target.addr);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        PacketType::Disconnect => {
            if let Some(player_id) = sessions.get_id_by_addr(&src_addr) {
                anticheat.remove_player(player_id);
                if let Some(p) = sessions.remove(player_id) {
                    println!("[DISCONNECT] Player '{}' (ID: {}) disconnected gracefully.", p.name, p.id);
                    broadcast_despawn(socket, sessions, player_id);
                }
            }
        }

        PacketType::AdminCommand => {
            if let Some(cmd) = AdminCommandPacket::from_bytes(data) {
                let admin_steam_id = cmd.admin_steam_id;
                let target_steam_id = cmd.target_steam_id;
                let target_player_id = cmd.target_player_id;
                let action_type = cmd.action_type;
                let duration_seconds = cmd.duration_seconds;

                let sender_info = if let Some(sender_id) = sessions.get_id_by_addr(&src_addr) {
                    sessions.get_by_id(sender_id).map(|s| (s.id, s.name.clone(), s.steam_id))
                } else {
                    None
                };

                if let Some((_sid, sender_name, sender_steam_id)) = sender_info {
                    if sender_steam_id == admin_steam_id && db.is_admin(admin_steam_id) {
                        let action = AdminAction::from(action_type);
                        let reason = cmd.reason_str();
                        let target_id = if target_player_id != 0 {
                            Some(target_player_id)
                        } else {
                            sessions.iter().find(|p| p.steam_id == target_steam_id).map(|p| p.id)
                        };

                        println!(
                            "[ADMIN COMMAND] Admin '{}' (SteamID: {}) issued {:?} on target SteamID: {}, ID: {:?}, Reason: '{}'",
                            sender_name, admin_steam_id, action, target_steam_id, target_id, reason
                        );

                        match action {
                            AdminAction::Kick => {
                                if let Some(tid) = target_id {
                                    if let Some(target) = sessions.remove(tid) {
                                        anticheat.remove_player(tid);
                                        // Inform the client before the session disappears so the
                                        // kick panel can show the reason.
                                        let notice = build_server_notice(1, &reason, 0);
                                        let _ = socket.send_to(&notice.to_bytes(), target.addr);
                                        println!("[ADMIN KICK] Admin '{}' kicked '{}' (ID: {}). Reason: {}", sender_name, target.name, tid, reason);
                                        broadcast_system_chat(socket, sessions, &format!("[Admin] '{}' sunucudan atıldı (Kick: {})", target.name, reason));
                                        broadcast_despawn(socket, sessions, tid);
                                    }
                                }
                            }
                            AdminAction::Ban => {
                                let now_unix = std::time::SystemTime::now()
                                    .duration_since(std::time::UNIX_EPOCH)
                                    .map(|d| d.as_secs())
                                    .unwrap_or(0);
                                let expires_at = if duration_seconds > 0 {
                                    now_unix + (duration_seconds as u64)
                                } else {
                                    0
                                };

                                let mut target_name = format!("SteamID: {}", target_steam_id);
                                if let Some(tid) = target_id {
                                    if let Some(target) = sessions.remove(tid) {
                                        target_name = target.name;
                                        anticheat.remove_player(tid);
                                        // The banned client receives the reason and the duration.
                                        let notice = build_server_notice(2, &reason, duration_seconds);
                                        let _ = socket.send_to(&notice.to_bytes(), target.addr);
                                        broadcast_despawn(socket, sessions, tid);
                                    }
                                }

                                let ban_entry = BanEntry {
                                    steam_id: target_steam_id,
                                    player_name: target_name.clone(),
                                    banned_by_steam_id: admin_steam_id,
                                    reason: reason.clone(),
                                    banned_at: now_unix,
                                    expires_at,
                                };
                                let _ = db.add_ban(ban_entry);
                                println!("[ADMIN BAN] Admin '{}' banned '{}' (SteamID: {}). Reason: {}", sender_name, target_name, target_steam_id, reason);
                                let dur_desc = if duration_seconds == 0 {
                                    "Süresiz (Perma)".to_string()
                                } else {
                                    format!("{} gün", duration_seconds / 86400)
                                };
                                broadcast_system_chat(socket, sessions, &format!("[Admin] '{}' yasaklandı! Süre: {} | Sebep: {}", target_name, dur_desc, reason));
                            }
                            AdminAction::Tpr => {
                                if let Some(tid) = target_id {
                                    anticheat.authorize_teleport(tid);
                                    if let Some(target) = sessions.get_by_id_mut(tid) {
                                        println!("[ADMIN TPR] Admin '{}' teleported '{}' to repair service.", sender_name, target.name);
                                        if let Some(ref mut sync) = target.last_sync {
                                            sync.pos_x = 12450.0;
                                            sync.pos_y = 45.0;
                                            sync.pos_z = -38900.0;
                                            sync.speed_kph = 0.0;
                                            let rollback = sync.to_bytes();
                                            let _ = socket.send_to(&rollback, target.addr);
                                        }
                                        let tname = target.name.clone();
                                        broadcast_system_chat(socket, sessions, &format!("[Admin] '{}' en yakın servise ışınlandı (TPR)", tname));
                                    }
                                }
                            }
                            AdminAction::Tprk => {
                                if let Some(tid) = target_id {
                                    if let Some(target) = sessions.remove(tid) {
                                        anticheat.remove_player(tid);
                                        let notice = build_server_notice(1, &reason, 0);
                                        let _ = socket.send_to(&notice.to_bytes(), target.addr);
                                        println!("[ADMIN TPRK] Admin '{}' TPRK'd '{}'", sender_name, target.name);
                                        broadcast_system_chat(socket, sessions, &format!("[Admin] '{}' servise ışınlandı ve sunucudan atıldı (TPRK)", target.name));
                                        broadcast_despawn(socket, sessions, tid);
                                    }
                                }
                            }
                        }
                    } else {
                        println!("[SECURITY] Unauthorized AdminCommand attempt from SteamID: {} (Addr: {})", admin_steam_id, src_addr);
                    }
                }
            }
        }

        PacketType::PlayerTuning => {
            if let Some(mut tuning) = PlayerTuningPacket::from_bytes(data) {
                if let Some(player_id) = sessions.get_id_by_addr(&src_addr) {
                    tuning.player_id = player_id; // Guarantee authoritative ID

                    // Anti-Crash Sanitization: clamp accessories to MAX_TUNING_ACCESSORIES (32)
                    if tuning.accessory_count as usize > truckroad_shared::MAX_TUNING_ACCESSORIES {
                        tuning.accessory_count = truckroad_shared::MAX_TUNING_ACCESSORIES as u8;
                    }

                    // Relay tuning to all other players in the sender's AOI bubble
                    if let Some(player) = sessions.get_by_id(player_id) {
                        let tuning_bytes = tuning.to_bytes();
                        let aoi_sq = (config.aoi_radius_m as f64) * (config.aoi_radius_m as f64);
                        let player_sync = player.last_sync;
                        for other in sessions.iter() {
                            if other.id != player_id {
                                if let (Some(ps), Some(os)) = (player_sync, other.last_sync) {
                                    let dx = os.pos_x - ps.pos_x;
                                    let dy = os.pos_y - ps.pos_y;
                                    let dz = os.pos_z - ps.pos_z;
                                    if (dx * dx + dy * dy + dz * dz) <= aoi_sq {
                                        let _ = socket.send_to(&tuning_bytes, other.addr);
                                    }
                                } else {
                                    let _ = socket.send_to(&tuning_bytes, other.addr);
                                }
                            }
                        }
                    }
                }
            }
        }

        PacketType::VehicleCustomization => {
            if let Some(mut customization) = VehicleCustomizationPacket::from_bytes(data) {
                if let Some(player_id) = sessions.get_id_by_addr(&src_addr) {
                    customization.player_id = player_id; // Guarantee authoritative ID

                    let mut complete_blob: Option<Vec<u8>> = None;

                    // Reassemble the chunked configuration and cache it for the player.
                    if let Some(player) = sessions.get_by_id_mut(player_id) {
                        if player.customization_hash != customization.config_hash ||
                           player.customization_expected != customization.chunk_count {
                            player.customization_hash = customization.config_hash;
                            player.customization_expected = customization.chunk_count;
                            player.customization_received = 0;
                            player.customization = None;
                        }

                        let offset = customization.chunk_index as usize * VEHICLE_CUSTOMIZATION_CHUNK_SIZE;
                        let len = customization.payload_len as usize;
                        let mut blob = player.customization.take().unwrap_or_default();
                        if blob.len() < offset + len {
                            blob.resize(offset + len, 0);
                        }
                        blob[offset..offset + len].copy_from_slice(&customization.payload[..len]);
                        player.customization_received = player.customization_received.saturating_add(1);

                        if player.customization_received >= player.customization_expected {
                            player.customization = Some(blob.clone());
                            complete_blob = Some(blob);
                        } else {
                            player.customization = Some(blob);
                        }
                    }

                    // Relay the chunk to every player inside the sender's AOI bubble.
                    // The definition paths travel untouched: no DLC ownership check
                    // and no proxy model is applied on the receiving side either.
                    let relay_bytes = customization.to_bytes();
                    if let Some(player) = sessions.get_by_id(player_id) {
                        let aoi_sq = (config.aoi_radius_m as f64) * (config.aoi_radius_m as f64);
                        let player_sync = player.last_sync;
                        for other in sessions.iter() {
                            if other.id == player_id {
                                continue;
                            }
                            let in_range = match (player_sync, other.last_sync) {
                                (Some(ps), Some(os)) => {
                                    let dx = os.pos_x - ps.pos_x;
                                    let dy = os.pos_y - ps.pos_y;
                                    let dz = os.pos_z - ps.pos_z;
                                    (dx * dx + dy * dy + dz * dz) <= aoi_sq
                                }
                                _ => true,
                            };
                            if in_range {
                                let _ = socket.send_to(&relay_bytes, other.addr);
                            }
                        }
                    }

                    if let Some(blob) = complete_blob {
                        println!(
                            "[CUSTOMIZATION] Player '{}' (#{}) vehicle configuration cached ({} bytes).",
                            sessions.get_by_id(player_id).map(|p| p.name.clone()).unwrap_or_default(),
                            player_id,
                            blob.len()
                        );
                    }
                }
            }
        }

        PacketType::VehicleDefinition => {
            if let Some(mut definition) = VehicleDefinitionPacket::from_bytes(data) {
                if let Some(player_id) = sessions.get_id_by_addr(&src_addr) {
                    definition.player_id = player_id; // Guarantee authoritative ID

                    let stream = (definition.stream_id as usize).min(1);

                    // Reassemble the chunked definition and cache it for the player.
                    if let Some(player) = sessions.get_by_id_mut(player_id) {
                        let state = &mut player.definition_state[stream];
                        if state.expected != definition.chunk_count {
                            state.expected = definition.chunk_count;
                            state.received = 0;
                            state.data.clear();
                        }
                        let offset = definition.chunk_index as usize * VEHICLE_DEFINITION_CHUNK_SIZE;
                        let len = definition.payload_len as usize;
                        if state.data.len() < offset + len {
                            state.data.resize(offset + len, 0);
                        }
                        state.data[offset..offset + len].copy_from_slice(&definition.payload[..len]);
                        state.received = state.received.saturating_add(1);

                        if state.received >= state.expected && state.expected > 0 {
                            let completed = state.data.clone();
                            if stream == 0 {
                                player.definition_truck = Some(completed);
                            } else {
                                player.definition_trailer = Some(completed);
                            }
                        }
                    }

                    // Relay the chunk to every player inside the sender's AOI bubble.
                    let relay_bytes = definition.to_bytes();
                    if let Some(player) = sessions.get_by_id(player_id) {
                        let aoi_sq = (config.aoi_radius_m as f64) * (config.aoi_radius_m as f64);
                        let player_sync = player.last_sync;
                        for other in sessions.iter() {
                            if other.id == player_id {
                                continue;
                            }
                            let in_range = match (player_sync, other.last_sync) {
                                (Some(ps), Some(os)) => {
                                    let dx = os.pos_x - ps.pos_x;
                                    let dy = os.pos_y - ps.pos_y;
                                    let dz = os.pos_z - ps.pos_z;
                                    (dx * dx + dy * dy + dz * dz) <= aoi_sq
                                }
                                _ => true,
                            };
                            if in_range {
                                let _ = socket.send_to(&relay_bytes, other.addr);
                            }
                        }
                    }
                }
            }
        }

        _ => {}
    }
}

fn broadcast_system_chat(socket: &UdpSocket, sessions: &SessionManager, message: &str) {
    let chat_pkt = ChatPacket {
        channel: 2, // 2 = System channel
        sender_id: 0,
        sender_name: "SERVER".to_string(),
        message: message.to_string(),
    };
    let bytes = chat_pkt.serialize();
    for player in sessions.iter() {
        let _ = socket.send_to(&bytes, player.addr);
    }
}

fn broadcast_despawn(socket: &UdpSocket, sessions: &SessionManager, despawn_id: u32) {
    let despawn_pkt = PlayerDespawnPacket {
        magic: MAGIC_HEADER,
        packet_type: PacketType::PlayerDespawn as u8,
        player_id: despawn_id,
    };
    let bytes = despawn_pkt.to_bytes();
    for player in sessions.iter() {
        let _ = socket.send_to(&bytes, player.addr);
        let _ = socket.send_to(&bytes, player.addr); // Redundant transmission for UDP packet loss resilience
    }
}

fn ctrlc_handler<F>(f: F)
where
    F: FnOnce() + Send + 'static,
{
    // Minimal cross-platform ctrl+c handler
    let mut cb = Some(f);
    let _ = ctrlc::set_handler(move || {
        if let Some(func) = cb.take() {
            func();
        }
    });
}

// Minimal ctrl-c fallback without external crate
mod ctrlc {
    pub fn set_handler<F>(f: F) -> Result<(), ()>
    where
        F: FnOnce() + Send + 'static,
    {
        // On Windows or without ctrlc crate, we can register Windows console ctrl handler
        #[cfg(windows)]
        {
            use std::sync::Mutex;
            static HANDLER: Mutex<Option<Box<dyn FnOnce() + Send>>> = Mutex::new(None);
            *HANDLER.lock().unwrap() = Some(Box::new(f));

            unsafe extern "system" fn console_ctrl_handler(dw_ctrl_type: u32) -> i32 {
                if dw_ctrl_type == 0 || dw_ctrl_type == 2 {
                    if let Ok(mut lock) = HANDLER.lock() {
                        if let Some(cb) = lock.take() {
                            cb();
                        }
                    }
                    1
                } else {
                    0
                }
            }

            extern "system" {
                fn SetConsoleCtrlHandler(
                    handler_routine: Option<unsafe extern "system" fn(u32) -> i32>,
                    add: i32,
                ) -> i32;
            }

            unsafe {
                SetConsoleCtrlHandler(Some(console_ctrl_handler), 1);
            }
            Ok(())
        }
        #[cfg(not(windows))]
        {
            use std::sync::Mutex;
            static POSIX_HANDLER: Mutex<Option<Box<dyn FnOnce() + Send>>> = Mutex::new(None);

            if let Ok(mut lock) = POSIX_HANDLER.lock() {
                *lock = Some(Box::new(f));
            }

            extern "C" fn posix_signal_handler(_sig: i32) {
                if let Ok(mut lock) = POSIX_HANDLER.lock() {
                    if let Some(handler) = lock.take() {
                        handler();
                    }
                }
            }

            extern "C" {
                fn signal(sig: i32, handler: extern "C" fn(i32)) -> usize;
            }

            unsafe {
                signal(2, posix_signal_handler);  // SIGINT (Ctrl+C)
                signal(15, posix_signal_handler); // SIGTERM (systemctl stop / panel termination)
            }
            Ok(())
        }
    }
}

fn write_server_status_json(
    config: &ServerConfig,
    sessions: &SessionManager,
    accounts: &AccountDatabase,
    db: &BanDatabase,
    uptime_sec: u64,
) {
    let now_unix = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);

    let mut out = String::with_capacity(2048);
    out.push_str("{\n");
    out.push_str("  \"status\": \"online\",\n");
    out.push_str(&format!("  \"server_name\": \"{}\",\n", config.server_name));
    out.push_str("  \"version\": \"v0.3.6\",\n");
    out.push_str(&format!("  \"bind_address\": \"{}\",\n", config.bind_address));
    out.push_str(&format!("  \"tick_rate_hz\": {},\n", config.tick_rate_hz));
    out.push_str(&format!("  \"uptime_seconds\": {},\n", uptime_sec));
    out.push_str(&format!("  \"active_players_count\": {},\n", sessions.active_count()));
    out.push_str(&format!("  \"max_players\": {},\n", config.max_players));
    out.push_str(&format!("  \"registered_accounts_count\": {},\n", accounts.accounts.len()));
    out.push_str(&format!("  \"active_bans_count\": {},\n", db.bans.len()));
    out.push_str(&format!("  \"updated_at_unix\": {},\n", now_unix));
    out.push_str("  \"active_players\": [\n");

    let players: Vec<_> = sessions.iter().collect();
    for (i, p) in players.iter().enumerate() {
        let (speed_kph, pos_x, pos_y, pos_z, heading, truck_clean) = if let Some(ref s) = p.last_sync {
            let truck_str = String::from_utf8_lossy(&s.truck_model_id);
            (s.speed_kph, s.pos_x, s.pos_y, s.pos_z, s.heading, truck_str.trim_matches('\0').trim().to_string())
        } else {
            (0.0, 0.0, 0.0, 0.0, 0.0, "scania_s".to_string())
        };

        out.push_str("    {\n");
        out.push_str(&format!("      \"id\": {},\n", p.id));
        out.push_str(&format!("      \"name\": \"{}\",\n", p.name.replace('"', "\\\"")));
        out.push_str(&format!("      \"steam_id\": {},\n", p.steam_id));
        out.push_str(&format!("      \"speed_kph\": {:.1},\n", speed_kph));
        out.push_str(&format!("      \"pos_x\": {:.2},\n", pos_x));
        out.push_str(&format!("      \"pos_y\": {:.2},\n", pos_y));
        out.push_str(&format!("      \"pos_z\": {:.2},\n", pos_z));
        out.push_str(&format!("      \"heading\": {:.1},\n", heading));
        out.push_str(&format!("      \"truck_model\": \"{}\"\n", truck_clean));
        out.push_str("    }");
        if i + 1 < players.len() {
            out.push(',');
        }
        out.push('\n');
    }
    out.push_str("  ]\n}\n");

    let _ = std::fs::write("server_status.json", &out);
    if std::path::Path::new("server-deploy-vds").exists() {
        let _ = std::fs::write("server-deploy-vds/server_status.json", &out);
    }
}

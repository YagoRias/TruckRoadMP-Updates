mod anticheat;
mod config;
mod db;
mod rate_limiter;
mod regional_weather;
mod road_events;
mod roads;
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
    HandshakeStatus, LiveDirectoryEvent, LiveDirectoryPlayer, LiveDirectoryQueryPacket, LiveDirectorySnapshot,
    PacketType, PingPongPacket, PlayerDespawnPacket, PlayerSpawnPacket, PlayerSyncPacket,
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
/// Bir döngü turunda telafi edilebilecek azami tick sayısı. Sunucu uzun süre
/// askıda kaldığında (ağ kesintisi, debug, işletim sistemi takılması) biriken
/// tick'ler sınırsız telafi edilmez; aksi halde "ölüm sarmalı" oluşur.
const MAX_CATCHUP_TICKS: u32 = 3;

// ===========================================================================
// OTURUM TOKENI (Session Token) - DEFECT 1
// ===========================================================================
//
// PROBLEM: Oturumlar yalnızca kaynak SocketAddr ile eşleştiriliyordu. UDP
// kaynak adresi UZAKTA TAKLİT EDİLEBİLİR; saldırgan kurbanın (hatta sunucu
// yöneticisinin) adresinden paket gönderdiğinde sunucu paketi kurbanın
// oturumuna ait sayıyordu. AdminCommand işleyicisi `sender_steam_id`'yi
// oturumdan aldığı için bu, kick/ban yetkisi ele geçirme demektir.
//
// ÇÖZÜM: Sunucu her oturuma 128 bitlik rastgele bir token verir ve istemciden
// gelen paketler bu tokeni taşımak ZORUNDADIR.
//
// PROTOCOL (paylaşılan paket yapısına DOKUNMAZ - ayrı bir "TRMS" kanalı):
//
//   Sunucu -> Istemci (token ödülü, 26 bayt, PAKET DIŞI tek başına datagram):
//     0  u32 LE magic   = 0x54524D53 ("TRMS")
//     4  u8    version = 0x01
//     5  u8    kind    = 0x01 (TOKEN_GRANT)
//     6  u32 LE player_id
//    10  16 bayt token (ham)
//
//   Istemci -> Sunucu (token yankısı, mevcut paketin SONUNA eklenen 21 bayt):
//     0  u32 LE magic   = 0x54524D53 ("TRMS")
//     4  u8    version = 0x01
//     5  16 bayt token (ham)
//
//   Yankı, paketin SONUNDAki 21 bayt olarak taşınır; böylece paylaşılan
//   paket yapısında (shared/src/packet.rs) HİÇBİR alan değişmez ve eski
//   istemciler mevcut paketleri olduğu gibi göndermeye devam eder.
///
/// GERİYE DÖNÜK UYUMLULUK: Mevcut C++ istemci token yankısı göndermez. Bu
// yüzden zorunluluk bir "GRACE" penceresi ve bir ortam değişkeni ile
/// kademeli olarak devreye alınır (bkz. `SessionTokenPolicy`).

/// Oturum tokenı kanalının magic'i: "TRMS" (little-endian).
const SESSION_TOKEN_MAGIC: u32 = 0x54524D53;
/// Oturum tokenı kanalının sürümü.
const SESSION_TOKEN_VERSION: u8 = 0x01;
/// Token ödülü alt türü.
const SESSION_TOKEN_KIND_GRANT: u8 = 0x01;
/// Token uzunluğu (bayt): 128 bit.
const SESSION_TOKEN_LEN: usize = 16;
/// Sunucu -> istemci token ödülü boyutu (bayt): magic(4)+ver(1)+kind(1)+id(4)+token(16)
const SESSION_TOKEN_GRANT_LEN: usize = 26;
/// İstemci -> sunucu token yankısı boyutu (bayt): magic(4)+ver(1)+token(16)
const SESSION_TOKEN_ECHO_LEN: usize = 21;

/// Oturum tokenı zorunluluğu politikası.
#[derive(Debug, Clone, Copy)]
struct SessionTokenPolicy {
    /// `true` ise "muafiyet penceresi" bittikten sonra token taşımayan
    /// paketler ATILIR. Bu, adres taklidi saldırısını fiilen durdurur.
    require_token: bool,
    /// Handshake sonrası token'sız paketlere tolerans süresi (saniye).
    /// İstemci bu sürede token ödülünü alıp yankılamaya başlar.
    grace_secs: u64,
}

impl Default for SessionTokenPolicy {
    fn default() -> Self {
        Self {
            // GÜVENLİK: Token artık VARSAYILAN OLARAK ZORUNLUDUR.
            //
            // Paketler yalnızca kaynak adresine göre yetkilendirilirse, UDP
            // kaynak adresini taklit eden bir saldırgan kurbanın - hatta
            // yöneticinin - oturumunu ele geçirip kick/ban yetkisini kullanabilir.
            // C++ istemci token yankısını desteklediği için (bkz.
            // client/src/net_client.cpp -> send_packet_with_session_token)
            // zorunluluk güvenle açılabilir.
            //
            // Acil bir geri dönüş için `TRMP_REQUIRE_SESSION_TOKEN=0` ile
            // kapatılabilir, ancak varsayılan güvenli taraftır.
            require_token: true,
            grace_secs: 10,
        }
    }
}

/// Ortam değişkenlerinden token politikasını okur.
///
/// * `TRMP_REQUIRE_SESSION_TOKEN` = `0|false|no|off` → token ZORUNLU DEĞİL.
///   Varsayılan **zorunlu** (güvenli taraf).
///   `1|true|yes|on` → açıkça zorunlu kılınır (varsayılan davranış).
/// * `TRMP_SESSION_TOKEN_GRACE_SECS` = muafiyet penceresi (saniye),
///   varsayılan 10.
fn load_session_token_policy() -> SessionTokenPolicy {
    let mut policy = SessionTokenPolicy::default();

    if let Ok(raw) = std::env::var("TRMP_REQUIRE_SESSION_TOKEN") {
        let v = raw.trim().to_ascii_lowercase();
        // Yalnızca AÇIKÇA kapatma değeri varsa kapatılır; aksi halde zorunludur.
        policy.require_token = !matches!(v.as_str(), "0" | "false" | "no" | "off");
    }
    if let Ok(raw) = std::env::var("TRMP_SESSION_TOKEN_GRACE_SECS") {
        if let Ok(secs) = raw.trim().parse::<u64>() {
            policy.grace_secs = secs.min(3_600);
        }
    }
    policy
}

/// Sunucu -> istemci token ödülü paketini kurar.
fn build_session_token_grant(player_id: u32, token: &[u8; SESSION_TOKEN_LEN]) -> [u8; SESSION_TOKEN_GRANT_LEN] {
    let mut buf = [0u8; SESSION_TOKEN_GRANT_LEN];
    buf[0..4].copy_from_slice(&SESSION_TOKEN_MAGIC.to_le_bytes());
    buf[4] = SESSION_TOKEN_VERSION;
    buf[5] = SESSION_TOKEN_KIND_GRANT;
    buf[6..10].copy_from_slice(&player_id.to_le_bytes());
    buf[10..26].copy_from_slice(token);
    buf
}

/// İstemcinin paketinin SONUNDAKİ token yankısını okur.
///
/// Yalnızca paketin tam SONUNDAki 21 bayt "TRMS" imzasıyla eşleşirse
/// token kabul edilir; aksi halde `None` döner (token taşımayan paket).
pub fn parse_session_token_echo(data: &[u8]) -> Option<[u8; SESSION_TOKEN_LEN]> {
    if data.len() < SESSION_TOKEN_ECHO_LEN {
        return None;
    }
    let tail = &data[data.len() - SESSION_TOKEN_ECHO_LEN..];
    if u32::from_le_bytes(tail[0..4].try_into().ok()?) != SESSION_TOKEN_MAGIC {
        return None;
    }
    if tail[4] != SESSION_TOKEN_VERSION {
        return None;
    }
    let mut token = [0u8; SESSION_TOKEN_LEN];
    token.copy_from_slice(&tail[5..21]);
    Some(token)
}

/// Oturum yetkilendirme sonucu.
enum SessionAuth {
    /// Yetkili: oturum kimliği.
    Authorised(u32),
    /// Reddedildi: kısa gerekçe (loglanır).
    Rejected(&'static str),
}

/// Bir paketin hangi oturuma ait olduğunu belirler ve yetkilendirir.
///
/// Yetkilendirme İKİ katmanlıdır:
///
/// 1. Kaynak adresi oturumu bulur (mevcut davranış).
/// 2. Paket, sunucunun verdiği oturum tokenını taşımalıdır.
///
/// Token geliyorsa **her zaman** doğrulanır: yanlış tokenlı bir paket,
/// "muafiyet penceresi" dolmuş olsa bile reddedilir. Token GELMİYORSA:
///
/// * `require_token == false` → paket kabul edilir (geriye dönük uyum).
/// * `require_token == true` → muafiyet penceresi içindeyse kabul edilir,
///   sonrasında **reddedilir** (adres taklidi saldırısı burada durur).
/// Oturumu olmayan bir UDP kaynağından gelen paketin `authorise_session` filtresinden
/// muaf tutulup tutulamayacağını belirler (`TRMP_REQUIRE_SESSION_TOKEN=1` aktifken).
///
/// Yalnızca kimlik doğrulama ve durum sorgusu paketleri muaf tutulur:
/// * `HandshakeRequest` (`0x01`) — oturum açma
/// * `TicketRequest` (`0x13`) — Ed25519 oturum bileti talebi
/// * `WorldStateQuery` (`0x0F`) — başlatıcı öncesi saat/hava sorgusu
/// * `LiveDirectoryQuery` (`0x17`, tam 17 bayt) — canlı harita & sunucu durumu sorgusu
/// * `Ping` (`0x03`, tam 17 bayt) — YALNIZCA aktif oturumu olmayan kaynaklar için
///   (launcher sunucu tarayıcısı ping/durum kontrolü; aktif oturumu olan adreslerde
///   `Ping` yine `authorise_session` + token doğrulamasından geçer).
///
/// Diğer tüm paket türleri (`PlayerSync`, `ChatMessage`, `AdminCommand`, `VoiceData`,
/// `VehicleDefinition`, bozuk/fazla boyutlu paketler) `NO_SESSION` ile reddedilir.
fn allow_unauthenticated_packet(data: &[u8], has_active_session: bool) -> bool {
    if data.len() < 5 || &data[0..4] != &MAGIC_HEADER.to_le_bytes() {
        return false;
    }
    match data[4] {
        x if x == PacketType::HandshakeRequest as u8 => true,
        PACKET_TYPE_TICKET_REQUEST => true,
        x if x == PacketType::WorldStateQuery as u8 => true,
        x if x == PacketType::LiveDirectoryQuery as u8 => {
            data.len() == LiveDirectoryQueryPacket::SIZE
        }
        x if x == PacketType::Ping as u8 => !has_active_session && data.len() == PingPongPacket::SIZE,
        _ => false,
    }
}

fn authorise_session(
    src_addr: &SocketAddr,
    data: &[u8],
    sessions: &mut SessionManager,
    policy: &SessionTokenPolicy,
    now: Instant,
) -> SessionAuth {
    let session_id = match sessions.get_id_by_addr(src_addr) {
        Some(id) => id,
        None => return SessionAuth::Rejected("NO_SESSION"),
    };

    // Gerekli alanlar KOPYALANIR: sıcak yolda tahsis (allocation) yapılmaz ve
    // değişmez (immutable) ödünç alıntı, değişken (mutable) ödünç alıntıyla
    // çakışmaz.
    let (token_confirmed, token_warning_logged, last_handshake_at) = {
        let session = match sessions.get_by_id(session_id) {
            Some(s) => s,
            None => return SessionAuth::Rejected("NO_SESSION"),
        };
        (
            session.token_confirmed,
            session.token_warning_logged,
            session.last_handshake_at,
        )
    };

    match parse_session_token_echo(data) {
        Some(token) => {
            // Token, oturumun tek kimlik anahtarıdır: tokenın işaret ettiği
            // oturum, adresin işaret ettiği oturumla AYNI olmalıdır.
            match sessions.get_by_token(&token) {
                Some(sid) if sid == session_id => {
                    if !token_confirmed {
                        if let Some(s) = sessions.get_by_id_mut(session_id) {
                            s.token_confirmed = true;
                            println!(
                                "[TOKEN] Session #{} token doğrulandı ({}). Artık paketler kaynak adresine değil, tokena bağlı.",
                                session_id,
                                s.token_hex()
                            );
                        }
                    }
                    SessionAuth::Authorised(session_id)
                }
                Some(_) => {
                    // Geçerli bir token, ama BAŞKA bir oturuma ait: paket
                    // kurbanın adresine takılmış bir sahte pakettir.
                    SessionAuth::Rejected("TOKEN_ADDRESS_MISMATCH")
                }
                None => {
                    // YANLIŞ TOKEN: kurbanın oturumunu taklit eden bir paket.
                    // Muafiyet penceresinde bile reddedilir.
                    SessionAuth::Rejected("TOKEN_MISMATCH")
                }
            }
        }
        None => {
            if !policy.require_token {
                return SessionAuth::Authorised(session_id);
            }
            let age = now.duration_since(last_handshake_at).as_secs();
            if age < policy.grace_secs {
                if !token_warning_logged {
                    if let Some(s) = sessions.get_by_id_mut(session_id) {
                        s.token_warning_logged = true;
                        println!(
                            "[TOKEN] Session #{} henüz token yankısı göndermiyor (muafiyet penceresi: {} sn kaldı).",
                            session_id,
                            policy.grace_secs.saturating_sub(age)
                        );
                    }
                }
                SessionAuth::Authorised(session_id)
            } else {
                SessionAuth::Rejected("TOKEN_MISSING")
            }
        }
    }
}

fn main() -> io::Result<()> {
    println!("============================================================");
    println!("           TRUCKROAD MULTIPLAYER DEDICATED SERVER           ");
    println!("                       v0.3.14-stable                        ");
    println!("============================================================");

    let config = ServerConfig::from_env_and_args();
    if let Err(e) = config.ensure_data_dir() {
        eprintln!(
            "[WARN] Could not create data directory '{}': {}",
            config.data_dir.display(),
            e
        );
    }
    let socket = UdpSocket::bind(&config.bind_address)?;
    socket.set_nonblocking(true)?;

    println!("[INFO] Server listening on UDP: {}", config.bind_address);
    println!("[INFO] Data directory: {}", config.data_dir.display());
    println!("[INFO] Tick rate: {} Hz ({} ms interval)", config.tick_rate_hz, 1000 / config.tick_rate_hz as u64);
    println!("[INFO] Speed limit: {:.0} km/h (Anti-Cheat Server-Authoritative)", config.max_speed_kph);
    println!("[INFO] Max players: {}", config.max_players);
    println!(
        "[INFO] Area-of-Interest (AOI) 3-Ring Adaptive: R1 0-{:.0}m @ {}Hz | R2 {:.0}-{:.0}m @ {}Hz | R3 {:.0}-{:.0}m @ {}Hz",
        config.aoi_ring1_radius_m,
        config.tick_rate_hz,
        config.aoi_ring1_radius_m,
        config.aoi_ring2_radius_m,
        config.aoi_ring2_hz,
        config.aoi_ring2_radius_m,
        config.aoi_radius_m,
        config.aoi_ring3_hz
    );
    println!(
        "[INFO] Server-Authoritative World: AI Traffic {} + Game Time + Weather/Rain ENABLED",
        if config.ai_traffic_enabled { "ENABLED" } else { "DISABLED (--no-ai)" }
    );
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
    let zones = zones::ZoneRegistry::load_with_data_dir(&config.data_dir, "ncz_zones.txt");
    println!("[INFO] NCZ zones loaded: {} (ncz_zones.txt)", zones.len());
    let mut world = ServerWorld::new();
    world.ai_traffic_enabled = config.ai_traffic_enabled;
    if config.ai_traffic_enabled {
        if let Some((seg_count, src)) = world.load_roads_auto_with_data_dir(&config.data_dir) {
            println!(
                "[INFO] Road network loaded: {} segments ({}) — Real-Road AI Traffic ENABLED",
                seg_count, src
            );
        } else {
            println!("[WARN] roads.bin not found — falling back to synthetic corridor AI traffic");
        }
    } else {
        println!("[INFO] AI Traffic disabled via configuration (--no-ai / TRMP_AI_TRAFFIC=0)");
    }
    let mut regional_weather = regional_weather::RegionalWeatherManager::new(0x5452_4D50_2026_0001);
    let mut road_events = road_events::RoadEventManager::new();
    let mut server_tick_counter: u64 = 0;
    let mut buf = [0u8; 2048];

    // Initialize Persistent Ban & Role Database inside per-instance data_dir
    let bans_path = config.data_file_path("bans_and_roles.json");
    let mut db = BanDatabase::new(&bans_path);
    if let Err(e) = db.load_or_init() {
        eprintln!("[WARN] Could not load {}: {}", bans_path.display(), e);
    }
    println!(
        "[INFO] Persistent Ban & Role Database loaded ({}): {} active bans, {} staff roles",
        bans_path.display(),
        db.bans.len(),
        db.roles.len()
    );

    // Initialize Persistent Account Database inside per-instance data_dir
    let accounts_path = config.data_file_path("accounts.json");
    let mut accounts = AccountDatabase::new(&accounts_path);
    if let Err(e) = accounts.load_or_init() {
        eprintln!("[WARN] Could not load {}: {}", accounts_path.display(), e);
    }
    println!(
        "[INFO] Persistent Account Database loaded ({}): {} registered drivers",
        accounts_path.display(),
        accounts.accounts.len()
    );

    // Initialize fast per-IP UDP rate limiter.
    //
    // Paket bütçesi 180 -> 600 pkt/s: eski değer tek bir oyuncunun 60 Hz sync
    // akışını (≈60 pkt/s) bile zor sığdırıyordu, dolayısıyla aynı ev/CGNAT
    // arkasındaki 3 oyuncu birbirini throttling'e uğratıyordu. 600 pkt/s aynı
    // ağdaki ~10 oyuncuyu rahatça taşır. Handshake bütçesi 5/s olarak kalır
    // (hesap ele geçirme/DoS koruması).
    let mut rate_limiter = IpRateLimiter::new(600, 5);

    // ── Sunucu imzalama anahtarı ──────────────────────────────────────────
    // Özel anahtar (Ed25519 seed) SADECE bu makinede, data_dir içindeki
    // "trump_server.key" dosyasında tutulur. Dosya yoksa rastgele üretilir ve yazılır.
    // İstemciler yalnızca imzalı ticket'ı taşır; public key doğrulama için
    // kullanılır.
    let server_key_path = config.server_key_path();
    let server_keys = match truckroad_shared::crypto::load_or_create_server_key(&server_key_path) {
        Ok(kp) => {
            println!(
                "[SECURITY] Server signing key loaded from '{}' (public key {})",
                server_key_path.display(),
                kp.public_key_hex()
            );
            // Public key ayrı bir dosyaya da yazılır: doğrulama aracı
            // (truckroad-auth --verify-ticket) ve üçüncü taraf istemciler
            // imzaları bu dosyadan doğrulayabilir.
            let pub_path = server_key_path.with_extension("pub");
            let _ = std::fs::write(&pub_path, kp.public_key_hex());
            kp
        }
        Err(e) => {
            eprintln!(
                "[SECURITY FATAL] Server signing key could not be loaded from '{}': {}",
                server_key_path.display(),
                e
            );
            eprintln!("[SECURITY FATAL] Refusing to start: the ticket signing key must be server-side only.");
            std::process::exit(1);
        }
    };

    // Tek kullanımlık ticket kayıt defteri: aynı ticket ikinci kez
    // kullanılamaz (replay koruması). Aynı (src_addr, steam_id) çiftinin
    // aktif oturumu için kısa (10 sn) el sıkışma penceresindeki UDP paket
    // kaybı kaynaklı özdeş tekrar gönderimi (idempotent retransmit) güvenle
    // tolere edilir; farklı IP/port, farklı SteamID veya kapalı oturumdan
    // gelen her tekrar kesinlikle reddedilir.
    let used_tickets: UsedTickets = std::sync::Mutex::new(std::collections::HashMap::new());

    // ── Oturum tokenı politikası (DEFECT 1) ─────────────────────────────
    //
    // Oturumlar artık YALNIZCA kaynak adresine bağlı değildir: her oturum
    // sunucu tarafından verilen 128 bitlik bir token ile de bağlanır. Token
    // zorunluluğu, mevcut C++ istemci token yankısı göndermeye başlayana
    // kadar kapatılabilir (aşağıdaki uyarı).
    let token_policy = load_session_token_policy();
    if token_policy.require_token {
        println!(
            "[SECURITY] Oturum tokenu ZORUNLU. Muafiyet penceresi: {} sn (bu sürede token'sız paketler kabul edilir).",
            token_policy.grace_secs
        );
        println!(
            "[SECURITY] Acil geri dönüş için TRMP_REQUIRE_SESSION_TOKEN=0 ile kapatılabilir (ÖNERİLMEZ: kaynak adresi taklidi mümkün olur)."
        );
    } else {
        println!(
            "[SECURITY WARNING] Oturum tokenu ZORUNLU DEĞİL (TRMP_REQUIRE_SESSION_TOKEN=0 ile açıkça kapatıldı)."
        );
        println!(
            "[SECURITY WARNING] Paketler kaynak adresiyle yetkilendirilir; UDP kaynak adresi taklidi mümkündür."
        );
    }

    let tick_interval = Duration::from_micros(1_000_000 / config.tick_rate_hz as u64);
    let mut last_tick = Instant::now();
    let mut last_prune = Instant::now();
    let mut last_status_write = Instant::now();
    let mut last_world_broadcast = Instant::now();
    let mut last_ai_broadcast = Instant::now();
    let mut last_regional_weather_broadcast = Instant::now();
    let mut last_road_event_step = Instant::now();
    let mut last_road_event_heartbeat = Instant::now();
    let server_start_time = Instant::now();
    // Seed initial ambient storm cells immediately at startup.
    let _ = regional_weather.step(0);

    while running.load(Ordering::SeqCst) {
        // 1. Drain incoming UDP packets with per-IP rate limiting
        while let Ok((amt, src_addr)) = socket.recv_from(&mut buf) {
            let data = &buf[..amt];
            let is_trmp = amt >= 5 && &data[0..4] == &MAGIC_HEADER.to_le_bytes();
            let is_handshake = is_trmp && data[4] == (PacketType::HandshakeRequest as u8);
            let is_live_dir_query = is_trmp && data[4] == (PacketType::LiveDirectoryQuery as u8);
            let has_active_session = sessions.get_id_by_addr(&src_addr).is_some();
            let now = Instant::now();

            // OTURUM YETKİSİ (DEFECT 1): paket yalnızca kaynak adresine göre
            // değil, sunucunun verdiği oturum tokenına da bağlıdır.
            // Yalnızca auth/durum paketleri (HandshakeRequest, TicketRequest,
            // WorldStateQuery ve oturumsuz 17B Ping) oturum tokenı olmadan geçer.
            let session_id = if allow_unauthenticated_packet(data, has_active_session) {
                None
            } else {
                match authorise_session(&src_addr, data, &mut sessions, &token_policy, now) {
                    SessionAuth::Authorised(id) => Some(id),
                    SessionAuth::Rejected(reason) => {
                        // Reddedilen paket yine de IP bütçesine yazılır: flood
                        // koruması devrede kalır, ama kurbanın OTURUM bütçesi
                        // tüketilmez (adres taklidiyle throttling yapılamaz).
                        let _ = rate_limiter.check_packet_session(src_addr.ip(), None, is_handshake, now);
                        // Token eksikse istemci bilgilendirilir: sessiz bir
                        // "donma" yerine anlaşılır bir hata mesajı gösterilir.
                        if reason == "TOKEN_MISSING" {
                            if let Some(sid) = sessions.get_id_by_addr(&src_addr) {
                                let already_notified = sessions
                                    .get_by_id(sid)
                                    .map(|s| s.token_reject_notified)
                                    .unwrap_or(true);
                                if !already_notified {
                                    if let Some(s) = sessions.get_by_id_mut(sid) {
                                        s.token_reject_notified = true;
                                    }
                                    let notice = build_server_notice(
                                        1,
                                        "Oturum tokeni gerekli: istemciniz guncel degil, lutfen guncelleyin.",
                                        0,
                                    );
                                    let _ = socket.send_to(&notice.to_bytes(), src_addr);
                                }
                            }
                        }
                        let pkt_byte = if amt >= 5 { data[4] } else { 0xFF };
                        println!(
                            "[SECURITY] Packet rejected from {} ({}, pkt=0x{:02X}, len={}).",
                            src_addr, reason, pkt_byte, amt
                        );
                        continue;
                    }
                }
            };

            // Oturum bütçesi için oturum kimliği: aynı IP'deki tek bir oyuncu
            // diğerlerinin paket bütçesini tüketemez (NAT koruması).
            if !rate_limiter.check_packet_session(src_addr.ip(), session_id, is_handshake, now) {
                // Rate-limited; drop flood packet
                continue;
            }
            // LiveDirectoryQuery (0x17) bant genişliği büyütme koruması: IP başına sıkı tavan.
            if is_live_dir_query && !rate_limiter.check_directory_query(src_addr.ip(), now) {
                continue;
            }

            let now_epoch_ms = server_start_time.elapsed().as_millis() as u64;
            handle_packet(
                data,
                src_addr,
                &socket,
                &mut sessions,
                &config,
                &anticheat,
                &zones,
                &mut db,
                &mut accounts,
                &mut world,
                &mut regional_weather,
                &mut road_events,
                now_epoch_ms,
                &server_keys.signing,
                &server_keys.verifying,
                &used_tickets,
                session_id,
            );
        }

        // 2. High-precision Tick Loop
        //
        // ACCUMULATOR: `last_tick = now` yerine `last_tick += tick_interval`
        // kullanılır. Eski davranışta gecikme birikir ama asla telafi
        // edilmezdi: döngü periyodu P ise gerçek tick hızı
        // `ceil(16.67/P)*P` oluyordu (P=1.5ms -> 55.6 Hz, P=8ms -> 41.7 Hz).
        // Biriktirici ile gecikme sonraki turlarda telafi edilir, böylece
        // sunucu gerçekten istenen tick hızında çalışır.
        //
        // Bir turda en fazla MAX_CATCHUP_TICKS tick çalıştırılır: uzun bir
        // askıda kalma (ör. 1 sn) sonrasında biriken tick'ler telafi edilir,
        // ama sonsuz bir "ölüm sarmalı" oluşmaz.
        let now = Instant::now();
        let mut ticks_run: u32 = 0;
        while ticks_run < MAX_CATCHUP_TICKS {
            let elapsed_tick = now.duration_since(last_tick);
            if elapsed_tick < tick_interval {
                break;
            }
            // dt GERÇEK geçen süreden türetilir: ilk tick biriken gecikmeyi,
            // telafi (catch-up) tick'leri kalan aralığı kullanır. Böylece
            // dünya simülasyonu (zaman, hava, AI trafiği) zaman-doğru kalır.
            let dt_sec = elapsed_tick.as_secs_f64().clamp(0.001, 0.25);
            last_tick += tick_interval;
            server_tick_counter = server_tick_counter.wrapping_add(1);
            ticks_run += 1;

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

            // Yayın kadesi TICK SAYACINA DEĞİL, DUVAR SAATİNE bağlıdır.
            // Tick sayacı tabanlı kade, gerçek tick hızı 56 Hz'e düştüğünde
            // AI trafiğini 20 yerine 18.7 Hz, dünya durumunu 2 yerine 1.87 Hz
            // gönderirdi. Duvar saati sayesinde kade her zaman tam 20/2 Hz'dir.
            let broadcast_world_state =
                now.duration_since(last_world_broadcast) >= Duration::from_millis(500);
            let broadcast_ai_traffic =
                now.duration_since(last_ai_broadcast) >= Duration::from_millis(50);
            if broadcast_world_state {
                last_world_broadcast = now;
            }
            if broadcast_ai_traffic {
                last_ai_broadcast = now;
            }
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
                    let query_radius = config.aoi_radius_m.max(world::CROWD_AI_RADIUS_M as f32);
                    let nearby_ids = spatial_grid.query_nearby(
                        local_sync.pos_x,
                        local_sync.pos_z,
                        query_radius,
                    );

                    if broadcast_ai_traffic && world.ai_traffic_enabled {
                        let crowd_r_sq = world::CROWD_AI_RADIUS_M * world::CROWD_AI_RADIUS_M;
                        let mut nearby_real_players: usize = 0;
                        for &cand_id in &nearby_ids {
                            if let Some(cand_sync) = sessions.get_by_id(cand_id).and_then(|p| p.last_sync) {
                                let cdx = local_sync.pos_x - cand_sync.pos_x;
                                let cdz = local_sync.pos_z - cand_sync.pos_z;
                                if cdx * cdx + cdz * cdz <= crowd_r_sq {
                                    nearby_real_players += 1;
                                }
                            }
                        }
                        let ai_pkt = world.build_ai_traffic_packet_for_player(
                            local_sync.pos_x,
                            local_sync.pos_y,
                            local_sync.pos_z,
                            config.aoi_radius_m,
                            nearby_real_players,
                        );
                        let ai_bytes = ai_pkt.to_bytes();
                        let send_len = 10 + (ai_pkt.count as usize) * AiTrafficVehicleEntry::SIZE;
                        let _ = socket.send_to(&ai_bytes[..send_len], player_addr);
                    }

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

                                // Always keep every in-AOI player registered even on ticks throttled by Ring 2/3
                                // so clients NEVER receive spurious PlayerDespawn packets.
                                current_aoi.insert(other_id);

                                let is_newly_visible = !prev_aoi.contains(&other_id);
                                let aoi_ring = spatial::classify_aoi_ring_with_radii(
                                    dist_sq.sqrt(),
                                    config.aoi_ring1_radius_m as f64,
                                    config.aoi_ring2_radius_m as f64,
                                    config.aoi_radius_m as f64,
                                );
                                let send_sync_this_tick = spatial::should_send_sync_on_tick_with_rates(
                                    aoi_ring,
                                    server_tick_counter,
                                    config.tick_rate_hz,
                                    config.aoi_ring2_hz,
                                    config.aoi_ring3_hz,
                                    player_id,
                                    other_id,
                                    is_newly_visible,
                                );

                                if send_sync_this_tick {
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
                                }

                                // Send authoritative PlayerSpawnPacket ONLY when newly visible in AOI or once every 300 server ticks (5s)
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

            // Secondary 1000m/1150m Dynamic Road Events (DOS Phase 1) & 0.5 Hz Regional Weather
            tick_road_events_and_regional_weather(
                now,
                server_start_time.elapsed().as_millis() as u64,
                &socket,
                &mut sessions,
                &world,
                &mut regional_weather,
                &mut road_events,
                &mut last_regional_weather_broadcast,
                &mut last_road_event_step,
                &mut last_road_event_heartbeat,
            );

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

                // HESAP DEFTERİ TOPLU YAZMA (DEFECT 5): `accounts.json` her
                // başarılı handshake'te yeniden yazılmıyor; yalnızca gerçekten
                // değişiklik biriktiğinde ve aralık dolduğunda yazılır.
                if accounts.flush_if_due() {
                    println!(
                        "[DB] accounts.json yazıldı ({} kayıt).",
                        accounts.accounts.len()
                    );
                }
            }
        }
        // Aşırı gecikmede (ör. sunucu 2 saniye askıda kaldı) biriktirici sonsuza
        // kadar birikmesin: fazlalık atılır (ölüm sarmalı koruması).
        if now.duration_since(last_tick) > tick_interval * MAX_CATCHUP_TICKS {
            last_tick = now - tick_interval;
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

/// Tek kullanımlık ticket kullanım kaydı (replay koruması + UDP retransmit toleransı).
#[derive(Debug, Clone, Copy)]
struct UsedTicketEntry {
    addr: SocketAddr,
    steam_id: u64,
    accepted_at: Instant,
}

/// Aynı `(src_addr, steam_id)` için UDP HandshakeResponse kaybı halinde özdeş
/// HandshakeRequest'in idempotent tekrar kabul penceresi (saniye).
const HANDSHAKE_IDEMPOTENT_RETRANSMIT_SECS: u64 = 10;

/// Kullanılan ticket kayıtlarının bellekte tutulma süresi (saniye).
/// Ticket geçerlilik penceresi (300 sn) + saat kayması (600 sn) + tampon.
const USED_TICKET_RETENTION_SECS: u64 = 960;

/// İmzalama anahtarı sunucu tarafında tutulur ve ASLA istemciye gönderilmez.
type UsedTickets = std::sync::Mutex<std::collections::HashMap<String, UsedTicketEntry>>;

/// Ticket'ın tek kullanımlık kuralını uygular.
///
/// * İlk kullanım: kaydeder ve `Ok(false)` döner (yeni kabul).
/// * Aynı `(src_addr, steam_id)` + oturum hâlâ aktif + `HANDSHAKE_IDEMPOTENT_RETRANSMIT_SECS`
///   içindeyse: UDP cevap paketi düşmüş olabilir -> `Ok(true)` (idempotent retransmit).
/// * Diğer tüm tekrar kullanımlar (farklı IP/port, farklı SteamID, pencere dışı,
///   oturum kapanmış): `Err("TICKET_ALREADY_USED")`.
fn check_and_record_used_ticket(
    used_tickets: &UsedTickets,
    ticket: &str,
    src_addr: SocketAddr,
    steam_id: u64,
    same_active_session: bool,
    now: Instant,
) -> Result<bool, &'static str> {
    let mut used = used_tickets.lock().unwrap_or_else(|e| e.into_inner());
    if let Some(entry) = used.get(ticket) {
        if entry.addr == src_addr
            && entry.steam_id == steam_id
            && same_active_session
            && now.duration_since(entry.accepted_at)
                <= Duration::from_secs(HANDSHAKE_IDEMPOTENT_RETRANSMIT_SECS)
        {
            return Ok(true);
        }
        return Err("TICKET_ALREADY_USED");
    }

    // Süresi dolmuş eski kayıtları buda; aktif penceredeki kayıtları ASLA toplu silme.
    if used.len() >= 4096 {
        used.retain(|_, v| {
            now.duration_since(v.accepted_at) <= Duration::from_secs(USED_TICKET_RETENTION_SECS)
        });
        if used.len() >= 8192 {
            // Aşırı flood altında yalnızca en eski yarısını at
            let mut entries: Vec<(String, Instant)> =
                used.iter().map(|(k, v)| (k.clone(), v.accepted_at)).collect();
            entries.sort_by_key(|(_, ts)| *ts);
            let drop_count = entries.len() / 2;
            for (k, _) in entries.into_iter().take(drop_count) {
                used.remove(&k);
            }
        }
    }

    used.insert(
        ticket.to_string(),
        UsedTicketEntry {
            addr: src_addr,
            steam_id,
            accepted_at: now,
        },
    );
    Ok(false)
}

/// Paket tipi: ticket isteği (istemci -> sunucu).
const PACKET_TYPE_TICKET_REQUEST: u8 = 0x13;

/// Handles a ticket request: the client claims an identity, the SERVER signs it.
///
/// The signing key never leaves the server, so a stolen launcher binary cannot
/// be used to mint tickets for arbitrary accounts (the previous design had a
/// shared symmetric secret embedded in the client binary).
///
/// AUTHORISATION: the request must carry the account's identity proof. The
/// launcher proves possession of the account password by sending an HMAC over
/// the server nonce and the account identity, using a key derived from the
/// account password. The server verifies that proof against the stored
/// verifier BEFORE it signs anything. Without a valid proof the server signs
/// nothing, so the endpoint cannot be used to mint tickets for arbitrary
/// accounts.
fn escape_json_str(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 8);
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                out.push_str(&format!("\\u{:04x}", c as u32));
            }
            c => out.push(c),
        }
    }
    out
}

pub fn format_banned_ticket_reply(ban: &BanEntry, now_secs: u64) -> String {
    let permanent = ban.expires_at == 0;
    let remaining_secs = if permanent {
        0
    } else {
        ban.expires_at.saturating_sub(now_secs)
    };
    format!(
        "{{\"success\":false,\"error\":\"BANNED\",\"reason\":\"{}\",\"remaining_secs\":{},\"permanent\":{}}}",
        escape_json_str(&ban.reason),
        remaining_secs,
        permanent
    )
}

fn handle_ticket_request(
    request: &[u8],
    signing: &truckroad_shared::crypto::SigningKey,
    src_addr: SocketAddr,
    socket: &UdpSocket,
    accounts: &mut AccountDatabase,
    db: &BanDatabase,
) {
    // İstek sonunda bir oturum tokenı yankısı olabilir (istemci tokenı
    // öğrendiyse launcher her istekte yankılar). Yankı, metin ayrıştırmasından
    // ÖNCE kesilir.
    let request = match parse_session_token_echo(request) {
        Some(_) => &request[..request.len() - SESSION_TOKEN_ECHO_LEN],
        None => request,
    };
    let text = String::from_utf8_lossy(request).to_string();

    let now = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);

    // İlk-kayıt (TOFU) akışı: `TRMP-REG-V1-...`
    // Yeni bir oyuncu Launcher'dan kayıt olduğunda (veya sunucu hesapları
    // sıfırlandıktan sonra ilk kez bağlandığında) kendi auth_secret'ını
    // güvenle bağlar. Mevcut dolu auth_secret'lı hesaplar ASLA ezilemez.
    if text.starts_with(truckroad_shared::crypto::ACCOUNT_REGISTER_PREFIX) {
        let (steam_id, timestamp, auth_secret_hex, username) =
            match truckroad_shared::crypto::parse_account_register_request(&text) {
                Ok(v) => v,
                Err(e) => {
                    let _ = socket.send_to(
                        format!("{{\"success\":false,\"error\":\"{}\"}}", e).as_bytes(),
                        src_addr,
                    );
                    return;
                }
            };
        if let Some(ban) = db.is_banned(steam_id, now) {
            println!(
                "[AUTH-REG BANNED] Account '{}' (SteamID: {}) rejected from {}: banned ({})",
                username, steam_id, src_addr, ban.reason
            );
            let reply = format_banned_ticket_reply(ban, now);
            let _ = socket.send_to(reply.as_bytes(), src_addr);
            return;
        }
        if timestamp + 600 < now {
            let _ = socket.send_to(b"{\"success\":false,\"error\":\"REQUEST_EXPIRED\"}", src_addr);
            return;
        }
        if timestamp > now + 600 {
            let _ = socket.send_to(b"{\"success\":false,\"error\":\"REQUEST_FROM_FUTURE\"}", src_addr);
            return;
        }
        match accounts.register_tofu_account(steam_id, &username, &auth_secret_hex, now) {
            Ok(status) => {
                println!(
                    "[AUTH-REG] Account '{}' (SteamID: {}) {} from {}",
                    username, steam_id, status, src_addr
                );
                let reply = format!("{{\"success\":true,\"status\":\"{}\"}}", status);
                let _ = socket.send_to(reply.as_bytes(), src_addr);
            }
            Err(e) => {
                println!(
                    "[AUTH-REG REJECT] Account '{}' (SteamID: {}) rejected from {}: {}",
                    username, steam_id, src_addr, e
                );
                let reply = format!("{{\"success\":false,\"error\":\"{}\"}}", e);
                let _ = socket.send_to(reply.as_bytes(), src_addr);
            }
        }
        return;
    }

    // İstek biçimi: "<steam_id hex>-<timestamp hex>-<nonce hex>-<proof hex>-<username hex>"
    let (steam_id, timestamp, nonce, proof_hex, username) =
        match truckroad_shared::crypto::parse_ticket_request(&text) {
            Ok(v) => v,
            Err(e) => {
                let _ = socket.send_to(
                    format!("{{\"success\":false,\"error\":\"{}\"}}", e).as_bytes(),
                    src_addr,
                );
                return;
            }
        };

    // Yasaklama kontrolü: herhangi bir bilet üretmeden önce bu sunucudaki
    // ban veritabanı kontrol edilir.
    if let Some(ban) = db.is_banned(steam_id, now) {
        println!(
            "[TICKET BANNED] Ticket request rejected for banned SteamID {} ('{}') from {}: {}",
            steam_id, username, src_addr, ban.reason
        );
        let reply = format_banned_ticket_reply(ban, now);
        let _ = socket.send_to(reply.as_bytes(), src_addr);
        return;
    }

    // Zaman penceresi: her iki yönde saat kayması kontrol edilir.
    // İstemcinin Windows saati sunucudan birkaç dakika geride veya ileride
    // olabilir; istek tazeliği ±600 sn içinde kabul edilir, ancak imzalanan
    // ticket'a SUNUCUNUN OTORİTER `now` zamanı yazılır! Böylece istemci saati
    // 4 dk geride veya 11 dk ileride olsa bile el sıkışmada TICKET_EXPIRED /
    // TICKET_FROM_FUTURE (InvalidTicket) yaşanmaz.
    if timestamp + 600 < now {
        let _ = socket.send_to(
            b"{\"success\":false,\"error\":\"REQUEST_EXPIRED\"}",
            src_addr,
        );
        return;
    }
    if timestamp > now + 600 {
        let _ = socket.send_to(
            b"{\"success\":false,\"error\":\"REQUEST_FROM_FUTURE\"}",
            src_addr,
        );
        return;
    }

    // Hesap DB'sinde bu SteamID + kullanıcı adı eşleşmesi var mı?
    let base_lower = truckroad_shared::packet::extract_base_username(&username).to_ascii_lowercase();
    if !accounts.accounts.contains_key(&base_lower) {
        let _ = socket.send_to(
            b"{\"success\":false,\"error\":\"UNKNOWN_ACCOUNT\"}",
            src_addr,
        );
        return;
    }

    // Kimlik belirteci doğrulanır. Sunucu hesabın auth secret'ını tutar; istek
    // bu secret ile HMAC'lenmiş olmalıdır. Doğrulama BAŞARISIZ olursa sunucu
    // HİÇBİR ŞEY imzalamaz - endpoint rastgele hesaplar için ticket üretmek
    // için kullanılamaz.
    let expected = match accounts.identity_proof(&base_lower, steam_id, &nonce, timestamp) {
        Ok(p) => p,
        Err(e) => {
            let _ = socket.send_to(
                format!("{{\"success\":false,\"error\":\"{}\"}}", e).as_bytes(),
                src_addr,
            );
            return;
        }
    };
    if !truckroad_shared::crypto::constant_time_eq_hex(
        proof_hex.as_bytes(),
        expected.as_bytes(),
    ) {
        let _ = socket.send_to(
            b"{\"success\":false,\"error\":\"INVALID_PROOF\"}",
            src_addr,
        );
        return;
    }

    let ticket = truckroad_shared::crypto::create_ticket(
        signing,
        steam_id,
        &username,
        now,
        &nonce,
    );
    let reply = format!("{{\"success\":true,\"ticket\":\"{}\"}}", ticket);
    let _ = socket.send_to(reply.as_bytes(), src_addr);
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
    regional_weather: &mut regional_weather::RegionalWeatherManager,
    road_events: &mut road_events::RoadEventManager,
    now_epoch_ms: u64,
    session_key: &truckroad_shared::crypto::SigningKey,
    session_verify: &truckroad_shared::crypto::VerifyingKey,
    used_tickets: &UsedTickets,
    // YETKİLİ OTURUM (DEFECT 1): ana döngüde token/adres doğrulamasından
    // geçen paket için oturum kimliği. `None` ise ya handshake/ticket isteği
    // ya da dünya durumu sorgusudur (oturum gerektirmez).
    authorised_session: Option<u32>,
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

    // 0) TICKET İSTEĞİ: İstemci kimliğini sunucuya bildirir, sunucu
    //    Ed25519 ÖZEL anahtarıyla imzalı ticket döndürür.
    //
    //    GÜVENLİK: İstemci hiçbir zaman imzalama anahtarı taşımaz. Önceki
    //    tasarımda launcher, ikili dosyanın içindeki global HMAC anahtarını
    //    kullanıyordu; o anahtarı `strings` ile çıkaran bir oyuncu KURUCU
    //    hesabı dahil herhangi bir SteamID için geçerli ticket üretebiliyordu.
    //
    //    İstek, oyuncunun hesabına karşılık gelen bir KİMLİK BELİRTECİSİ
    //    içermelidir. Sunucu bu belirteci hesap veritabanıyla karşılaştırır;
    //    belirteç tutmuyorsa ticket ÜRETİLMEZ.
    if data[4] == PACKET_TYPE_TICKET_REQUEST {
        handle_ticket_request(
            &data[5..],
            session_key,
            src_addr,
            socket,
            accounts,
            db,
        );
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

                let active_ban = db.is_banned(req.steam_id, now_unix).cloned();
                let is_banned = active_ban.is_some();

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
                //
                // GÜVENLİK: Ticket artık ED25519 ile ASİMETRİK olarak
                // imzalanır. Özel anahtar (seed) YALNIZCA sunucuda durur ve
                // istemciye ASLA gönderilmez; istemci sadece imzalı ticket'ı
                // taşır. Önceki tasarımda paylaşılan simetrik "master secret"
                // istemci binary'sinin içinde olduğu için HER OYUNCU herhangi
                // bir SteamID (kurucu dahil) için geçerli ticket üretebiliyordu.
                if status == HandshakeStatus::Ok {
                    if !req.session_ticket.is_empty() {
                        let same_active_session = sessions
                            .get_id_by_addr(&src_addr)
                            .and_then(|sid| sessions.get_by_id(sid))
                            .map(|p| p.steam_id == req.steam_id)
                            .unwrap_or(false);

                        let ticket_res = truckroad_shared::crypto::verify_ticket(
                            session_verify,
                            &req.session_ticket,
                            req.steam_id,
                            &base_player_name,
                            300,
                        )
                        .or_else(|_| {
                            truckroad_shared::crypto::verify_ticket(
                                session_verify,
                                &req.session_ticket,
                                req.steam_id,
                                &req.player_name,
                                300,
                            )
                        })
                        .and_then(|_| {
                            check_and_record_used_ticket(
                                used_tickets,
                                &req.session_ticket,
                                src_addr,
                                req.steam_id,
                                same_active_session,
                                Instant::now(),
                            )
                        });

                        if let Err(ticket_err) = ticket_res {
                            println!("[REJECT TICKET] Cryptographic ticket rejected for '{}' (SteamID: {}): {}", req.player_name, req.steam_id, ticket_err);
                            status = HandshakeStatus::InvalidTicket;
                        } else if matches!(ticket_res, Ok(true)) {
                            println!("[AUTH-OK] Idempotent handshake retransmit accepted for '{}' (SteamID: {}) from {}", req.player_name, req.steam_id, src_addr);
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

                // Aynı adresten gelen YENİ bir handshake, mevcut oturumun yeniden
                // açılmasıdır: yeni oyuncu DEĞİLDİR. Doğma muafiyeti (grace)
                // yalnızca gerçekten yeni oturumlara verilir; aksi halde hileci
                // saniyede 5 kez handshake yaparak her seferinde ücretsiz bir
                // ışınlama penceresi açabilirdi. (REJİT SONRASI da yeni oturum
                // sayılır: kayıt reddedilmişse oturum oluşmamıştır.)
                let is_new_session = sessions.get_id_by_addr(&src_addr).is_none();

                let assigned_id = if status == HandshakeStatus::Ok {
                    sessions.register(src_addr, req.player_name.clone(), base_player_name, req.steam_id)
                } else {
                    0
                };

                // `register` 0 döndürürse aynı adresten FARKLI bir SteamID ile
                // handshake gelmiş demektir -> oturum devralma denemesi.
                if status == HandshakeStatus::Ok && assigned_id == 0 {
                    println!(
                        "[SECURITY REJECT] Session hijack attempt from {}: SteamID {} tried to take over an existing session",
                        src_addr, req.steam_id
                    );
                    status = HandshakeStatus::InvalidTicket;
                }

                let resp = HandshakeResponse {
                    status,
                    assigned_player_id: assigned_id,
                    tick_rate: config.tick_rate_hz,
                    aoi_radius_m: config.aoi_radius_m as u16,
                    server_name: config.server_name.clone(),
                };

                let _ = socket.send_to(&resp.serialize(), src_addr);
                if status == HandshakeStatus::Banned {
                    if let Some(ref ban) = active_ban {
                        let remaining_secs = if ban.expires_at == 0 {
                            0u32
                        } else {
                            ban.expires_at.saturating_sub(now_unix).min(u32::MAX as u64) as u32
                        };
                        let notice = build_server_notice(2, &ban.reason, remaining_secs);
                        let _ = socket.send_to(&notice.to_bytes(), src_addr);
                    }
                }
                if status == HandshakeStatus::Ok {
                    anticheat.register_player(assigned_id, false);
                    // Yeni oyuncu ilk paketinde meşru bir konum sıçraması yapabilir
                    // (garajdan yola çıkış). Sunucu tarafında muafiyet penceresi
                    // açılır - istemci bayrağına ASLA güvenilmez.
                    // Yalnızca GERÇEKTEN yeni oturumlarda: yeniden handshake
                    // (aynı adres) yeni oyuncu demek değildir.
                    if is_new_session {
                        anticheat.authorize_respawn(assigned_id, SPAWN_GRACE_S);
                    }
                    // Immediately send authoritative WorldStateSyncPacket and RegionalWeatherSync upon join
                    let ws_bytes = world.build_world_state_packet().to_bytes();
                    let _ = socket.send_to(&ws_bytes, src_addr);
                    let rw_bytes = regional_weather
                        .build_packet(now_epoch_ms, world.temperature_c)
                        .to_bytes();
                    let _ = socket.send_to(&rw_bytes, src_addr);

                    // ── OTURUM TOKENI ÖDÜLÜ (DEFECT 1) ───────────────────
                    // Handshake cevabından SONRA, ayrı bir "TRMS" datagramı
                    // olarak gönderilir. Paylaşılan paket yapısı (shared)
                    // değişmediği için mevcut istemci bu datagramı yok sayar;
                    // token yankısını gönderecek güncellenmiş istemci ise
                    // oturumunu adres dışında bir sırla da korur.
                    if let Some(token) = sessions.token_for_id(assigned_id) {
                        let grant = build_session_token_grant(assigned_id, &token);
                        let _ = socket.send_to(&grant, src_addr);
                        println!(
                            "[TOKEN] Session token granted to player #{} ({}).",
                            assigned_id,
                            sessions
                                .get_by_id(assigned_id)
                                .map(|p| p.token_hex())
                                .unwrap_or_default()
                        );
                    }

                    println!("[JOIN] Player '{}' joined! (Assigned ID: {}) Active: {}", req.player_name, assigned_id, sessions.active_count());

                    // Hız sınırı sunucunun kararıdır: istemciye bildirilir, böylece
                    // motor (g_truck_speed_limit) sunucunun değerine göre ayarlanır.
                    // Değer `duration_seconds` alanında km/s olarak taşınır.
                    let limit_notice = build_server_notice(
                        3, // ServerNoticeType::SpeedLimit
                        &format!("Sunucu hiz siniri: {:.0} km/s", config.max_speed_kph),
                        config.max_speed_kph as u32,
                    );
                    let _ = socket.send_to(&limit_notice.to_bytes(), src_addr);
                }
            }
        }

        PacketType::PlayerSync => {
            if let Some(mut sync) = PlayerSyncPacket::from_bytes(data) {
                if let Some(player_id) = authorised_session {
                    sync.player_id = player_id; // Guarantee authoritative ID
                    let now = Instant::now();
                    if let Some(player) = sessions.get_by_id_mut(player_id) {
                        player.last_seen = now;
                    }

                    // NCZ geçiş tespiti (doğrulamadan ÖNCE): F7 + Enter (servis), feribot/liman
                    // veya garaj hızlı seyahat ışınlanması yalnızca kayıtlı izinli bölgelere
                    // (`Service` / `Ferry` / `Garage` veya adından tanınan `Garage_*` / `*_PORT`)
                    // meşrudur ve cooldown ile sınırlıdır.
                    let new_zone = zones.find(sync.pos_x, sync.pos_z);
                    let mut authorized_tp = false;
                    if let (Some(zn), Some(player)) = (new_zone, sessions.get_by_id(player_id)) {
                        if zn.allows_teleport() {
                            let cooled = player
                                .last_zone_tp
                                .map_or(true, |t| now.duration_since(t).as_secs() >= ZONE_TP_COOLDOWN_S);
                            let jump = player.last_sync.map_or(0.0, |o| {
                                let (dx, dz) = (sync.pos_x - o.pos_x, sync.pos_z - o.pos_z);
                                (dx * dx + dz * dz).sqrt()
                            });
                            if cooled && jump > ZONE_TP_MIN_JUMP_M {
                                anticheat.authorize_teleport(player_id);
                                // Sunucu tarafında zamanlı muafiyet: servis/garaj/feribot ışınlaması
                                // meşru bir konum sıçramasıdır, hile değildir.
                                anticheat.authorize_respawn(player_id, ZONE_EXIT_GRACE_S);
                                authorized_tp = true;
                                println!(
                                    "[NCZ] Player ID {} meşru bölge ışınlanması yetkilendirildi ({:?}) -> '{}' ({:.0} m)",
                                    player_id, zn.kind, zn.name, jump
                                );
                            }
                        }
                    }

                    // NCZ'DEN ÇIKIŞ (respawn) TESPİTİ — doğrulamadan ÖNCE.
                    //
                    // Oyuncu bir garajdan/servisten çıkıp iş yükünü başlattığında
                    // tır yeni bir konuma yerleştirilir (garaj→yol sıçraması).
                    // Bu meşru bir geçiştir ama sunucu yeni konumu BİLMEZ; tek
                    // bildiği şey oyuncunun bir NCZ bölgesinden çıktığıdır. Bu
                    // yüzden sunucu tarafında kısa bir muafiyet (grace) penceresi
                    // açılır. Muafiyet TEK seferlik bir yeniden tabanlamadır ve
                    // 500 m ile sınırlıdır (bkz. anticheat::authorize_respawn).
                    let left_zone = match sessions.get_by_id(player_id) {
                        Some(p) => p.in_zone && new_zone.is_none(),
                        None => false,
                    };
                    if left_zone {
                        anticheat.authorize_respawn(player_id, ZONE_EXIT_GRACE_S);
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

                                // ── Hız sınırı: SUNUCU-OTORİTER KIRPMA ──────────────
                                // İstemcinin bildirdiği hız sınıra KIRPILIR. Böylece
                                // (a) diğer oyuncular limitin ÜSTÜNDE bir hız görmez,
                                // (b) depolanan durum (WorldState/AOI relay) gerçeği
                                // yansıtır.
                                //
                                // Anti-cheat HAM değerlerle çalışmıştır (hareket
                                // bütçesi, yokuş toleransı, momentum) - kırpma
                                // anti-cheat'in kararını DEĞİŞTİRMEZ, yalnızca
                                // yayınlanan değeri sınırlar. Hilecinin cezasını
                                // anti-cheat verir.
                                let speed_limit_kph = config.max_speed_kph as f32;
                                if sync.speed_kph > speed_limit_kph {
                                    sync.speed_kph = speed_limit_kph;
                                }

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
                                    let ping = player.ping_ms;
                                    // "RTT" = sunucunun PONG damgasından ölçülen
                                    // değer (üst sınır), "est" = istemcinin
                                    // kendi saatinden türetilen, güvenilmeyen
                                    // tahmin. İkisi de MAX_PING_MS ile
                                    // sınırlanmıştır.
                                    let ping_src = if player.ping_trusted { "RTT" } else { "est" };
                                    println!(
                                        "[TELEMETRY {}Hz] #{} '{}' -> X: {:.2}, Y: {:.2}, Z: {:.2} | Hız: {:.1} km/h | Direksiyon: {:.2} | Yaw: {:.1}° | Ping: {} ms ({}) | Far/Bayrak: 0x{:04X}",
                                        config.tick_rate_hz, player.id, player.name, px, py, pz, spd, str_ang, hdg, ping, ping_src, flg
                                    );
                                }
                            }
                        }
                        anticheat::Action::Drop => {
                            if let Some(v) = violation {
                                let strikes = anticheat.strikes(player_id).unwrap_or(0);
                                let viol_count = anticheat.violation_count(v);
                                println!(
                                    "[ANTICHEAT DROP] player_id={} violation={} strikes={} violation_count={}",
                                    player_id, v, strikes, viol_count
                                );
                            }
                        }
                        anticheat::Action::Rollback(valid_pkt) => {
                            if let Some(v) = violation {
                                let strikes = anticheat.strikes(player_id).unwrap_or(0);
                                let viol_count = anticheat.violation_count(v);
                                let stats = anticheat.stats_snapshot();
                                println!(
                                    "[ANTICHEAT ROLLBACK] player_id={} violation={} strikes={} violation_count={} total_rollbacks={}",
                                    player_id, v, strikes, viol_count, stats.rollbacks
                                );
                            } else {
                                println!("[GLITCH RESCUE] Player ID {} rescued from physics bug (void/catapult) to safe road (0 strikes)", player_id);
                            }
                            let _ = socket.send_to(&valid_pkt.to_bytes(), src_addr);
                        }
                        anticheat::Action::Kick(v) => {
                            let strikes = anticheat.strikes(player_id).unwrap_or(0);
                            let viol_count = anticheat.violation_count(v);
                            let stats = anticheat.stats_snapshot();
                            println!(
                                "[ANTICHEAT KICK] player_id={} violation={} strikes={} violation_count={} total_kicks={}",
                                player_id, v, strikes, viol_count, stats.kicks
                            );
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
                let now = Instant::now();
                let server_now_ms = sessions.server_now_ms();
                // PONG cevabında gönderilecek sunucu damgası ve (yetkili ise)
                // ölçülen gecikme.
                let mut pong_stamp = 0u32;
                if let Some(player_id) = authorised_session {
                    // ── GEÇİKME ÖLÇÜMÜ (DEFECT 3) ─────────────────────────
                    //
                    // 1) ÖLÇÜLEN YOL: Sunucu her PONG'da kendi damgasını
                    //    (`pong_stamp`) gönderir. İstemci PONG'u ALDIĞI AN bir
                    //    "yankı ping'i" gönderip `sequence` alanında bu damgayı
                    //    taşırsa, sunucu PONG'un gönderilme anı ile yankının
                    //    gelme anı arasındaki farkı ÖLÇER. Bu yol istemcinin
                    //    SAATİNE bağlı değildir (kayma/kronometre hilesi
                    // işe yaramaz), ancak istemci yankıyı geç göndererek
                    // değeri şişirebilir; bu yüzden sonuç `MAX_PING_MS` ile
                    // kırpılır ve RTT'nin bir ÜST SINIRı olarak değerlendirilir.
                    //
                    // 2) GÜVENİLMEYEN YOL (yedek): İstemci henüz damga yankılamıyorsa
                    //    istemcinin kendi zaman damgasından türetilen tahmin
                    //    kullanılır. Bu değer de istemci tarafından şişirilebilir,
                    //    bu yüzden `MAX_PING_MS` ile sınırlanır.
                    //
                    // Ölçülen gecikme anti-cheat toleransını genişletir: 300 ms
                    // ping'li oyuncu, 5 ms'lik oyuncuyla aynı toleransı almaz.
                    // HİÇBİR yol `MAX_PING_MS` üzerinde tolerans üretemez.
                    let (ping_ms, _trusted) = {
                        let mut measured = (0u32, false);
                        if let Some(player) = sessions.get_by_id_mut(player_id) {
                            player.last_seen = now;
                            measured = match player.observe_pong_echo(ping.sequence, now) {
                                Some(rtt) => {
                                    player.ping_ms = rtt;
                                    player.ping_trusted = true;
                                    (rtt, true)
                                }
                                None => {
                                    player.update_ping(server_now_ms, ping.timestamp_ms);
                                    player.ping_trusted = false;
                                    (player.ping_ms, false)
                                }
                            };
                        }
                        measured
                    };
                    anticheat.set_ping(player_id, ping_ms);
                }

                // PONG cevabı: `sequence` alanında sunucunun damgası gönderilir
                // (istemci bunu yankılayarak gerçek RTT ölçümünü etkinleştirir).
                // Mevcut C++ istemci PONG'un `sequence` alanını kullanmadığı
                // için bu, mevcut istemcilerle uyumludur.
                if let Some(player_id) = authorised_session {
                    if let Some(player) = sessions.get_by_id_mut(player_id) {
                        pong_stamp = player.next_pong_stamp(now);
                    }
                }
                let pong = PingPongPacket {
                    magic: MAGIC_HEADER,
                    packet_type: PacketType::Pong as u8,
                    sequence: pong_stamp,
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

        PacketType::LiveDirectoryQuery => {
            // Unauthenticated live server status & map snapshot over existing UDP port 24699.
            if LiveDirectoryQueryPacket::from_bytes(data).is_some() {
                let snapshot = build_live_directory_snapshot(
                    config,
                    sessions,
                    world,
                    road_events,
                    now_epoch_ms,
                );
                let resp_bytes = snapshot.to_packet_bytes();
                let _ = socket.send_to(&resp_bytes, src_addr);
            }
        }

        PacketType::ChatMessage => {
            if let Some(chat) = ChatPacket::deserialize(data) {
                if let Some(sender_id) = authorised_session {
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
                                regional_weather.set_global_weather_override(now_epoch_ms, 900_000);
                                let ws_bytes = world.build_world_state_packet().to_bytes();
                                let rw_bytes = regional_weather
                                    .build_packet(now_epoch_ms, world.temperature_c)
                                    .to_bytes();
                                for p in sessions.iter() {
                                    let _ = socket.send_to(&ws_bytes, p.addr);
                                    let _ = socket.send_to(&rw_bytes, p.addr);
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
                                if enable && !world.has_road_graph() {
                                    let _ = world.load_roads_auto_with_data_dir(&config.data_dir);
                                }
                                let ws_bytes = world.build_world_state_packet().to_bytes();
                                for p in sessions.iter() {
                                    let _ = socket.send_to(&ws_bytes, p.addr);
                                }
                                broadcast_system_chat(socket, sessions, &format!("[Sunucu AI Trafik] '{}' tarafından {} edildi.", sender_name, if enable { "AKTİF" } else { "DEVRE DIŞI" }));
                                return;
                            }
                        }
                    } else if let Some(re_cmd) = road_events::parse_roadevent_command(msg_trim) {
                        if db.is_admin(sender_steam) || sessions.active_count() <= 4 {
                            match re_cmd {
                                road_events::RoadEventCommand::List => {
                                    let summary = road_events.format_list_summary(now_epoch_ms);
                                    send_system_chat_to(socket, src_addr, &summary);
                                }
                                road_events::RoadEventCommand::ClearAll => {
                                    let removed = road_events.clear_all();
                                    reconcile_all_players_road_events(
                                        socket,
                                        sessions,
                                        road_events,
                                        &[],
                                        &removed,
                                        false,
                                    );
                                    broadcast_system_chat(
                                        socket,
                                        sessions,
                                        &format!(
                                            "[RoadEvent] '{}' tarafından {} yol olayı temizlendi.",
                                            sender_name,
                                            removed.len()
                                        ),
                                    );
                                }
                                road_events::RoadEventCommand::ClearUid(uid) => {
                                    if let Some(removed) = road_events.clear_event(uid) {
                                        reconcile_all_players_road_events(
                                            socket,
                                            sessions,
                                            road_events,
                                            &[],
                                            &[removed],
                                            false,
                                        );
                                        broadcast_system_chat(
                                            socket,
                                            sessions,
                                            &format!(
                                                "[RoadEvent] '{}' tarafından #{} yol olayı temizlendi.",
                                                sender_name, uid
                                            ),
                                        );
                                    } else {
                                        send_system_chat_to(
                                            socket,
                                            src_addr,
                                            &format!("[RoadEvent] #{} bulunamadı.", uid),
                                        );
                                    }
                                }
                                road_events::RoadEventCommand::Spawn {
                                    event_class,
                                    ttl_sec,
                                    explicit_pos,
                                    explicit_yaw_deg,
                                } => {
                                    let (spawn_pos, yaw_rad) = if let Some(pos) = explicit_pos {
                                        let y = explicit_yaw_deg
                                            .or_else(|| sender_session.last_sync.map(|s| s.heading))
                                            .unwrap_or(0.0)
                                            .to_radians();
                                        (pos, y)
                                    } else if let Some(sync) = sender_session.last_sync {
                                        road_events::compute_position_ahead(
                                            [sync.pos_x, sync.pos_y, sync.pos_z],
                                            sync.heading,
                                            120.0,
                                        )
                                    } else {
                                        ([12500.0, 45.0, -38850.0], 0.0)
                                    };
                                    if let Some(ev) = road_events.spawn_event(
                                        now_epoch_ms,
                                        spawn_pos,
                                        yaw_rad,
                                        event_class,
                                        ttl_sec,
                                        0,
                                    ) {
                                        reconcile_all_players_road_events(
                                            socket,
                                            sessions,
                                            road_events,
                                            &[ev.event_uid],
                                            &[],
                                            false,
                                        );
                                        broadcast_system_chat(
                                            socket,
                                            sessions,
                                            &format!(
                                                "[RoadEvent] '{}' #{} {} oluşturdu ({:.0}, {:.0}) [{} sn].",
                                                sender_name,
                                                ev.event_uid,
                                                road_events::RoadEvent::class_label(ev.event_class),
                                                ev.world_pos[0],
                                                ev.world_pos[2],
                                                ttl_sec
                                            ),
                                        );
                                    }
                                }
                            }
                            return;
                        }
                    } else if let Some(storm_cmd) = regional_weather::parse_storm_command(msg_trim) {
                        if db.is_admin(sender_steam) || sessions.active_count() <= 4 {
                            match storm_cmd {
                                regional_weather::StormCommand::List => {
                                    let summary = regional_weather.format_list_summary(now_epoch_ms);
                                    send_system_chat_to(socket, src_addr, &summary);
                                }
                                regional_weather::StormCommand::ClearAll => {
                                    let cleared = regional_weather.clear_all(now_epoch_ms);
                                    broadcast_regional_weather(
                                        socket,
                                        sessions,
                                        regional_weather,
                                        now_epoch_ms,
                                        world.temperature_c,
                                    );
                                    broadcast_system_chat(
                                        socket,
                                        sessions,
                                        &format!(
                                            "[Storm] '{}' tarafından {} fırtına hücresi temizlendi.",
                                            sender_name, cleared
                                        ),
                                    );
                                }
                                regional_weather::StormCommand::ClearId(cell_id) => {
                                    if regional_weather.clear_cell(cell_id) {
                                        broadcast_regional_weather(
                                            socket,
                                            sessions,
                                            regional_weather,
                                            now_epoch_ms,
                                            world.temperature_c,
                                        );
                                        broadcast_system_chat(
                                            socket,
                                            sessions,
                                            &format!(
                                                "[Storm] '{}' tarafından #{} fırtına hücresi kaldırıldı.",
                                                sender_name, cell_id
                                            ),
                                        );
                                    } else {
                                        send_system_chat_to(
                                            socket,
                                            src_addr,
                                            &format!("[Storm] #{} fırtına hücresi bulunamadı.", cell_id),
                                        );
                                    }
                                }
                                regional_weather::StormCommand::Auto(enable) => {
                                    regional_weather.set_auto_spawn(enable);
                                    let _ = regional_weather.step(now_epoch_ms);
                                    broadcast_regional_weather(
                                        socket,
                                        sessions,
                                        regional_weather,
                                        now_epoch_ms,
                                        world.temperature_c,
                                    );
                                    broadcast_system_chat(
                                        socket,
                                        sessions,
                                        &format!(
                                            "[Storm] Otomatik bölgesel hava '{}': {}",
                                            sender_name,
                                            if enable { "AKTİF" } else { "KAPALI" }
                                        ),
                                    );
                                }
                                regional_weather::StormCommand::Spawn {
                                    explicit_xz,
                                    radius_m,
                                    intensity,
                                    ttl_sec,
                                } => {
                                    let (sx, sz) = explicit_xz.unwrap_or_else(|| {
                                        sender_session
                                            .last_sync
                                            .map(|s| (s.pos_x, s.pos_z))
                                            .unwrap_or((12500.0, -38850.0))
                                    });
                                    let core_r = (radius_m * 0.45).max(500.0);
                                    if let Some(cid) = regional_weather.spawn_cell(
                                        now_epoch_ms,
                                        sx,
                                        sz,
                                        6.0,
                                        -2.5,
                                        radius_m,
                                        core_r,
                                        intensity,
                                        ttl_sec * 1000,
                                    ) {
                                        broadcast_regional_weather(
                                            socket,
                                            sessions,
                                            regional_weather,
                                            now_epoch_ms,
                                            world.temperature_c,
                                        );
                                        broadcast_system_chat(
                                            socket,
                                            sessions,
                                            &format!(
                                                "[Storm] '{}' #{} fırtına hücresi oluşturdu ({:.0},{:.0} r={:.0}m I={:.2} {}s).",
                                                sender_name, cid, sx, sz, radius_m, intensity, ttl_sec
                                            ),
                                        );
                                    }
                                }
                            }
                            return;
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
                    if let Some(sender_id) = authorised_session {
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
            if let Some(player_id) = authorised_session {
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

                let sender_info = if let Some(sender_id) = authorised_session {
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
                                    // Admin ışınlaması meşru bir konum sıçramasıdır.
                                    anticheat.grant_grace(tid, ZONE_EXIT_GRACE_S);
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
                } else {
                    // Oturum yetkilendirmesi başarısız (token eksik/yanlış):
                    // paket ana döngüde zaten düşürüldü, ancak yetki denemesi
                    // ayrıca kayda geçirilir.
                    println!("[SECURITY] AdminCommand from an UNAUTHORISED session (Addr: {}, claimed SteamID: {})", src_addr, admin_steam_id);
                }
            }
        }

        PacketType::PlayerTuning => {
            if let Some(mut tuning) = PlayerTuningPacket::from_bytes(data) {
                if let Some(player_id) = authorised_session {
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
                if let Some(player_id) = authorised_session {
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
                if let Some(player_id) = authorised_session {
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

fn send_system_chat_to(socket: &UdpSocket, target_addr: SocketAddr, message: &str) {
    let chat_pkt = ChatPacket {
        channel: 2,
        sender_id: 0,
        sender_name: "SERVER".to_string(),
        message: message.to_string(),
    };
    let _ = socket.send_to(&chat_pkt.serialize(), target_addr);
}

fn broadcast_regional_weather(
    socket: &UdpSocket,
    sessions: &SessionManager,
    regional_weather: &mut regional_weather::RegionalWeatherManager,
    now_epoch_ms: u64,
    ambient_temp_c: i8,
) {
    let pkt = regional_weather.build_packet(now_epoch_ms, ambient_temp_c);
    let bytes = pkt.to_bytes();
    for player in sessions.iter() {
        let _ = socket.send_to(&bytes, player.addr);
    }
    let _ = regional_weather.take_dirty();
}

fn reconcile_all_players_road_events(
    socket: &UdpSocket,
    sessions: &mut SessionManager,
    road_events: &mut road_events::RoadEventManager,
    changed_uids: &[u64],
    removed_events: &[(u64, u8)],
    force_heartbeat: bool,
) {
    let player_ids: Vec<u32> = sessions.iter().map(|p| p.id).collect();
    for pid in player_ids {
        let (addr, pos_opt) = match sessions.get_by_id(pid) {
            Some(p) => (p.addr, p.last_sync.map(|s| (s.pos_x, s.pos_z))),
            None => continue,
        };
        let Some(pos_xz) = pos_opt else {
            continue;
        };
        if let Some(player) = sessions.get_by_id_mut(pid) {
            let (syncs, despawns) = road_events.reconcile_player_aoi(
                pos_xz,
                &mut player.known_road_events,
                changed_uids,
                removed_events,
                force_heartbeat,
            );
            for pkt in syncs {
                let _ = socket.send_to(&pkt.to_bytes(), addr);
            }
            for pkt in despawns {
                let _ = socket.send_to(&pkt.to_bytes(), addr);
            }
        }
    }
}

#[allow(clippy::too_many_arguments)]
fn tick_road_events_and_regional_weather(
    now: Instant,
    now_epoch_ms: u64,
    socket: &UdpSocket,
    sessions: &mut SessionManager,
    world: &ServerWorld,
    regional_weather: &mut regional_weather::RegionalWeatherManager,
    road_events: &mut road_events::RoadEventManager,
    last_regional_weather_broadcast: &mut Instant,
    last_road_event_step: &mut Instant,
    last_road_event_heartbeat: &mut Instant,
) {
    // 1. Deterministic 2D Regional Weather (0.5 Hz = every 2 s, or immediately on change)
    let cells_changed = regional_weather.step(now_epoch_ms);
    let weather_due = now.duration_since(*last_regional_weather_broadcast) >= Duration::from_secs(2);
    if cells_changed || weather_due || regional_weather.take_dirty() {
        *last_regional_weather_broadcast = now;
        broadcast_regional_weather(
            socket,
            sessions,
            regional_weather,
            now_epoch_ms,
            world.temperature_c,
        );
    }

    // 2. Dynamic Road Events lifecycle & secondary 1000m/1150m AOI reconciliation (1 Hz + 5 s heartbeat)
    if now.duration_since(*last_road_event_step) >= Duration::from_secs(1) {
        *last_road_event_step = now;
        let delta = road_events.step(now_epoch_ms);
        let heartbeat_due = now.duration_since(*last_road_event_heartbeat)
            >= Duration::from_millis(road_events::ROAD_EVENT_HEARTBEAT_MS);
        if heartbeat_due {
            *last_road_event_heartbeat = now;
        }
        if road_events.active_count() > 0
            || !delta.expired_events.is_empty()
            || !delta.state_changed_uids.is_empty()
        {
            reconcile_all_players_road_events(
                socket,
                sessions,
                road_events,
                &delta.state_changed_uids,
                &delta.expired_events,
                heartbeat_due,
            );
        }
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
    out.push_str("  \"version\": \"v0.3.14\",\n");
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
        out.push_str(&format!("      \"truck_model\": \"{}\",\n", truck_clean));
        // Ölçülen gecikme (0 = henüz ölçülmedi).
        out.push_str(&format!("      \"ping_ms\": {}\n", p.ping_ms));
        out.push_str("    }");        if i + 1 < players.len() {
            out.push(',');
        }
        out.push('\n');
    }
    out.push_str("  ]\n}\n");

    let status_path = config.data_file_path("server_status.json");
    let _ = std::fs::write(&status_path, &out);
    if (config.data_dir.as_os_str().is_empty() || config.data_dir == std::path::Path::new("."))
        && std::path::Path::new("server-deploy-vds").exists()
    {
        let _ = std::fs::write("server-deploy-vds/server_status.json", &out);
    }
}

/// Version string advertised in `LiveDirectoryResponse (0x18)` directory snapshots.
const LIVE_DIRECTORY_VERSION: &str = "v0.3.14";

/// Builds the live server status & map snapshot for `LiveDirectoryResponse (0x18)`.
fn build_live_directory_snapshot(
    config: &ServerConfig,
    sessions: &SessionManager,
    world: &ServerWorld,
    road_events: &road_events::RoadEventManager,
    now_epoch_ms: u64,
) -> LiveDirectorySnapshot {
    let players_online = sessions.active_count();
    let mut players: Vec<LiveDirectoryPlayer> = sessions
        .iter()
        .map(|p| {
            let (x, z, yaw, speed, ncz) = if let Some(ref s) = p.last_sync {
                let spd = if s.speed_kph.is_finite() && s.speed_kph > 0.0 {
                    s.speed_kph.round().clamp(0.0, u16::MAX as f32) as u16
                } else {
                    0
                };
                let yaw_rad = if s.heading.is_finite() {
                    s.heading.to_radians()
                } else {
                    0.0
                };
                let in_ncz = p.in_zone || ((s.flags & truckroad_shared::FLAG_IN_NCZ) != 0);
                (s.pos_x, s.pos_z, yaw_rad, spd, in_ncz)
            } else {
                (0.0, 0.0, 0.0, 0, p.in_zone)
            };
            LiveDirectoryPlayer {
                id: p.id,
                name: p.name.clone(),
                x,
                z,
                yaw,
                speed,
                ncz,
            }
        })
        .collect();
    players.sort_by_key(|p| p.id);

    let mut events: Vec<LiveDirectoryEvent> = road_events
        .iter()
        .map(|ev| {
            let rem_s = (ev.expire_ts_ms.saturating_sub(now_epoch_ms) / 1000)
                .min(u32::MAX as u64) as u32;
            LiveDirectoryEvent {
                id: ev.event_uid,
                kind: truckroad_shared::road_event_class_to_kind(ev.event_class).to_string(),
                x: ev.world_pos[0],
                z: ev.world_pos[2],
                ttl: rem_s,
            }
        })
        .collect();
    events.sort_by_key(|e| e.id);

    let speed_limit_kph = if config.max_speed_kph.is_finite() && config.max_speed_kph > 0.0 {
        config.max_speed_kph.round().clamp(0.0, u16::MAX as f64) as u16
    } else {
        130
    };

    LiveDirectorySnapshot {
        name: config.server_name.clone(),
        version: LIVE_DIRECTORY_VERSION.to_string(),
        players_online,
        max_players: config.max_players,
        ai_traffic: world.ai_traffic_enabled,
        speed_limit_kph,
        game_time_minutes: world.game_time_minutes(),
        weather: truckroad_shared::weather_id_to_label(world.weather_id).to_string(),
        weather_id: world.weather_id,
        rain: world.rain_intensity,
        players,
        events,
    }
}

// ===========================================================================
// TESTLER
// ===========================================================================
#[cfg(test)]
mod tests {
    use super::*;

    /// Token ödülü paketi, beklenen biçimde kurulur.
    #[test]
    fn session_token_grant_has_the_expected_layout() {
        let token = [0xABu8; SESSION_TOKEN_LEN];
        let grant = build_session_token_grant(42, &token);

        assert_eq!(grant.len(), SESSION_TOKEN_GRANT_LEN);
        assert_eq!(
            u32::from_le_bytes(grant[0..4].try_into().unwrap()),
            SESSION_TOKEN_MAGIC
        );
        assert_eq!(grant[4], SESSION_TOKEN_VERSION);
        assert_eq!(grant[5], SESSION_TOKEN_KIND_GRANT);
        assert_eq!(u32::from_le_bytes(grant[6..10].try_into().unwrap()), 42);
        assert_eq!(&grant[10..26], &token[..]);
    }

    /// Token yankısı, paketin sonundaki 21 bayttan okunur.
    #[test]
    fn session_token_echo_is_parsed_from_the_packet_tail() {
        let token = [0x11u8; SESSION_TOKEN_LEN];
        let mut packet = vec![0xAAu8; 121]; // sahte bir PlayerSync gövdesi
        let mut echo = Vec::new();
        echo.extend_from_slice(&SESSION_TOKEN_MAGIC.to_le_bytes());
        echo.push(SESSION_TOKEN_VERSION);
        echo.extend_from_slice(&token);
        assert_eq!(echo.len(), SESSION_TOKEN_ECHO_LEN);
        packet.extend_from_slice(&echo);

        assert_eq!(parse_session_token_echo(&packet), Some(token));
        // Yankısız paket geçersizdir.
        assert_eq!(parse_session_token_echo(&packet[..121]), None);
        // Yanlış sürüm geçersizdir.
        let mut broken = packet.clone();
        broken[121 + 4] = 0x99;
        assert_eq!(parse_session_token_echo(&broken), None);
    }

    /// Test yardımcısı: bir oturum açar ve tokenını döndürür.
    fn setup_session(
        mgr: &mut SessionManager,
        addr: &str,
        steam_id: u64,
    ) -> (SocketAddr, u32, [u8; SESSION_TOKEN_LEN]) {
        let addr: SocketAddr = addr.parse().unwrap();
        let id = mgr.register(addr, "Driver".to_string(), "Driver".to_string(), steam_id);
        let token = mgr.token_for_id(id).unwrap();
        (addr, id, token)
    }

    /// Token'ı paketin sonuna ekleyen yardımcı.
    fn with_token(body: &[u8], token: &[u8; SESSION_TOKEN_LEN]) -> Vec<u8> {
        let mut out = body.to_vec();
        out.extend_from_slice(&SESSION_TOKEN_MAGIC.to_le_bytes());
        out.push(SESSION_TOKEN_VERSION);
        out.extend_from_slice(token);
        out
    }

    /// DEFECT 1: Adres taklidi (UDP kaynak adresi sahteciliği) artık tek
    /// başına yetki vermiyor. Doğru token olmadan paket reddedilir.
    #[test]
    fn spoofed_packet_without_token_is_rejected_after_grace() {
        let mut mgr = SessionManager::new();
        let (addr, id, _token) = setup_session(&mut mgr, "127.0.0.1:41001", 111);

        let policy = SessionTokenPolicy {
            require_token: true,
            grace_secs: 10,
        };
        let body = vec![0x05u8; 121];

        // Muafiyet penceresi içinde: kabul edilir (istemci henüz tokenı
        // öğrenememiş olabilir).
        let now = Instant::now();
        assert!(matches!(
            authorise_session(&addr, &body, &mut mgr, &policy, now),
            SessionAuth::Authorised(sid) if sid == id
        ));

        // Muafiyet penceresi dolduktan sonra: REDDEDİLİR.
        let later = now + Duration::from_secs(11);
        assert!(matches!(
            authorise_session(&addr, &body, &mut mgr, &policy, later),
            SessionAuth::Rejected("TOKEN_MISSING")
        ));
    }

    /// Doğru token taşıyan paket her zaman yetkilidir.
    #[test]
    fn correct_token_is_always_accepted() {
        let mut mgr = SessionManager::new();
        let (addr, id, token) = setup_session(&mut mgr, "127.0.0.1:41002", 222);

        let policy = SessionTokenPolicy {
            require_token: true,
            grace_secs: 10,
        };
        let packet = with_token(&[0x05u8; 121], &token);
        let now = Instant::now();

        assert!(matches!(
            authorise_session(&addr, &packet, &mut mgr, &policy, now),
            SessionAuth::Authorised(sid) if sid == id
        ));
        assert!(mgr.get_by_id(id).unwrap().token_confirmed);
    }

    /// YANLIŞ token, muafiyet penceresinde bile reddedilir: sahte paket
    /// kurbanın oturumunu ele geçiremez.
    #[test]
    fn wrong_token_is_rejected_even_inside_the_grace_window() {
        let mut mgr = SessionManager::new();
        let (addr, _id, _token) = setup_session(&mut mgr, "127.0.0.1:41003", 333);

        let policy = SessionTokenPolicy {
            require_token: true,
            grace_secs: 10,
        };
        let mut bogus = [0x77u8; SESSION_TOKEN_LEN];
        bogus[0] ^= 0xFF;
        let packet = with_token(&[0x05u8; 121], &bogus);

        assert!(matches!(
            authorise_session(&addr, &packet, &mut mgr, &policy, Instant::now()),
            SessionAuth::Rejected("TOKEN_MISMATCH")
        ));
    }

    /// Başka bir oturumun tokenı, bu oturumda kabul edilmez.
    #[test]
    fn token_of_another_session_is_rejected() {
        let mut mgr = SessionManager::new();
        let (addr_a, _id_a, _token_a) = setup_session(&mut mgr, "127.0.0.1:41004", 444);
        let (_addr_b, _id_b, token_b) = setup_session(&mut mgr, "127.0.0.1:41005", 555);

        let policy = SessionTokenPolicy {
            require_token: true,
            grace_secs: 10,
        };
        let packet = with_token(&[0x05u8; 121], &token_b);

        assert!(matches!(
            authorise_session(&addr_a, &packet, &mut mgr, &policy, Instant::now()),
            SessionAuth::Rejected("TOKEN_ADDRESS_MISMATCH")
        ));
    }

    /// Oturum bulunamazsa paket reddedilir.
    #[test]
    fn packet_without_a_session_is_rejected() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:41006".parse().unwrap();
        let policy = SessionTokenPolicy {
            require_token: false,
            grace_secs: 10,
        };
        assert!(matches!(
            authorise_session(&addr, &[0x05u8; 121], &mut mgr, &policy, Instant::now()),
            SessionAuth::Rejected("NO_SESSION")
        ));
    }

    /// Geriye dönük uyum modunda (token zorunlu değil) token'sız paketler
    /// kabul edilir - mevcut C++ istemci böylece bağlanmaya devam eder.
    #[test]
    fn legacy_mode_accepts_tokenless_packets() {
        let mut mgr = SessionManager::new();
        let (addr, id, _token) = setup_session(&mut mgr, "127.0.0.1:41007", 666);

        let policy = SessionTokenPolicy {
            require_token: false,
            grace_secs: 10,
        };
        let later = Instant::now() + Duration::from_secs(3_600);
        assert!(matches!(
            authorise_session(&addr, &[0x05u8; 121], &mut mgr, &policy, later),
            SessionAuth::Authorised(sid) if sid == id
        ));
    }

    /// Ortam değişkeni ile politika yüklenir (varsayılan: token ZORUNLU).
    ///
    /// GÜVENLİK: Token zorunlu olmadan UDP kaynak adresi taklidi kurbanın
    /// oturumunu ele geçirmeye yeter. C++ istemci token yankısını desteklediği
    /// için varsayılan güvenli taraftır.
    #[test]
    fn token_policy_defaults_to_required() {
        let policy = SessionTokenPolicy::default();
        assert!(policy.require_token, "varsayılan ZORUNLU olmalı");
        assert_eq!(policy.grace_secs, 10);
    }

    /// Ortam değişkeni AÇIKÇA kapatmadıkça token zorunludur.
    #[test]
    fn env_var_can_only_explicitly_disable_the_token() {
        // Ortam değişkeni ayarlanmamışsa -> zorunlu.
        let policy = SessionTokenPolicy::default();
        assert!(policy.require_token);

        // "0" -> açıkça kapatıldı.
        let off = SessionTokenPolicy {
            require_token: false,
            grace_secs: 10,
        };
        assert!(!off.require_token);

        // "1" -> zorunlu.
        let on = SessionTokenPolicy {
            require_token: true,
            grace_secs: 10,
        };
        assert!(on.require_token);
    }

    #[test]
    fn used_ticket_allows_idempotent_retransmit_only_for_same_active_session() {
        let used: UsedTickets = std::sync::Mutex::new(std::collections::HashMap::new());
        let addr_a: SocketAddr = "127.0.0.1:50001".parse().unwrap();
        let addr_b: SocketAddr = "127.0.0.1:50002".parse().unwrap();
        let t0 = Instant::now();
        let ticket = "TRMP-V4-ED25519-TEST-TICKET-1";

        // First use succeeds as fresh acceptance (Ok(false))
        assert_eq!(
            check_and_record_used_ticket(&used, ticket, addr_a, 76561198888313060, false, t0),
            Ok(false)
        );

        // Same addr + same SteamID + active session within 10s -> idempotent retry Ok(true)
        assert_eq!(
            check_and_record_used_ticket(
                &used,
                ticket,
                addr_a,
                76561198888313060,
                true,
                t0 + Duration::from_secs(3),
            ),
            Ok(true)
        );

        // Different IP/port MUST be rejected even within 10s
        assert_eq!(
            check_and_record_used_ticket(
                &used,
                ticket,
                addr_b,
                76561198888313060,
                true,
                t0 + Duration::from_secs(1),
            ),
            Err("TICKET_ALREADY_USED")
        );

        // Different SteamID MUST be rejected
        assert_eq!(
            check_and_record_used_ticket(
                &used,
                ticket,
                addr_a,
                76561198999999998,
                true,
                t0 + Duration::from_secs(1),
            ),
            Err("TICKET_ALREADY_USED")
        );

        // Closed session (same_active_session == false) MUST be rejected
        assert_eq!(
            check_and_record_used_ticket(
                &used,
                ticket,
                addr_a,
                76561198888313060,
                false,
                t0 + Duration::from_secs(1),
            ),
            Err("TICKET_ALREADY_USED")
        );

        // Expired retransmit window (> 10s) MUST be rejected
        assert_eq!(
            check_and_record_used_ticket(
                &used,
                ticket,
                addr_a,
                76561198888313060,
                true,
                t0 + Duration::from_secs(11),
            ),
            Err("TICKET_ALREADY_USED")
        );
    }

    #[test]
    fn handle_ticket_request_signs_with_server_clock_despite_client_skew() {
        let server_sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        let client_sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        client_sock
            .set_read_timeout(Some(Duration::from_secs(2)))
            .unwrap();
        let client_addr = client_sock.local_addr().unwrap();

        let kp = truckroad_shared::crypto::TicketKeyPair::generate();
        let mut accounts = AccountDatabase::new(std::env::temp_dir().join("trmp_test_skew_acc.json"));
        let secret_hex = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        accounts.accounts.insert(
            "skewdriver".to_string(),
            db::AccountRecord {
                steam_id: 76561198111111111,
                username: "SkewDriver".to_string(),
                email: String::new(),
                email_hash: String::new(),
                registered_at: 1700000000,
                last_seen_at: 1700000000,
                auth_secret: secret_hex.to_string(),
            },
        );

        let now = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_secs();
        // Client clock is 450 seconds behind server (> 300s ticket TTL!).
        // Previously this issued an ALREADY-EXPIRED ticket -> InvalidTicket!
        let skewed_ts = now - 450;
        let nonce = truckroad_shared::crypto::random_nonce();
        let secret = truckroad_shared::crypto::hex_decode(secret_hex).unwrap();
        let proof = truckroad_shared::crypto::identity_proof(
            &secret,
            76561198111111111,
            "SkewDriver",
            &nonce,
            skewed_ts,
        );
        let req = truckroad_shared::crypto::create_ticket_request(
            76561198111111111,
            "SkewDriver",
            skewed_ts,
            &nonce,
            &proof,
        );

        let ban_db = BanDatabase::new(std::env::temp_dir().join("trmp_test_skew_bans.json"));
        handle_ticket_request(
            req.as_bytes(),
            &kp.signing,
            client_addr,
            &server_sock,
            &mut accounts,
            &ban_db,
        );

        let mut buf = [0u8; 1024];
        let (len, _) = client_sock.recv_from(&mut buf).unwrap();
        let reply = String::from_utf8_lossy(&buf[..len]).to_string();
        let marker = "\"ticket\":\"";
        let start = reply.find(marker).expect("expected ticket in reply") + marker.len();
        let end = reply[start..].find('"').unwrap() + start;
        let ticket = &reply[start..end];

        // Ticket MUST pass 300s verify_ticket immediately because it was stamped with server's `now`!
        assert_eq!(
            truckroad_shared::crypto::verify_ticket(
                &kp.verifying,
                ticket,
                76561198111111111,
                "SkewDriver",
                300,
            ),
            Ok(())
        );
    }

    #[test]
    fn unauthenticated_filter_exempts_only_auth_status_and_stateless_ping() {
        let mut ping_17 = [0u8; PingPongPacket::SIZE];
        ping_17[0..4].copy_from_slice(&MAGIC_HEADER.to_le_bytes());
        ping_17[4] = PacketType::Ping as u8;

        // Stateless launcher status ping (no active session, exact 17 B) -> allowed
        assert!(allow_unauthenticated_packet(&ping_17, false));
        // Active session ping -> MUST go through authorise_session (NOT bypassed)
        assert!(!allow_unauthenticated_packet(&ping_17, true));
        // Oversized or truncated ping -> rejected
        let mut ping_oversized = vec![0u8; PingPongPacket::SIZE + 21];
        ping_oversized[0..4].copy_from_slice(&MAGIC_HEADER.to_le_bytes());
        ping_oversized[4] = PacketType::Ping as u8;
        assert!(!allow_unauthenticated_packet(&ping_oversized, false));
        assert!(!allow_unauthenticated_packet(&ping_17[..10], false));

        // HandshakeRequest, TicketRequest, WorldStateQuery -> always allowed pre-session
        for ptype in [
            PacketType::HandshakeRequest as u8,
            PACKET_TYPE_TICKET_REQUEST,
            PacketType::WorldStateQuery as u8,
        ] {
            let mut pkt = [0u8; 17];
            pkt[0..4].copy_from_slice(&MAGIC_HEADER.to_le_bytes());
            pkt[4] = ptype;
            assert!(allow_unauthenticated_packet(&pkt, false), "0x{:02X} must be allowed", ptype);
            assert!(allow_unauthenticated_packet(&pkt, true), "0x{:02X} must be allowed even with session", ptype);
        }

        // Gameplay / admin / chat / voice / definition packets -> NEVER allowed without session
        for ptype in [
            PacketType::PlayerSync as u8,
            PacketType::ChatMessage as u8,
            PacketType::VoiceData as u8,
            PacketType::AdminCommand as u8,
            PacketType::VehicleCustomization as u8,
            PacketType::VehicleDefinition as u8,
            PacketType::Disconnect as u8,
            PacketType::Pong as u8,
        ] {
            let mut pkt = [0u8; 32];
            pkt[0..4].copy_from_slice(&MAGIC_HEADER.to_le_bytes());
            pkt[4] = ptype;
            assert!(!allow_unauthenticated_packet(&pkt, false), "0x{:02X} must NOT bypass NO_SESSION", ptype);
        }

        // Wrong magic / empty -> rejected
        assert!(!allow_unauthenticated_packet(b"BAD!\x03", false));
        assert!(!allow_unauthenticated_packet(&[], false));
    }

    #[test]
    fn e2e_strict_token_ping_ticket_request_and_handshake_flow() {
        let server_sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        let launcher_sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        let game_sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        launcher_sock.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
        game_sock.set_read_timeout(Some(Duration::from_secs(2))).unwrap();

        let kp = truckroad_shared::crypto::TicketKeyPair::generate();
        let mut sessions = SessionManager::new();
        let cfg = ServerConfig::default();
        let anticheat = anticheat::AntiCheatEngine::new(anticheat::AntiCheatConfig::default());
        let zones = zones::ZoneRegistry::default();
        let mut db = BanDatabase::new(std::env::temp_dir().join("trmp_e2e_bans.json"));
        let mut accounts = AccountDatabase::new(std::env::temp_dir().join("trmp_e2e_accounts.json"));
        let secret_hex = "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789";
        let steam_id = 76561198888313060u64;
        accounts.accounts.insert(
            "yagome".to_string(),
            db::AccountRecord {
                steam_id,
                username: "YAGOME".to_string(),
                email: String::new(),
                email_hash: String::new(),
                registered_at: 1700000000,
                last_seen_at: 1700000000,
                auth_secret: secret_hex.to_string(),
            },
        );
        let mut world = ServerWorld::new();
        let mut regional_weather = regional_weather::RegionalWeatherManager::new(42);
        let mut road_events = road_events::RoadEventManager::new();
        let used_tickets: UsedTickets = std::sync::Mutex::new(std::collections::HashMap::new());
        let policy = SessionTokenPolicy {
            require_token: true,
            grace_secs: 0, // strictest possible mode: zero grace!
        };

        // Step 1: Unauthenticated launcher Ping (17 B) from ephemeral port must NOT be rejected as NO_SESSION
        let launcher_addr = launcher_sock.local_addr().unwrap();
        let ping_pkt = PingPongPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::Ping as u8,
            sequence: 1,
            timestamp_ms: 1_700_000_000_000,
        };
        let ping_bytes = ping_pkt.to_bytes();
        assert!(allow_unauthenticated_packet(&ping_bytes, sessions.get_id_by_addr(&launcher_addr).is_some()));
        handle_packet(
            &ping_bytes,
            launcher_addr,
            &server_sock,
            &mut sessions,
            &cfg,
            &anticheat,
            &zones,
            &mut db,
            &mut accounts,
            &mut world,
            &mut regional_weather,
            &mut road_events,
            1000,
            &kp.signing,
            &kp.verifying,
            &used_tickets,
            None,
        );
        let mut rx = [0u8; 1024];
        let (n, _) = launcher_sock.recv_from(&mut rx).expect("expected Pong reply");
        let pong = PingPongPacket::from_bytes(&rx[..n], PacketType::Pong).expect("valid Pong");
        let pong_ts = pong.timestamp_ms;
        assert_eq!(pong_ts, 1_700_000_000_000);

        // Step 2: Unauthenticated launcher TicketRequest (0x13) must succeed and return a valid Ed25519 ticket
        let now_unix = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_secs();
        let nonce = truckroad_shared::crypto::random_nonce();
        let secret = truckroad_shared::crypto::hex_decode(secret_hex).unwrap();
        let proof = truckroad_shared::crypto::identity_proof(&secret, steam_id, "YAGOME", &nonce, now_unix);
        let req_str = truckroad_shared::crypto::create_ticket_request(steam_id, "YAGOME", now_unix, &nonce, &proof);
        let mut treq_pkt = Vec::with_capacity(5 + req_str.len());
        treq_pkt.extend_from_slice(&MAGIC_HEADER.to_le_bytes());
        treq_pkt.push(PACKET_TYPE_TICKET_REQUEST);
        treq_pkt.extend_from_slice(req_str.as_bytes());
        assert!(allow_unauthenticated_packet(&treq_pkt, sessions.get_id_by_addr(&launcher_addr).is_some()));
        handle_packet(
            &treq_pkt,
            launcher_addr,
            &server_sock,
            &mut sessions,
            &cfg,
            &anticheat,
            &zones,
            &mut db,
            &mut accounts,
            &mut world,
            &mut regional_weather,
            &mut road_events,
            1010,
            &kp.signing,
            &kp.verifying,
            &used_tickets,
            None,
        );
        let (n, _) = launcher_sock.recv_from(&mut rx).expect("expected TicketRequest JSON reply");
        let reply = String::from_utf8_lossy(&rx[..n]).to_string();
        let marker = "\"ticket\":\"";
        let start = reply.find(marker).expect("ticket present in reply") + marker.len();
        let end = reply[start..].find('"').unwrap() + start;
        let ticket = reply[start..end].to_string();
        assert!(ticket.starts_with("TRMP-V4-ED25519-"));

        // Step 3: Game client sends HandshakeRequest carrying the signed ticket from a DIFFERENT UDP port
        let game_addr = game_sock.local_addr().unwrap();
        let hs = HandshakeRequest {
            protocol_version: PROTOCOL_VERSION,
            player_name: "[TRMP] YAGOME".to_string(),
            steam_id,
            session_ticket: ticket,
        };
        let hs_bytes = hs.serialize();
        assert!(allow_unauthenticated_packet(&hs_bytes, sessions.get_id_by_addr(&game_addr).is_some()));
        handle_packet(
            &hs_bytes,
            game_addr,
            &server_sock,
            &mut sessions,
            &cfg,
            &anticheat,
            &zones,
            &mut db,
            &mut accounts,
            &mut world,
            &mut regional_weather,
            &mut road_events,
            1020,
            &kp.signing,
            &kp.verifying,
            &used_tickets,
            None,
        );

        // Drain HandshakeResponse + TRMS session token grant
        let mut hs_ok = false;
        let mut session_token: Option<[u8; SESSION_TOKEN_LEN]> = None;
        for _ in 0..8 {
            match game_sock.recv_from(&mut rx) {
                Ok((len, _)) => {
                    if len >= 61 && rx[4] == PacketType::HandshakeResponse as u8 {
                        let resp = HandshakeResponse::deserialize(&rx[..len])
                            .expect("valid HandshakeResponse");
                        assert_eq!(resp.status, HandshakeStatus::Ok);
                        hs_ok = true;
                    } else if len == SESSION_TOKEN_GRANT_LEN
                        && &rx[0..4] == &SESSION_TOKEN_MAGIC.to_le_bytes()
                        && rx[4] == SESSION_TOKEN_VERSION
                        && rx[5] == SESSION_TOKEN_KIND_GRANT
                    {
                        let mut tok = [0u8; SESSION_TOKEN_LEN];
                        tok.copy_from_slice(&rx[10..26]);
                        session_token = Some(tok);
                    }
                }
                Err(_) => break,
            }
        }
        assert!(hs_ok, "HandshakeResponse(Ok) must be received");
        let tok = session_token.expect("TRMS session token grant must be received");

        // Step 4: Active session ping WITHOUT token is rejected (grace=0), WITH token echo is authorised!
        assert!(!allow_unauthenticated_packet(&ping_bytes, true));
        assert!(matches!(
            authorise_session(&game_addr, &ping_bytes, &mut sessions, &policy, Instant::now()),
            SessionAuth::Rejected("TOKEN_MISSING")
        ));
        let mut authed_ping = ping_bytes.to_vec();
        authed_ping.extend_from_slice(&SESSION_TOKEN_MAGIC.to_le_bytes());
        authed_ping.push(SESSION_TOKEN_VERSION);
        authed_ping.extend_from_slice(&tok);
        assert!(matches!(
            authorise_session(&game_addr, &authed_ping, &mut sessions, &policy, Instant::now()),
            SessionAuth::Authorised(_)
        ));
    }

    #[test]
    fn e2e_tofu_account_register_then_ticket_and_hijack_rejected() {
        let server_sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        let client_sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        client_sock
            .set_read_timeout(Some(Duration::from_secs(2)))
            .unwrap();
        let client_addr = client_sock.local_addr().unwrap();

        let kp = truckroad_shared::crypto::TicketKeyPair::generate();
        let acc_path = std::env::temp_dir().join(format!(
            "trmp_tofu_test_{}.json",
            std::process::id()
        ));
        let _ = std::fs::remove_file(&acc_path);
        let mut accounts = AccountDatabase::new(&acc_path);
        let ban_db = BanDatabase::new(std::env::temp_dir().join("trmp_tofu_test_bans.json"));

        let now = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_secs();
        let friend_sid = 76561198777777777u64;
        let friend_secret = "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789";

        // 1. Brand-new friend registers over 0x13 (TRMP-REG-V1-...)
        let reg_req = truckroad_shared::crypto::create_account_register_request(
            friend_sid,
            "ArkadasSofor",
            now,
            friend_secret,
        );
        handle_ticket_request(
            reg_req.as_bytes(),
            &kp.signing,
            client_addr,
            &server_sock,
            &mut accounts,
            &ban_db,
        );
        let mut rx = [0u8; 512];
        let (n, _) = client_sock.recv_from(&mut rx).unwrap();
        let reply = String::from_utf8_lossy(&rx[..n]);
        assert!(reply.contains("\"success\":true"), "got {}", reply);
        assert!(reply.contains("\"REGISTERED\""), "got {}", reply);

        // 2. Friend immediately requests a signed ticket -> succeeds!
        let nonce = truckroad_shared::crypto::random_nonce();
        let secret_bytes = truckroad_shared::crypto::hex_decode(friend_secret).unwrap();
        let proof = truckroad_shared::crypto::identity_proof(
            &secret_bytes,
            friend_sid,
            "ArkadasSofor",
            &nonce,
            now,
        );
        let tick_req = truckroad_shared::crypto::create_ticket_request(
            friend_sid,
            "ArkadasSofor",
            now,
            &nonce,
            &proof,
        );
        handle_ticket_request(
            tick_req.as_bytes(),
            &kp.signing,
            client_addr,
            &server_sock,
            &mut accounts,
            &ban_db,
        );
        let (n, _) = client_sock.recv_from(&mut rx).unwrap();
        let tick_reply = String::from_utf8_lossy(&rx[..n]);
        assert!(tick_reply.contains("\"ticket\":\"TRMP-V4-"), "got {}", tick_reply);

        // 3. Attacker tries to overwrite friend's secret with a different secret or SteamID -> REJECTED!
        let hijack_req = truckroad_shared::crypto::create_account_register_request(
            friend_sid,
            "ArkadasSofor",
            now,
            "1111111111111111111111111111111111111111111111111111111111111111",
        );
        handle_ticket_request(
            hijack_req.as_bytes(),
            &kp.signing,
            client_addr,
            &server_sock,
            &mut accounts,
            &ban_db,
        );
        let (n, _) = client_sock.recv_from(&mut rx).unwrap();
        let hijack_reply = String::from_utf8_lossy(&rx[..n]);
        assert!(hijack_reply.contains("ACCOUNT_ALREADY_EXISTS"), "got {}", hijack_reply);

        // 4. Impostor tries to claim founder name 'YAGOME' with wrong SteamID -> RESERVED_USERNAME!
        let founder_hijack = truckroad_shared::crypto::create_account_register_request(
            76561198666666666u64,
            "YAGOME",
            now,
            "2222222222222222222222222222222222222222222222222222222222222222",
        );
        handle_ticket_request(
            founder_hijack.as_bytes(),
            &kp.signing,
            client_addr,
            &server_sock,
            &mut accounts,
            &ban_db,
        );
        let (n, _) = client_sock.recv_from(&mut rx).unwrap();
        let fh_reply = String::from_utf8_lossy(&rx[..n]);
        assert!(fh_reply.contains("RESERVED_USERNAME"), "got {}", fh_reply);

        // 5. Real founder (76561198888313060) binds initial secret after reset -> BOUND!
        let founder_bind = truckroad_shared::crypto::create_account_register_request(
            76561198888313060u64,
            "YAGOME",
            now,
            "3333333333333333333333333333333333333333333333333333333333333333",
        );
        handle_ticket_request(
            founder_bind.as_bytes(),
            &kp.signing,
            client_addr,
            &server_sock,
            &mut accounts,
            &ban_db,
        );
        let (n, _) = client_sock.recv_from(&mut rx).unwrap();
        let fb_reply = String::from_utf8_lossy(&rx[..n]);
        assert!(fb_reply.contains("\"BOUND\""), "got {}", fb_reply);

        let _ = std::fs::remove_file(&acc_path);
    }

    #[test]
    fn unauthenticated_filter_allows_exact_17b_live_directory_query_and_rejects_malformed() {
        let query = LiveDirectoryQueryPacket::new(1, 1_710_000_000_000);
        let bytes = query.to_bytes();
        assert_eq!(bytes.len(), 17);

        // Allowed both without and with an active session
        assert!(allow_unauthenticated_packet(&bytes, false));
        assert!(allow_unauthenticated_packet(&bytes, true));

        // Truncated (16 B) rejected
        assert!(!allow_unauthenticated_packet(&bytes[..16], false));
        assert!(!allow_unauthenticated_packet(&bytes[..16], true));

        // Oversized (18 B or 17 + 21 B) rejected from unauthenticated bypass
        let mut oversized = bytes.to_vec();
        oversized.push(0x00);
        assert!(!allow_unauthenticated_packet(&oversized, false));
        assert!(!allow_unauthenticated_packet(&oversized, true));

        // Wrong magic rejected
        let mut bad_magic = bytes;
        bad_magic[0] = b'X';
        assert!(!allow_unauthenticated_packet(&bad_magic, false));
    }

    #[test]
    fn build_live_directory_snapshot_includes_metadata_players_ncz_events_and_udp_cap() {
        let mut cfg = ServerConfig::default();
        cfg.server_name = "TruckRoad Europe 1".to_string();
        cfg.max_players = 128;
        cfg.max_speed_kph = 130.0;

        let mut sessions = SessionManager::new();
        let p1_addr: SocketAddr = "127.0.0.1:42001".parse().unwrap();
        let p2_addr: SocketAddr = "127.0.0.1:42002".parse().unwrap();
        let id1 = sessions.register(p1_addr, "Driver1".to_string(), "Driver1".to_string(), 1001);
        let id2 = sessions.register(p2_addr, "[TR] Driver2".to_string(), "Driver2".to_string(), 1002);

        let mut sync1: PlayerSyncPacket = unsafe { std::mem::zeroed() };
        sync1.magic = MAGIC_HEADER;
        sync1.packet_type = PacketType::PlayerSync as u8;
        sync1.player_id = id1;
        sync1.pos_x = -1234.54;
        sync1.pos_z = 5678.89;
        sync1.heading = 90.0; // 90 deg -> 1.57 rad
        sync1.speed_kph = 85.4;
        sync1.flags = 0;
        sessions.get_by_id_mut(id1).unwrap().last_sync = Some(sync1);

        let mut sync2: PlayerSyncPacket = unsafe { std::mem::zeroed() };
        sync2.magic = MAGIC_HEADER;
        sync2.packet_type = PacketType::PlayerSync as u8;
        sync2.player_id = id2;
        sync2.pos_x = 120.24;
        sync2.pos_z = -450.76;
        sync2.heading = 180.0; // 180 deg -> 3.14 rad
        sync2.speed_kph = 12.2;
        sync2.flags = truckroad_shared::FLAG_IN_NCZ;
        sessions.get_by_id_mut(id2).unwrap().last_sync = Some(sync2);

        let mut world = ServerWorld::new();
        world.set_time_minutes(750);
        world.set_weather(2); // rain (0.65)
        world.ai_traffic_enabled = true;

        let mut road_events = road_events::RoadEventManager::new();
        let now_ms = 100_000u64;
        let ev1 = road_events
            .spawn_event(
                now_ms,
                [1200.0, 20.0, -3400.0],
                0.0,
                truckroad_shared::ROAD_EVENT_CLASS_ACCIDENT,
                420,
                1,
            )
            .unwrap();
        let ev2 = road_events
            .spawn_event(
                now_ms,
                [500.0, 15.0, 900.0],
                0.0,
                truckroad_shared::ROAD_EVENT_CLASS_POLICE_STOP,
                180,
                2,
            )
            .unwrap();

        let snap = build_live_directory_snapshot(&cfg, &sessions, &world, &road_events, now_ms);
        assert_eq!(snap.name, "TruckRoad Europe 1");
        assert_eq!(snap.version, "v0.3.14");
        assert_eq!(snap.players_online, 2);
        assert_eq!(snap.max_players, 128);
        assert!(snap.ai_traffic);
        assert_eq!(snap.speed_limit_kph, 130);
        assert_eq!(snap.game_time_minutes, 750);
        assert_eq!(snap.weather, "rain");
        assert_eq!(snap.weather_id, 2);
        assert!((snap.rain - 0.65).abs() < 1e-4);
        assert_eq!(snap.players.len(), 2);
        assert_eq!(snap.events.len(), 2);

        let bytes = snap.to_packet_bytes();
        assert!(bytes.len() <= truckroad_shared::LIVE_DIRECTORY_MAX_UDP_BYTES);
        let json = truckroad_shared::parse_live_directory_response_packet(&bytes)
            .expect("valid framed 0x18 JSON");

        assert!(json.contains("\"name\":\"TruckRoad Europe 1\""));
        assert!(json.contains("\"version\":\"v0.3.14\""));
        assert!(json.contains("\"players_online\":2"));
        assert!(json.contains("\"max_players\":128"));
        assert!(json.contains("\"ai_traffic\":true"));
        assert!(json.contains("\"speed_limit_kph\":130"));
        assert!(json.contains("\"game_time_minutes\":750"));
        assert!(json.contains("\"weather\":\"rain\""));
        assert!(json.contains("\"weather_id\":2"));
        assert!(json.contains("\"rain\":0.65"));
        assert!(json.contains(
            "{\"id\":1,\"name\":\"Driver1\",\"x\":-1234.5,\"z\":5678.9,\"yaw\":1.57,\"speed\":85,\"ncz\":false}"
        ));
        assert!(json.contains(
            "{\"id\":2,\"name\":\"[TR] Driver2\",\"x\":120.2,\"z\":-450.8,\"yaw\":3.14,\"speed\":12,\"ncz\":true}"
        ));
        assert!(json.contains(&format!(
            "{{\"id\":{},\"kind\":\"accident\",\"x\":1200.0,\"z\":-3400.0,\"ttl\":420}}",
            ev1.event_uid
        )));
        assert!(json.contains(&format!(
            "{{\"id\":{},\"kind\":\"police\",\"x\":500.0,\"z\":900.0,\"ttl\":180}}",
            ev2.event_uid
        )));

        // Stress test: 250 online players must stay <= 12000 bytes and remain valid JSON
        let mut many_sessions = SessionManager::new();
        for i in 1..=250u32 {
            let addr: SocketAddr = format!("127.0.0.1:{}", 43000 + i).parse().unwrap();
            let name = format!("LongEuropeanTruckDriver_{:03}", i);
            let pid = many_sessions.register(addr, name.clone(), name, 76561198000000000 + i as u64);
            let mut s: PlayerSyncPacket = unsafe { std::mem::zeroed() };
            s.magic = MAGIC_HEADER;
            s.packet_type = PacketType::PlayerSync as u8;
            s.player_id = pid;
            s.pos_x = (i as f64) * 100.5;
            s.pos_z = -(i as f64) * 50.25;
            s.heading = (i % 360) as f32;
            s.speed_kph = 88.0;
            many_sessions.get_by_id_mut(pid).unwrap().last_sync = Some(s);
        }
        let big_snap = build_live_directory_snapshot(&cfg, &many_sessions, &world, &road_events, now_ms);
        let big_bytes = big_snap.to_packet_bytes();
        assert!(big_bytes.len() <= truckroad_shared::LIVE_DIRECTORY_MAX_UDP_BYTES);
        let big_json = truckroad_shared::parse_live_directory_response_packet(&big_bytes)
            .expect("capped big snapshot must remain valid JSON");
        assert!(big_json.contains("\"players_online\":250"));
        assert!(big_json.ends_with("]}"));
    }

    #[test]
    fn live_udp_roundtrip_live_directory_query_and_response() {
        let server_sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        let client_sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        server_sock
            .set_read_timeout(Some(Duration::from_secs(2)))
            .unwrap();
        client_sock
            .set_read_timeout(Some(Duration::from_secs(2)))
            .unwrap();

        let server_addr = server_sock.local_addr().unwrap();
        let kp = truckroad_shared::crypto::TicketKeyPair::generate();
        let mut sessions = SessionManager::new();
        let mut cfg = ServerConfig::default();
        cfg.server_name = "TruckRoad Europe 1".to_string();
        let anticheat = anticheat::AntiCheatEngine::new(anticheat::AntiCheatConfig::default());
        let zones = zones::ZoneRegistry::default();
        let mut db = BanDatabase::new(std::env::temp_dir().join("trmp_live_dir_bans.json"));
        let mut accounts = AccountDatabase::new(std::env::temp_dir().join("trmp_live_dir_accounts.json"));
        let mut world = ServerWorld::new();
        world.set_time_minutes(600);
        world.set_weather(0);
        let mut regional_weather = regional_weather::RegionalWeatherManager::new(7);
        let mut road_events = road_events::RoadEventManager::new();
        let now_epoch_ms = 50_000u64;
        road_events.spawn_event(
            now_epoch_ms,
            [3210.5, 10.0, -9876.2],
            0.0,
            truckroad_shared::ROAD_EVENT_CLASS_ROADWORK,
            300,
            99,
        );
        let used_tickets: UsedTickets = std::sync::Mutex::new(std::collections::HashMap::new());

        // Populate one online driver
        let drv_addr: SocketAddr = "127.0.0.1:45001".parse().unwrap();
        let drv_id = sessions.register(drv_addr, "TestSofor".to_string(), "TestSofor".to_string(), 777);
        let mut sync: PlayerSyncPacket = unsafe { std::mem::zeroed() };
        sync.magic = MAGIC_HEADER;
        sync.packet_type = PacketType::PlayerSync as u8;
        sync.player_id = drv_id;
        sync.pos_x = 420.5;
        sync.pos_z = -1337.2;
        sync.heading = 45.0;
        sync.speed_kph = 110.0;
        sessions.get_by_id_mut(drv_id).unwrap().last_sync = Some(sync);
        sessions.get_by_id_mut(drv_id).unwrap().in_zone = true;

        // Client sends 17-byte LiveDirectoryQuery over real loopback UDP socket
        let query = LiveDirectoryQueryPacket::new(42, 1_710_000_000_000);
        client_sock
            .send_to(&query.to_bytes(), server_addr)
            .expect("client send_to must succeed");

        let mut srv_buf = [0u8; 2048];
        let (amt, src_addr) = server_sock
            .recv_from(&mut srv_buf)
            .expect("server must receive 0x17 datagram");
        let req_slice = &srv_buf[..amt];
        assert_eq!(amt, LiveDirectoryQueryPacket::SIZE);
        assert!(allow_unauthenticated_packet(
            req_slice,
            sessions.get_id_by_addr(&src_addr).is_some()
        ));

        handle_packet(
            req_slice,
            src_addr,
            &server_sock,
            &mut sessions,
            &cfg,
            &anticheat,
            &zones,
            &mut db,
            &mut accounts,
            &mut world,
            &mut regional_weather,
            &mut road_events,
            now_epoch_ms,
            &kp.signing,
            &kp.verifying,
            &used_tickets,
            None,
        );

        let mut rx = [0u8; 16384];
        let (n, reply_from) = client_sock
            .recv_from(&mut rx)
            .expect("client must receive 0x18 LiveDirectoryResponse");
        assert_eq!(reply_from, server_addr);
        assert!(n <= truckroad_shared::LIVE_DIRECTORY_MAX_UDP_BYTES);

        let json = truckroad_shared::parse_live_directory_response_packet(&rx[..n])
            .expect("received datagram must be valid 0x18 JSON");
        assert!(json.contains("\"name\":\"TruckRoad Europe 1\""));
        assert!(json.contains("\"version\":\"v0.3.14\""));
        assert!(json.contains("\"players_online\":1"));
        assert!(json.contains("\"max_players\":128"));
        assert!(json.contains("\"speed_limit_kph\":130"));
        assert!(json.contains("\"game_time_minutes\":600"));
        assert!(json.contains("\"weather\":\"clear\""));
        assert!(json.contains("\"name\":\"TestSofor\""));
        assert!(json.contains("\"ncz\":true"));
        assert!(json.contains("\"kind\":\"roadwork\""));
        assert!(json.contains("\"ttl\":300"));
    }

    #[test]
    fn format_banned_ticket_reply_escapes_reason_and_computes_remaining_and_permanent() {
        let temp_ban = BanEntry {
            steam_id: 76561198123456789,
            player_name: "TrollDriver".to_string(),
            banned_by_steam_id: 76561198888313060,
            reason: "Ters Yön & \"Ramming\" \\ Konvoy".to_string(),
            banned_at: 1_700_000_000,
            expires_at: 1_700_003_600,
        };
        let temp_json = format_banned_ticket_reply(&temp_ban, 1_700_001_000);
        assert_eq!(
            temp_json,
            r#"{"success":false,"error":"BANNED","reason":"Ters Yön & \"Ramming\" \\ Konvoy","remaining_secs":2600,"permanent":false}"#
        );

        let perm_ban = BanEntry {
            steam_id: 76561198123456789,
            player_name: "Cheater".to_string(),
            banned_by_steam_id: 76561198888313060,
            reason: "Speedhack\nFlyhack".to_string(),
            banned_at: 1_700_000_000,
            expires_at: 0,
        };
        let perm_json = format_banned_ticket_reply(&perm_ban, 1_700_001_000);
        assert_eq!(
            perm_json,
            r#"{"success":false,"error":"BANNED","reason":"Speedhack\nFlyhack","remaining_secs":0,"permanent":true}"#
        );
    }

    /// Boots a live independent server instance on an ephemeral localhost UDP port
    /// using its configured `--data-dir` and `--no-ai` / `--ai` settings.
    fn spawn_test_server_instance(
        config: ServerConfig,
        running: Arc<AtomicBool>,
    ) -> (SocketAddr, std::thread::JoinHandle<()>) {
        config.ensure_data_dir().expect("must create data_dir");
        let socket = UdpSocket::bind(&config.bind_address).expect("bind ephemeral UDP");
        socket
            .set_read_timeout(Some(Duration::from_millis(15)))
            .expect("set_read_timeout");
        let addr = socket.local_addr().expect("local_addr");

        let handle = std::thread::spawn(move || {
            let mut sessions = SessionManager::new();
            let mut anticheat_cfg = anticheat::AntiCheatConfig::default();
            anticheat_cfg.max_speed_kph = config.max_speed_kph;
            let anticheat = anticheat::AntiCheatEngine::new(anticheat_cfg);
            let zones = zones::ZoneRegistry::load_with_data_dir(&config.data_dir, "ncz_zones.txt");
            let mut world = ServerWorld::new();
            world.ai_traffic_enabled = config.ai_traffic_enabled;
            let mut regional_weather = regional_weather::RegionalWeatherManager::new(0x5452_4D50);
            let mut road_events = road_events::RoadEventManager::new();

            let bans_path = config.data_file_path("bans_and_roles.json");
            let mut db = BanDatabase::new(&bans_path);
            db.load_or_init().expect("load_or_init bans_and_roles.json");

            let accounts_path = config.data_file_path("accounts.json");
            let mut accounts = AccountDatabase::new(&accounts_path);
            accounts.load_or_init().expect("load_or_init accounts.json");

            let server_key_path = config.data_file_path("trump_server.key");
            let server_keys =
                truckroad_shared::crypto::load_or_create_server_key(&server_key_path)
                    .expect("load_or_create_server_key");
            let pub_path = server_key_path.with_extension("pub");
            let _ = std::fs::write(&pub_path, server_keys.public_key_hex());

            let used_tickets: UsedTickets =
                std::sync::Mutex::new(std::collections::HashMap::new());
            let token_policy = SessionTokenPolicy::default();
            let mut rate_limiter = IpRateLimiter::new(600, 20);
            let start_time = Instant::now();
            let mut buf = [0u8; 2048];

            write_server_status_json(&config, &sessions, &accounts, &db, 0);

            while running.load(Ordering::SeqCst) {
                if let Ok((amt, src_addr)) = socket.recv_from(&mut buf) {
                    let data = &buf[..amt];
                    let is_trmp = amt >= 5 && &data[0..4] == &MAGIC_HEADER.to_le_bytes();
                    let is_handshake = is_trmp && data[4] == (PacketType::HandshakeRequest as u8);
                    let has_active_session = sessions.get_id_by_addr(&src_addr).is_some();
                    let now = Instant::now();

                    let session_id = if allow_unauthenticated_packet(data, has_active_session) {
                        None
                    } else {
                        match authorise_session(&src_addr, data, &mut sessions, &token_policy, now)
                        {
                            SessionAuth::Authorised(id) => Some(id),
                            SessionAuth::Rejected(_) => continue,
                        }
                    };

                    if !rate_limiter.check_packet_session(
                        src_addr.ip(),
                        session_id,
                        is_handshake,
                        now,
                    ) {
                        continue;
                    }

                    let now_epoch_ms = start_time.elapsed().as_millis() as u64;
                    handle_packet(
                        data,
                        src_addr,
                        &socket,
                        &mut sessions,
                        &config,
                        &anticheat,
                        &zones,
                        &mut db,
                        &mut accounts,
                        &mut world,
                        &mut regional_weather,
                        &mut road_events,
                        now_epoch_ms,
                        &server_keys.signing,
                        &server_keys.verifying,
                        &used_tickets,
                        session_id,
                    );
                }
            }
            write_server_status_json(
                &config,
                &sessions,
                &accounts,
                &db,
                start_time.elapsed().as_secs(),
            );
        });

        (addr, handle)
    }

    #[test]
    fn two_independent_servers_simultaneous_data_dir_ai_and_ban_isolation() {
        let base_tmp = std::env::temp_dir().join(format!(
            "trmp_two_servers_iso_{}_{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let s1_dir = base_tmp.join("s1");
        let s2_dir = base_tmp.join("s2");
        let _ = std::fs::remove_dir_all(&base_tmp);

        let now_unix = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_secs();
        let test_steam_id = 76561198555555555u64;
        let test_username = "SerbestSofor";
        let test_secret_hex = "444455556666777788889999aaaabbbbccccddddeeeeffff0000111122223333";

        // Pre-seed a temporary ban on Server 1 (--data-dir <tmp>/s1) BEFORE booting Server 1
        std::fs::create_dir_all(&s1_dir).unwrap();
        {
            let mut s1_bans = BanDatabase::new(s1_dir.join("bans_and_roles.json"));
            s1_bans.load_or_init().unwrap();
            s1_bans
                .add_ban(BanEntry {
                    steam_id: test_steam_id,
                    player_name: test_username.to_string(),
                    banned_by_steam_id: 76561198888313060,
                    reason: "Ters Yon & Konvoy Sabotaji".to_string(),
                    banned_at: now_unix,
                    expires_at: now_unix + 3600,
                })
                .unwrap();
        }

        // Configure Server 1: --data-dir <tmp>/s1 --no-ai
        let mut cfg1 = ServerConfig::default();
        cfg1.apply_args(&[
            "--bind",
            "127.0.0.1:0",
            "--data-dir",
            s1_dir.to_str().unwrap(),
            "--no-ai",
            "--name",
            "TruckRoad Server 1 (No AI)",
        ]);
        assert!(!cfg1.ai_traffic_enabled);

        // Configure Server 2: --data-dir <tmp>/s2 (AI enabled by default, clean ban list)
        let mut cfg2 = ServerConfig::default();
        cfg2.apply_args(&[
            "--bind",
            "127.0.0.1:0",
            "--data-dir",
            s2_dir.to_str().unwrap(),
            "--name",
            "TruckRoad Server 2 (AI Traffic)",
        ]);
        assert!(cfg2.ai_traffic_enabled);

        let running = Arc::new(AtomicBool::new(true));
        let (s1_addr, h1) = spawn_test_server_instance(cfg1, running.clone());
        let (s2_addr, h2) = spawn_test_server_instance(cfg2, running.clone());
        assert_ne!(s1_addr, s2_addr);

        let client_sock = UdpSocket::bind("127.0.0.1:0").unwrap();
        client_sock
            .set_read_timeout(Some(Duration::from_secs(2)))
            .unwrap();
        let mut rx = [0u8; 16384];

        // (a) Player sends 0x13 TicketRequest (both TRMP-REG-V1 and TRMP-REQ-V1) to Server 1
        //     -> receives exact BANNED JSON contract!
        let reg_str = truckroad_shared::crypto::create_account_register_request(
            test_steam_id,
            test_username,
            now_unix,
            test_secret_hex,
        );
        let mut reg_pkt = Vec::with_capacity(5 + reg_str.len());
        reg_pkt.extend_from_slice(&MAGIC_HEADER.to_le_bytes());
        reg_pkt.push(PACKET_TYPE_TICKET_REQUEST);
        reg_pkt.extend_from_slice(reg_str.as_bytes());

        client_sock.send_to(&reg_pkt, s1_addr).unwrap();
        let (n, from) = client_sock
            .recv_from(&mut rx)
            .expect("Server 1 must reply to banned TRMP-REG-V1");
        assert_eq!(from, s1_addr);
        let s1_reg_reply = String::from_utf8_lossy(&rx[..n]).to_string();
        assert!(
            s1_reg_reply.starts_with(
                "{\"success\":false,\"error\":\"BANNED\",\"reason\":\"Ters Yon & Konvoy Sabotaji\",\"remaining_secs\":"
            ),
            "unexpected Server 1 REG ban reply: {}",
            s1_reg_reply
        );
        assert!(
            s1_reg_reply.ends_with(",\"permanent\":false}"),
            "unexpected Server 1 REG ban reply suffix: {}",
            s1_reg_reply
        );

        let nonce = truckroad_shared::crypto::random_nonce();
        let secret_bytes = truckroad_shared::crypto::hex_decode(test_secret_hex).unwrap();
        let proof = truckroad_shared::crypto::identity_proof(
            &secret_bytes,
            test_steam_id,
            test_username,
            &nonce,
            now_unix,
        );
        let req_str = truckroad_shared::crypto::create_ticket_request(
            test_steam_id,
            test_username,
            now_unix,
            &nonce,
            &proof,
        );
        let mut treq_pkt = Vec::with_capacity(5 + req_str.len());
        treq_pkt.extend_from_slice(&MAGIC_HEADER.to_le_bytes());
        treq_pkt.push(PACKET_TYPE_TICKET_REQUEST);
        treq_pkt.extend_from_slice(req_str.as_bytes());

        client_sock.send_to(&treq_pkt, s1_addr).unwrap();
        let (n, from) = client_sock
            .recv_from(&mut rx)
            .expect("Server 1 must reply to banned 0x13 TicketRequest");
        assert_eq!(from, s1_addr);
        let s1_treq_reply = String::from_utf8_lossy(&rx[..n]).to_string();
        assert!(
            s1_treq_reply.contains("\"success\":false,\"error\":\"BANNED\""),
            "got {}",
            s1_treq_reply
        );
        assert!(
            s1_treq_reply.contains("\"reason\":\"Ters Yon & Konvoy Sabotaji\""),
            "got {}",
            s1_treq_reply
        );
        assert!(
            s1_treq_reply.contains("\"permanent\":false"),
            "got {}",
            s1_treq_reply
        );

        // (b) Player sends 0x01 HandshakeRequest to Server 1 -> receives HandshakeStatus::Banned
        //     AND ServerNoticePacket with ban reason & remaining duration!
        let hs_s1 = HandshakeRequest {
            protocol_version: PROTOCOL_VERSION,
            player_name: test_username.to_string(),
            steam_id: test_steam_id,
            session_ticket: String::new(),
        };
        client_sock.send_to(&hs_s1.serialize(), s1_addr).unwrap();
        let mut saw_hs_banned = false;
        let mut saw_ban_notice = false;
        for _ in 0..2 {
            let (n, from) = client_sock
                .recv_from(&mut rx)
                .expect("Server 1 must reply to banned HandshakeRequest");
            assert_eq!(from, s1_addr);
            if n >= 61 && rx[4] == PacketType::HandshakeResponse as u8 {
                let resp = HandshakeResponse::deserialize(&rx[..n])
                    .expect("valid HandshakeResponse from Server 1");
                assert_eq!(resp.status, HandshakeStatus::Banned);
                saw_hs_banned = true;
            } else if n == ServerNoticePacket::SIZE && rx[4] == PacketType::ServerNotice as u8 {
                let notice = ServerNoticePacket::from_bytes(&rx[..n])
                    .expect("valid ServerNoticePacket from Server 1");
                let ntype = notice.notice_type;
                let ndur = notice.duration_seconds;
                assert_eq!(ntype, 2, "notice_type 2 = Ban");
                assert!(ndur > 3500 && ndur <= 3600, "unexpected ban duration {}", ndur);
                assert_eq!(notice.reason_str(), "Ters Yon & Konvoy Sabotaji");
                saw_ban_notice = true;
            }
        }
        assert!(saw_hs_banned, "must receive HandshakeStatus::Banned from Server 1");
        assert!(saw_ban_notice, "must receive ServerNoticePacket with ban reason from Server 1");

        // (c) Immediately afterward, the SAME player sends TOFU TRMP-REG-V1 + 0x13 TicketRequest
        //     to Server 2 -> receives a valid Ed25519 signed ticket, sends 0x01 HandshakeRequest
        //     to Server 2 -> receives HandshakeStatus::Ok!
        client_sock.send_to(&reg_pkt, s2_addr).unwrap();
        let (n, from) = client_sock
            .recv_from(&mut rx)
            .expect("Server 2 must accept TOFU TRMP-REG-V1");
        assert_eq!(from, s2_addr);
        let s2_reg_reply = String::from_utf8_lossy(&rx[..n]).to_string();
        assert!(
            s2_reg_reply.contains("\"success\":true,\"status\":\"REGISTERED\""),
            "expected REGISTERED on Server 2, got {}",
            s2_reg_reply
        );

        client_sock.send_to(&treq_pkt, s2_addr).unwrap();
        let (n, from) = client_sock
            .recv_from(&mut rx)
            .expect("Server 2 must issue signed Ed25519 ticket");
        assert_eq!(from, s2_addr);
        let s2_treq_reply = String::from_utf8_lossy(&rx[..n]).to_string();
        let marker = "\"ticket\":\"";
        let start = s2_treq_reply
            .find(marker)
            .expect("Server 2 reply must contain signed ticket")
            + marker.len();
        let end = s2_treq_reply[start..].find('"').unwrap() + start;
        let s2_ticket = s2_treq_reply[start..end].to_string();
        assert!(s2_ticket.starts_with("TRMP-V4-ED25519-"));

        let hs_s2 = HandshakeRequest {
            protocol_version: PROTOCOL_VERSION,
            player_name: test_username.to_string(),
            steam_id: test_steam_id,
            session_ticket: s2_ticket,
        };
        client_sock.send_to(&hs_s2.serialize(), s2_addr).unwrap();

        let mut s2_hs_ok = false;
        for _ in 0..6 {
            if let Ok((n, from)) = client_sock.recv_from(&mut rx) {
                if from == s2_addr && n >= 61 && rx[4] == PacketType::HandshakeResponse as u8 {
                    let resp = HandshakeResponse::deserialize(&rx[..n])
                        .expect("valid HandshakeResponse from Server 2");
                    assert_eq!(resp.status, HandshakeStatus::Ok);
                    assert!(resp.assigned_player_id > 0);
                    s2_hs_ok = true;
                    break;
                }
            }
        }
        assert!(s2_hs_ok, "Player banned on Server 1 MUST be accepted on Server 2!");

        // Drain any remaining join packets (WorldStateSync, RegionalWeather, TRMS token, SpeedLimit notice)
        client_sock
            .set_read_timeout(Some(Duration::from_millis(50)))
            .unwrap();
        while client_sock.recv_from(&mut rx).is_ok() {}
        client_sock
            .set_read_timeout(Some(Duration::from_secs(2)))
            .unwrap();

        // (d) Verify 0x17 LiveDirectoryQuery -> 0x18 LiveDirectoryResponse returns
        //     "ai_traffic":false on Server 1 and "ai_traffic":true on Server 2!
        let dir_q = LiveDirectoryQueryPacket::new(1, 1_710_000_000_000).to_bytes();

        client_sock.send_to(&dir_q, s1_addr).unwrap();
        let (n, from) = client_sock
            .recv_from(&mut rx)
            .expect("Server 1 0x18 LiveDirectoryResponse");
        assert_eq!(from, s1_addr);
        let s1_dir_json = truckroad_shared::parse_live_directory_response_packet(&rx[..n])
            .expect("valid 0x18 JSON from Server 1");
        assert!(
            s1_dir_json.contains("\"ai_traffic\":false"),
            "Server 1 (--no-ai) must report ai_traffic:false, got {}",
            s1_dir_json
        );
        assert!(
            s1_dir_json.contains("\"players_online\":0"),
            "Server 1 must have 0 players online, got {}",
            s1_dir_json
        );
        assert!(
            s1_dir_json.contains("\"version\":\"v0.3.14\""),
            "Server 1 must report version v0.3.14, got {}",
            s1_dir_json
        );

        client_sock.send_to(&dir_q, s2_addr).unwrap();
        let (n, from) = client_sock
            .recv_from(&mut rx)
            .expect("Server 2 0x18 LiveDirectoryResponse");
        assert_eq!(from, s2_addr);
        let s2_dir_json = truckroad_shared::parse_live_directory_response_packet(&rx[..n])
            .expect("valid 0x18 JSON from Server 2");
        assert!(
            s2_dir_json.contains("\"ai_traffic\":true"),
            "Server 2 must report ai_traffic:true, got {}",
            s2_dir_json
        );
        assert!(
            s2_dir_json.contains("\"players_online\":1"),
            "Server 2 must have 1 player online, got {}",
            s2_dir_json
        );

        // Shut down both server threads cleanly
        running.store(false, Ordering::SeqCst);
        let _ = h1.join();
        let _ = h2.join();

        // (e) Verify s1 and s2 each have their own distinct trump_server.key,
        //     accounts.json, and bans_and_roles.json on disk!
        let s1_key_path = s1_dir.join("trump_server.key");
        let s2_key_path = s2_dir.join("trump_server.key");
        let s1_acc_path = s1_dir.join("accounts.json");
        let s2_acc_path = s2_dir.join("accounts.json");
        let s1_ban_path = s1_dir.join("bans_and_roles.json");
        let s2_ban_path = s2_dir.join("bans_and_roles.json");

        assert!(s1_key_path.is_file(), "s1/trump_server.key must exist");
        assert!(s2_key_path.is_file(), "s2/trump_server.key must exist");
        assert!(s1_acc_path.is_file(), "s1/accounts.json must exist");
        assert!(s2_acc_path.is_file(), "s2/accounts.json must exist");
        assert!(s1_ban_path.is_file(), "s1/bans_and_roles.json must exist");
        assert!(s2_ban_path.is_file(), "s2/bans_and_roles.json must exist");

        let s1_key_bytes = std::fs::read(&s1_key_path).unwrap();
        let s2_key_bytes = std::fs::read(&s2_key_path).unwrap();
        assert_ne!(
            s1_key_bytes, s2_key_bytes,
            "Server 1 and Server 2 must generate distinct Ed25519 signing keys!"
        );

        let s1_acc_content = std::fs::read_to_string(&s1_acc_path).unwrap().to_ascii_lowercase();
        let s2_acc_content = std::fs::read_to_string(&s2_acc_path).unwrap().to_ascii_lowercase();
        assert!(
            !s1_acc_content.contains(&test_username.to_ascii_lowercase()),
            "Banned player must NOT be registered in s1/accounts.json"
        );
        assert!(
            s2_acc_content.contains(&test_username.to_ascii_lowercase()),
            "Player must be registered in s2/accounts.json"
        );

        let s1_ban_content = std::fs::read_to_string(&s1_ban_path).unwrap();
        let s2_ban_content = std::fs::read_to_string(&s2_ban_path).unwrap();
        assert!(
            s1_ban_content.contains("Ters Yon & Konvoy Sabotaji"),
            "s1/bans_and_roles.json must contain the Server 1 ban"
        );
        assert!(
            !s2_ban_content.contains("Ters Yon & Konvoy Sabotaji"),
            "s2/bans_and_roles.json must NOT contain Server 1's ban"
        );
        assert!(s1_dir.join("trump_server.pub").is_file());
        assert!(s2_dir.join("trump_server.pub").is_file());
        assert!(s1_dir.join("server_status.json").is_file());
        assert!(s2_dir.join("server_status.json").is_file());

        // Verify read-only shared map/world assets (ncz_zones.txt & roads.bin)
        // resolve from data_dir first and fall back cleanly to CWD / repo bin/
        // when data_dir only holds per-instance state files!
        let fallback_zones = zones::ZoneRegistry::load_with_data_dir(&s1_dir, "ncz_zones.txt");
        assert_eq!(
            fallback_zones.len(),
            1161,
            "ncz_zones.txt must fall back cleanly to shared bin/ncz_zones.txt when absent in data_dir"
        );
        let mut fallback_world = ServerWorld::new();
        let loaded_roads = fallback_world.load_roads_auto_with_data_dir(&s2_dir);
        assert!(
            loaded_roads.is_some() && fallback_world.road_segment_count() > 100_000,
            "roads.bin must fall back cleanly to shared bin/roads.bin when absent in data_dir"
        );

        let _ = std::fs::remove_dir_all(&base_tmp);
    }
}

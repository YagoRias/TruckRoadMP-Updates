//! Hız sınırlayıcı.
//!
//! # Bütçe modeli
//!
//! Sorun: IP bütçesi NAT/CGNAT arkasındaki **tüm** oyuncuları kapsar. Ev
//! interneti veya mobil operatör CGNAT'ı arkasındaki 3-10 oyuncu, tek bir
//! gürültülü oyuncunun paketleriyle birbirini throttling'e uğratıyordu.
//!
//! Çözüm: iki AYRI bütçe.
//!
//! * **IP bütçesi** → yalnızca oturumu olmayan (kimlik doğrulanmamış) paketler
//!   ve handshake'ler için uygulanır. Bu, "henüz giriş yapmamış biri"nın
//!   flood'unu sınırlar.
//! * **Oturum bütçesi** → oturum açmış her oyuncu için ayrı tavan. Gürültülü
//!   bir komşu, aynı IP'deki diğer oyuncunun bütçesini **tüketemez**.
//!
//! Böylece bir oyuncunun paketleri, aynı ağdaki başka oyuncuları throttling'e
//! uğratmaz.

use std::collections::HashMap;
use std::net::IpAddr;
use std::time::{Duration, Instant};

/// Azami takip edilen IP sayısı. SPOOF EDİLEN kaynak adresleri her biri bir
/// kayıt oluşturduğu için sınırsız bir HashMap bellek tükenmesine (DoS) yol
/// açabilirdi. Sınır dolduğunda en ESKİ kayıt atılır.
const MAX_TRACKED_IPS: usize = 8192;

/// Azami takip edilen OTURUM (session) sayısı. Aynı bellek sınırı oturum
/// sayaçları için de geçerlidir.
const MAX_TRACKED_SESSIONS: usize = 1024;

/// Bir IP'in unutulmadan önce hareketsiz kalabileceği süre.
const IDLE_EVICTION: Duration = Duration::from_secs(30);

/// Tek bir oturumun (session) saniyede gönderebileceği azami paket sayısı.
/// IP bütçesi NAT arkasındaki TÜM oyuncuları kapsar; bu bütçe ise tek bir
/// oyuncunun (60 Hz senkron + ses + sohbet + ping) tavanını ayırır. Böylece
/// bir oyuncu diğerlerinin bütçesini tüketemez.
const DEFAULT_MAX_PACKETS_PER_SEC_PER_SESSION: u32 = 200;

/// Tek bir IP adresinden saniyede izin verilen azami `LiveDirectoryQuery (0x17)` sayısı.
/// 17 baytlık sorgu çok daha büyük (~12 KB'a kadar) JSON yanıtı ürettiği için
/// UDP bant genişliği büyütme (amplification) saldırılarını önler.
const DEFAULT_MAX_DIRECTORY_QUERIES_PER_SEC: u32 = 4;

#[derive(Debug)]
struct IpTrafficRecord {
    packet_count: u32,
    handshake_count: u32,
    directory_query_count: u32,
    window_start: Instant,
    last_seen: Instant,
}

/// Tek bir oturumun (session) paket sayacı.
#[derive(Debug)]
struct SessionTrafficRecord {
    packet_count: u32,
    window_start: Instant,
    last_seen: Instant,
}

pub struct IpRateLimiter {
    pub max_packets_per_sec: u32,
    pub max_handshakes_per_sec: u32,
    /// Oturum başına azami paket sayısı (saniyede).
    pub max_packets_per_sec_per_session: u32,
    /// IP başına azami `LiveDirectoryQuery (0x17)` sayısı (saniyede).
    pub max_directory_queries_per_sec: u32,
    records: HashMap<IpAddr, IpTrafficRecord>,
    sessions: HashMap<u32, SessionTrafficRecord>,
    last_cleanup: Instant,
}

impl IpRateLimiter {
    pub fn new(max_packets_per_sec: u32, max_handshakes_per_sec: u32) -> Self {
        Self {
            max_packets_per_sec,
            max_handshakes_per_sec,
            max_packets_per_sec_per_session: DEFAULT_MAX_PACKETS_PER_SEC_PER_SESSION,
            max_directory_queries_per_sec: DEFAULT_MAX_DIRECTORY_QUERIES_PER_SEC,
            records: HashMap::with_capacity(256),
            sessions: HashMap::with_capacity(64),
            last_cleanup: Instant::now(),
        }
    }

    /// Check if incoming packet from `ip` is within allowed rate limits.
    /// Returns `true` if accepted, `false` if rate limit exceeded (drop packet).
    ///
    /// Convenience wrapper for callers that do not track a session (e.g. unit
    /// tests); the server itself uses [`Self::check_packet_session`] so that a
    /// single player cannot spend another player's budget.
    #[allow(dead_code)]
    pub fn check_packet(&mut self, ip: IpAddr, is_handshake: bool, now: Instant) -> bool {
        self.check_packet_session(ip, None, is_handshake, now)
    }

    /// IP bütçesinin yanı sıra OTURUM bütçesini de uygular.
    ///
    /// `session_id`: paketin ait olduğu oturum (yoksa `None` — henüz handshake
    /// yapmamış bağlantı).
    ///
    /// Karar kuralı:
    /// * `session_id` verilmişse ve paket handshake DEĞİLSE → yalnızca OTURUM
    ///   bütçesi uygulanır. IP bütçesi atlanır, böylece aynı IP'deki gürültülü
    ///   bir komşu bu oyuncunun paketlerini düşüremez.
    /// * `session_id` yoksa (kimlik doğrulanmamış trafik) veya paket handshake
    ///   ise → IP bütçesi uygulanır. Bu, giriş yapmadan yapılan flood'u
    ///   sınırlar.
    ///
    /// Not: `check_packet_session` çağırmadan ÖNCE paketin oturuma bağlanıp
    /// bağlanmadığı (token doğrulaması dahil) belirlenmelidir; aksi halde
    /// adres taklidi yapan bir saldırgan kurbanın OTURUM bütçesini tüketir.
    pub fn check_packet_session(
        &mut self,
        ip: IpAddr,
        session_id: Option<u32>,
        is_handshake: bool,
        now: Instant,
    ) -> bool {
        if let Some(sid) = session_id {
            if !is_handshake {
                // Oturum bütçesi: NAT arkadaşlarından bağımsız tavan.
                return self.check_session_budget(sid, now);
            }
        }
        self.check_ip_budget(ip, is_handshake, now)
    }

    /// Yalnızca IP bütçesini uygular (oturum bütçesi devre dışı).
    ///
    /// Bu bütçe, oturumu olmayan trafik için ve handshake'ler için kullanılır.
    pub fn check_ip_budget(&mut self, ip: IpAddr, is_handshake: bool, now: Instant) -> bool {
        // Periodic cleanup of idle IPs every 15 seconds
        if now.duration_since(self.last_cleanup) >= Duration::from_secs(15) {
            self.last_cleanup = now;
            self.records.retain(|_, rec| now.duration_since(rec.last_seen) < IDLE_EVICTION);
            self.sessions.retain(|_, rec| now.duration_since(rec.last_seen) < IDLE_EVICTION);
        }

        // BELLEK SINIRI: Sınır aşıldıysa en eski kaydı at. Böylece spoof edilen
        // kaynak adresleri sınırsız büyüyemez.
        if self.records.len() >= MAX_TRACKED_IPS && !self.records.contains_key(&ip) {
            if let Some(oldest) = self
                .records
                .iter()
                .min_by_key(|(_, rec)| rec.last_seen)
                .map(|(k, _)| *k)
            {
                self.records.remove(&oldest);
            }
        }

        let rec = self.records.entry(ip).or_insert_with(|| IpTrafficRecord {
            packet_count: 0,
            handshake_count: 0,
            directory_query_count: 0,
            window_start: now,
            last_seen: now,
        });

        rec.last_seen = now;

        // Reset 1-second sliding window
        if now.duration_since(rec.window_start) >= Duration::from_secs(1) {
            rec.packet_count = 0;
            rec.handshake_count = 0;
            rec.directory_query_count = 0;
            rec.window_start = now;
        }

        rec.packet_count += 1;
        if is_handshake {
            rec.handshake_count += 1;
        }

        if rec.packet_count > self.max_packets_per_sec {
            return false;
        }

        if is_handshake && rec.handshake_count > self.max_handshakes_per_sec {
            return false;
        }

        true
    }

    /// `LiveDirectoryQuery (0x17)` için IP başına sıkı hız sınırı (bant genişliği büyütme koruması).
    pub fn check_directory_query(&mut self, ip: IpAddr, now: Instant) -> bool {
        if self.records.len() >= MAX_TRACKED_IPS && !self.records.contains_key(&ip) {
            if let Some(oldest) = self
                .records
                .iter()
                .min_by_key(|(_, rec)| rec.last_seen)
                .map(|(k, _)| *k)
            {
                self.records.remove(&oldest);
            }
        }

        let rec = self.records.entry(ip).or_insert_with(|| IpTrafficRecord {
            packet_count: 0,
            handshake_count: 0,
            directory_query_count: 0,
            window_start: now,
            last_seen: now,
        });

        rec.last_seen = now;
        if now.duration_since(rec.window_start) >= Duration::from_secs(1) {
            rec.packet_count = 0;
            rec.handshake_count = 0;
            rec.directory_query_count = 0;
            rec.window_start = now;
        }

        rec.directory_query_count += 1;
        rec.directory_query_count <= self.max_directory_queries_per_sec
    }

    /// Yalnızca OTURUM bütçesini uygular (IP bütçesi devre dışı).
    ///
    /// Oturum bütçesi, tek bir oyuncunun diğer oyuncuların bütçesini
    /// tüketememesini sağlar: aynı IP'deki komşular birbirlerini etkilemez.
    pub fn check_session_budget(&mut self, sid: u32, now: Instant) -> bool {
        // BELLEK SINIRI: takip edilen oturum sayısı sınırlıdır (DoS koruması).
        if self.sessions.len() >= MAX_TRACKED_SESSIONS && !self.sessions.contains_key(&sid) {
            if let Some(oldest) = self
                .sessions
                .iter()
                .min_by_key(|(_, rec)| rec.last_seen)
                .map(|(k, _)| *k)
            {
                self.sessions.remove(&oldest);
            }
        }

        let srec = self.sessions.entry(sid).or_insert_with(|| SessionTrafficRecord {
            packet_count: 0,
            window_start: now,
            last_seen: now,
        });
        srec.last_seen = now;
        if now.duration_since(srec.window_start) >= Duration::from_secs(1) {
            srec.packet_count = 0;
            srec.window_start = now;
        }
        srec.packet_count += 1;
        srec.packet_count <= self.max_packets_per_sec_per_session
    }

    /// Takip edilen IP sayısı (bellek sınırı testleri ve teşhis için).
    #[allow(dead_code)]
    pub fn tracked_ip_count(&self) -> usize {
        self.records.len()
    }

    /// Takip edilen oturum sayısı.
    #[allow(dead_code)]
    pub fn tracked_session_count(&self) -> usize {
        self.sessions.len()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::Ipv4Addr;

    #[test]
    fn test_handshake_rate_limiting() {
        let mut limiter = IpRateLimiter::new(100, 3);
        let ip = IpAddr::V4(Ipv4Addr::new(192, 168, 1, 10));
        let now = Instant::now();

        // First 3 handshakes should be accepted
        assert!(limiter.check_packet(ip, true, now));
        assert!(limiter.check_packet(ip, true, now));
        assert!(limiter.check_packet(ip, true, now));

        // 4th handshake in same second should be rejected (flood blocked!)
        assert!(!limiter.check_packet(ip, true, now));
        assert!(!limiter.check_packet(ip, true, now));

        // After 1 second window resets, handshakes allowed again
        let next_sec = now + Duration::from_millis(1100);
        assert!(limiter.check_packet(ip, true, next_sec));
    }

    #[test]
    fn test_overall_packet_rate_limiting() {
        let mut limiter = IpRateLimiter::new(5, 5);
        let ip = IpAddr::V4(Ipv4Addr::new(10, 0, 0, 1));
        let now = Instant::now();

        for _ in 0..5 {
            assert!(limiter.check_packet(ip, false, now));
        }

        // 6th packet exceeds max_packets_per_sec
        assert!(!limiter.check_packet(ip, false, now));
    }

    /// OTURUM BÜTÇESİ: aynı IP (NAT) arkasındaki tek bir oyuncu, diğer
    /// oyuncuların bütçesini tüketemez.
    #[test]
    fn per_session_budget_limits_a_single_session() {
        let mut limiter = IpRateLimiter::new(600, 5);
        limiter.max_packets_per_sec_per_session = 3;
        let ip = IpAddr::V4(Ipv4Addr::new(10, 0, 0, 7));
        let now = Instant::now();

        // Aynı oturum: 3 paket kabul, 4. paket reddedilir.
        assert!(limiter.check_packet_session(ip, Some(1), false, now));
        assert!(limiter.check_packet_session(ip, Some(1), false, now));
        assert!(limiter.check_packet_session(ip, Some(1), false, now));
        assert!(!limiter.check_packet_session(ip, Some(1), false, now));

        // Başka bir oturum aynı IP'den etkilenmez.
        assert!(limiter.check_packet_session(ip, Some(2), false, now));

        // Yeni saniye penceresi sıfırlanır.
        let next_sec = now + Duration::from_millis(1100);
        assert!(limiter.check_packet_session(ip, Some(1), false, next_sec));
    }

    /// BELLEK SINIRI: takip edilen IP sayısı sınırlıdır (DoS koruması).
    #[test]
    fn tracked_ip_count_stays_bounded() {
        let mut limiter = IpRateLimiter::new(600, 5);
        let now = Instant::now();
        // Sınırı aşacak kadar sahte kaynak adresi üret.
        for i in 0..(MAX_TRACKED_IPS + 500) {
            let ip = IpAddr::V4(Ipv4Addr::new(
                ((i >> 16) & 0xFF) as u8,
                ((i >> 8) & 0xFF) as u8,
                (i & 0xFF) as u8,
                1,
            ));
            limiter.check_packet(ip, false, now);
        }
        assert!(
            limiter.records.len() <= MAX_TRACKED_IPS,
            "takip edilen IP sayısı sınırlı kalmalı, görülen: {}",
            limiter.records.len()
        );
    }

    // ── NAT / PAYLAŞIMLI IP KORUMASI (DEFECT 4) ─────────────────────────

    /// DEFECT 4 (NAT): Aynı IP (NAT) arkasındaki GÜRÜLTÜLÜ bir oyuncu,
    /// sessiz oyuncunun paketlerini düşüremez. IP bütçesi yalnızca oturumu
    /// olmayan trafik için geçerlidir; oturum açmış oyuncular kendi
    /// bütçeleriyle sınırlıdır.
    #[test]
    fn noisy_neighbour_on_same_ip_cannot_throttle_quiet_player() {
        let mut limiter = IpRateLimiter::new(600, 5);
        // IP bütçesi kasıtlı olarak çok düşük: NAT arkadaşları birbirini
        // etkilerse bu değer devreye girerdi.
        limiter.max_packets_per_sec = 10;
        limiter.max_packets_per_sec_per_session = 3;
        let ip = IpAddr::V4(Ipv4Addr::new(10, 0, 0, 42));
        let now = Instant::now();

        // Gürültülü komşu kendi oturum bütçesini tüketir.
        assert!(limiter.check_packet_session(ip, Some(1), false, now));
        assert!(limiter.check_packet_session(ip, Some(1), false, now));
        assert!(limiter.check_packet_session(ip, Some(1), false, now));
        assert!(!limiter.check_packet_session(ip, Some(1), false, now));

        // Sessiz oyuncu aynı IP'den hâlâ paket gönderebilir.
        assert!(
            limiter.check_packet_session(ip, Some(2), false, now),
            "gürültülü komşu, aynı IP'deki başka oyuncunun paketlerini düşürmemeli"
        );
        assert!(limiter.check_packet_session(ip, Some(2), false, now));
        assert!(limiter.check_packet_session(ip, Some(2), false, now));
        assert!(!limiter.check_packet_session(ip, Some(2), false, now));

        // Sessiz oyuncunun oturumu kendi bütçesiyle sınırlıdır.
        assert_eq!(limiter.tracked_session_count(), 2);
    }

    /// Kimlik doğrulanmamış flood (oturum yok) IP bütçesine tabidir; sınırsız
    /// değildir.
    #[test]
    fn unauthenticated_flood_is_bounded_by_the_ip_budget() {
        let mut limiter = IpRateLimiter::new(5, 5);
        let ip = IpAddr::V4(Ipv4Addr::new(10, 0, 0, 77));
        let now = Instant::now();

        // Oturum yok: her paket IP bütçesine yazılır.
        for _ in 0..5 {
            assert!(limiter.check_packet_session(ip, None, false, now));
        }
        assert!(
            !limiter.check_packet_session(ip, None, false, now),
            "kimlik doğrulanmamış flood sınırsız olmamalı"
        );

        // Yeni saniye penceresi sıfırlanır.
        let next_sec = now + Duration::from_millis(1100);
        assert!(limiter.check_packet_session(ip, None, false, next_sec));
    }

    /// Handshake paketleri HER ZAMAN IP bütçesine yazılır (oturum açmadan
    /// gelen kimlik doğrulama istekleri sınırlandırılmalıdır).
    #[test]
    fn handshakes_are_always_charged_to_the_ip_budget() {
        let mut limiter = IpRateLimiter::new(600, 2);
        limiter.max_packets_per_sec = 100;
        let ip = IpAddr::V4(Ipv4Addr::new(10, 0, 0, 88));
        let now = Instant::now();

        // Oturum var olsa bile handshake IP bütçesine yazılır.
        assert!(limiter.check_packet_session(ip, Some(1), true, now));
        assert!(limiter.check_packet_session(ip, Some(1), true, now));
        assert!(!limiter.check_packet_session(ip, Some(1), true, now));
    }

    /// Takip edilen oturum sayısı sınırlıdır (bellek / DoS koruması).
    #[test]
    fn tracked_session_count_stays_bounded() {
        let mut limiter = IpRateLimiter::new(600, 5);
        let now = Instant::now();
        let ip = IpAddr::V4(Ipv4Addr::new(10, 0, 0, 99));
        for sid in 0..(MAX_TRACKED_SESSIONS + 500) {
            limiter.check_packet_session(ip, Some(sid as u32), false, now);
        }
        assert!(
            limiter.tracked_session_count() <= MAX_TRACKED_SESSIONS,
            "takip edilen oturum sayısı sınırlı kalmalı, görülen: {}",
            limiter.tracked_session_count()
        );
    }

    #[test]
    fn live_directory_query_is_rate_limited_per_ip() {
        let mut limiter = IpRateLimiter::new(600, 5);
        let ip = IpAddr::V4(Ipv4Addr::new(198, 51, 100, 23));
        let now = Instant::now();

        for _ in 0..DEFAULT_MAX_DIRECTORY_QUERIES_PER_SEC {
            assert!(limiter.check_directory_query(ip, now));
        }
        // Further unauthenticated directory queries in the same second are dropped (amplification protection)
        assert!(!limiter.check_directory_query(ip, now));
        assert!(!limiter.check_directory_query(ip, now));

        // Resets after 1-second window
        assert!(limiter.check_directory_query(ip, now + Duration::from_millis(1100)));
    }
}

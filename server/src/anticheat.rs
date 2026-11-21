//! server/src/anticheat.rs
//!
//! TruckRoadMP – sunucu taraflı hile koruması (Speed / Teleport / Fly / FakeLag / SuperBrake).
//!
//! Tasarım ilkeleri
//! ----------------
//! * Hot path (`validate`) heap allocation YAPMAZ: tüm oyuncu durumu sabit boyutlu bir struct'tır,
//!   ring buffer'lar sabit dizidir, string/format yoktur.
//! * Thread-safe: durum 16 parçaya (shard) bölünmüş `Mutex<HashMap>` içinde tutulur, kilit süresi
//!   mikrosaniye mertebesindedir. `AntiCheatEngine: Send + Sync` → `Arc` ile paylaşılır.
//! * Güvenilir zaman SADECE sunucunun `Instant` saatidir. İstemci `timestamp_ms` değeri yalnızca
//!   "saat sapması" (fake-lag) analizinde ve ivme penceresinde kullanılır; hız/mesafe kararı
//!   istemci saatine güvenmez.
//! * İstemciden gelen HİÇBİR bayrak (ör. `FLAG_GHOST_MODE`) anti-cheat kararına girdi olmaz.
//!   "Hayalet modu", "yeniden doğuş" ve "ışınlanma" gibi durumların tamamı SUNUCU tarafından
//!   (`authorize_respawn` / `authorize_teleport`) yetkilendirilir; istemci kendi bayrağını
//!   ayarlayarak hız/konum kontrolünden kaçamaz.
//!
//! Neden "hız = mesafe / dt" yerine hareket bütçesi (movement budget)?
//! -------------------------------------------------------------------
//! UDP jitter'ı yüzünden iki paket 1 ms arayla gelebilir; naif `dist / dt` bu durumda meşru
//! oyuncuda bile 1000+ m/s hesaplar. Bunun yerine her oyuncunun sunucu saatiyle dolan bir
//! "metre bütçesi" vardır (dolum hızı = izin verilen azami hız, tavan = `burst_budget_secs`).
//! Her paket aldığı mesafeyi bütçeden harcar. Sonuç: uzun vadeli ortalama hız HER ZAMAN
//! `max_speed_kph * tolerance` değerini geçemez, ama jitter/burst meşru oyuncuyu cezalandırmaz.

use std::collections::HashMap;
use std::fmt;
use std::hash::{BuildHasherDefault, Hasher};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::time::Instant;

use truckroad_shared::PlayerSyncPacket;

const PACKET_MAGIC: u32 = 0x504D_5254; // "TRMP"
const PACKET_TYPE_PLAYER_SYNC: u8 = 0x05;

const SHARDS: usize = 16;
const BURST_RING: usize = 32;
const KPH_TO_MPS: f64 = 1.0 / 3.6;

/// Resume (ağ takılması sonrası) rebaseline'ında kabul edilecek sıçramanın "fiziksel tutarlılık"
/// çarpanı: sıçrama `vmax * dt_gap * RESUME_SPEED_MARGIN` ile sınırlanır.
/// 1.0 = tam olarak sunucu hız limiti. 1.5, ağ gecikmesinin AZALDIĞI durumlarda (paket
/// kuyruğu boşalırken) meşru oyuncunun haksız yere cezalandırılmaması için küçük bir pay
/// bırakır. Bu pay "dur-paussla-ışınlan" hile desenini en fazla 1.5x hız limitine çeker;
/// sınırsız (500 m) bir sıçrama bu çarpan olmadan ~1200 km/s'lik bir hile açığıdır.
const RESUME_SPEED_MARGIN: f64 = 1.5;

/// Sunucu grace penceresinde "yeniden konumlandırma" paketi olarak sayılacak asgari
/// sıçrama (m). Bu eşiğin altındaki hareketler (ör. servisten çıkış) grace'i tüketmez;
/// oyuncu normal kontrollerle devam eder ve grace ileride kullanılabilir kalır.
const GRACE_REPOSITION_MIN_M: f64 = 50.0;

// ───────────────────────────── Genel tipler ─────────────────────────────

/// Tespit edilen ihlal türü.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Violation {
    /// Hız sınırı aşıldı (bildirilen hız veya konumdan türetilen hız).
    SpeedHack,
    /// Ağır vasıta ivme/yavaşlama zarfı aşıldı (Super Brake dahil).
    Acceleration,
    /// Tek seferde hareket bütçesinin tamamını aşan sıçrama.
    Teleport,
    /// Uçma / zıplama / havada asılı kalma.
    FlyHack,
    /// Paketler wall-clock'tan sapıyor (bekletilmiş / gecikmeli paket).
    FakeLag,
    /// Kısa pencerede aşırı paket yığılması.
    PacketBurst,
    /// İstemci saati geriye gitti.
    TimestampTamper,
    /// Bozuk paket: NaN/Inf, dünya sınırı dışı, yanlış magic/id.
    InvalidData,
}

impl Violation {
    /// Ceza puanı. Varsayılan kick eşiği 12'dir.
    #[inline]
    pub const fn weight(self) -> u32 {
        match self {
            Violation::Teleport => 6,
            Violation::InvalidData => 6,
            Violation::FlyHack => 4,
            Violation::SpeedHack => 3,
            Violation::TimestampTamper => 3,
            Violation::Acceleration => 2,
            Violation::FakeLag => 2,
            Violation::PacketBurst => 1,
        }
    }
}

impl fmt::Display for Violation {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Violation::SpeedHack => "SpeedHack",
            Violation::Acceleration => "Acceleration",
            Violation::Teleport => "Teleport",
            Violation::FlyHack => "FlyHack",
            Violation::FakeLag => "FakeLag",
            Violation::PacketBurst => "PacketBurst",
            Violation::TimestampTamper => "TimestampTamper",
            Violation::InvalidData => "InvalidData",
        })
    }
}

/// `validate` sonucu: çağıran taraf ne yapmalı?
#[allow(dead_code)]
#[derive(Debug, Clone, Copy)]
pub enum Action {
    /// Paket temiz: `session.last_sync = Some(pkt)` yap ve diğer oyunculara yayınla.
    Accept,
    /// Paketi sessizce yok say (tekrar/eski sequence, bayat paket, burst). Yayınlama.
    Drop,
    /// Paketi yayınlama; oyuncuyu bu son geçerli konuma geri çek (rubberband).
    Rollback(PlayerSyncPacket),
    /// Ceza eşiği aşıldı: oyuncuyu at.
    Kick(Violation),
}

/// Thread-safe snapshot of cumulative anti-cheat violation and enforcement counters.
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct AntiCheatStats {
    pub speed_hack: u64,
    pub teleport: u64,
    pub acceleration: u64,
    pub fly_hack: u64,
    pub invalid_data: u64,
    pub fake_lag: u64,
    pub packet_burst: u64,
    pub timestamp_tamper: u64,
    pub rollbacks: u64,
    pub kicks: u64,
}

#[allow(dead_code)]
impl AntiCheatStats {
    /// Total violations recorded across all violation categories.
    pub fn total_violations(&self) -> u64 {
        self.speed_hack
            + self.teleport
            + self.acceleration
            + self.fly_hack
            + self.invalid_data
            + self.fake_lag
            + self.packet_burst
            + self.timestamp_tamper
    }

    /// Running violation total for a specific `Violation` kind.
    pub fn count_for(&self, viol: Violation) -> u64 {
        match viol {
            Violation::SpeedHack => self.speed_hack,
            Violation::Teleport => self.teleport,
            Violation::Acceleration => self.acceleration,
            Violation::FlyHack => self.fly_hack,
            Violation::InvalidData => self.invalid_data,
            Violation::FakeLag => self.fake_lag,
            Violation::PacketBurst => self.packet_burst,
            Violation::TimestampTamper => self.timestamp_tamper,
        }
    }
}

#[derive(Default)]
struct AtomicStats {
    speed_hack: AtomicU64,
    teleport: AtomicU64,
    acceleration: AtomicU64,
    fly_hack: AtomicU64,
    invalid_data: AtomicU64,
    fake_lag: AtomicU64,
    packet_burst: AtomicU64,
    timestamp_tamper: AtomicU64,
    rollbacks: AtomicU64,
    kicks: AtomicU64,
}

impl AtomicStats {
    #[inline]
    fn record_violation(&self, viol: Violation) {
        let counter = match viol {
            Violation::SpeedHack => &self.speed_hack,
            Violation::Teleport => &self.teleport,
            Violation::Acceleration => &self.acceleration,
            Violation::FlyHack => &self.fly_hack,
            Violation::InvalidData => &self.invalid_data,
            Violation::FakeLag => &self.fake_lag,
            Violation::PacketBurst => &self.packet_burst,
            Violation::TimestampTamper => &self.timestamp_tamper,
        };
        counter.fetch_add(1, Ordering::Relaxed);
    }

    #[inline]
    fn count_for(&self, viol: Violation) -> u64 {
        let counter = match viol {
            Violation::SpeedHack => &self.speed_hack,
            Violation::Teleport => &self.teleport,
            Violation::Acceleration => &self.acceleration,
            Violation::FlyHack => &self.fly_hack,
            Violation::InvalidData => &self.invalid_data,
            Violation::FakeLag => &self.fake_lag,
            Violation::PacketBurst => &self.packet_burst,
            Violation::TimestampTamper => &self.timestamp_tamper,
        };
        counter.load(Ordering::Relaxed)
    }

    fn snapshot(&self) -> AntiCheatStats {
        AntiCheatStats {
            speed_hack: self.speed_hack.load(Ordering::Relaxed),
            teleport: self.teleport.load(Ordering::Relaxed),
            acceleration: self.acceleration.load(Ordering::Relaxed),
            fly_hack: self.fly_hack.load(Ordering::Relaxed),
            invalid_data: self.invalid_data.load(Ordering::Relaxed),
            fake_lag: self.fake_lag.load(Ordering::Relaxed),
            packet_burst: self.packet_burst.load(Ordering::Relaxed),
            timestamp_tamper: self.timestamp_tamper.load(Ordering::Relaxed),
            rollbacks: self.rollbacks.load(Ordering::Relaxed),
            kicks: self.kicks.load(Ordering::Relaxed),
        }
    }
}

/// Sabitler. Hepsi sunucu config dosyasından doldurulabilir.
#[derive(Debug, Clone)]
pub struct AntiCheatConfig {
    /// İzin verilen taban azami hız (km/s). Varsayılan 130.
    pub max_speed_kph: f64,
    /// Hız sınırına çarpan tolerans (fizik motoru gürültüsü). 1.05 = %5.
    pub speed_tolerance: f64,
    /// Yokuş aşağı yerçekimi serbest salınım ek hız tavanı (km/s).
    pub downhill_boost_kph: f64,
    /// Konum karşılaştırmasında sabit pay (metre).
    pub position_slack_m: f64,
    /// Hareket bütçesi tavanı: "kaç saniyelik azami hızda yol biriktirilebilir".
    /// Aynı zamanda tek paketteki azami sıçrama = `vmax * bu değer`.
    pub burst_budget_secs: f64,
    /// Gerçek bir duraklamadan sonra kabul edilen AZAMİ sıçrama (metre).
    /// Bu sınırın üstündeki bir sıçrama teleport sayılır (hile değil, hata).
    pub max_resync_jump_m: f64,
    /// Yeni bir taban çizgisi (rebaseline) kurulması için gereken minimum
    /// boşluk (saniye). Bu eşiğin ÜSTÜNDEKİ bir boşluk, oyuncunun o sürede
    /// gerçekten yol almış olabileceği anlamına gelir.
    ///
    /// NOT: Çok geniş bir eşik (örn. 1.5 sn) meşru sürücüleri gereksiz yere
    /// rebaseline eder ve yokuş momentumunu kaybettirir. 5 saniye, gerçek bir
    /// ağ kesintisi ile normal bir gecikme arasındaki makul sınırıdır.
    pub max_resync_gap_secs: f64,
    /// Hız ihlali (SpeedHack) cezasının tekrar yazılması için gereken süre (ms).
    /// Tek bir ağ duraklaması tek bir ceza üretmelidir, paket başına bir tane değil.
    pub speed_strike_cooldown_ms: u64,
    /// Momentum (eylemsizlik) tavanının istemci bildirilen hızla yükseltilmesine
    /// izin verilen azami süre (ms). Bu süre dolduğunda tavan sertçe `max_speed_kph`
    /// değerine döner - istemci kendi hız sınırını kendisi yükseltemez.
    pub momentum_grace_ms: u64,
    /// Bütçe yenilemesinde kullanılabilecek istemci zaman DELTASININ azami
    /// değeri (saniye). 60 Hz'de beklenen delta ~0.0167 s'dir. Bu sınır,
    /// hilecinin kendi saatini ileri atlayarak hareket bütçesini şişirmesini
    /// engeller: delta ne kadar büyük olursa olsun bu değerle sınırlanır.
    pub max_client_dt_secs: f64,

    /// Pozitif ivme sınırı (m/s²). Varsayılan 9.0.
    pub max_accel_mps2: f64,
    /// Yavaşlama sınırı (m/s²). Çarpışmalar sert yavaşlatır; 30 m/s² (~3g) tolerans verir,
    /// Super Brake (0.01 sn'de 0 m/s) yine yakalanır.
    pub max_decel_mps2: f64,
    /// İvme ölçüm penceresi (ms). Jitter'ı yutmak için ≥ 80 önerilir.
    pub accel_window_ms: u32,

    /// Azami dikey tırmanış hızı (m/s) – tek paket sıçramasını yakalar.
    pub max_climb_mps: f64,
    /// Fiziksel olarak mümkün azami yol eğimi (dy / yatay mesafe). 0.35 ≈ %35.
    pub max_grade: f64,
    /// Eğim payının üstündeki net irtifa kazancı bu değeri aşarsa FlyHack (metre).
    pub lift_limit_m: f64,
    /// Kazanç kovasının sızma hızı (m/s) – meşru zıplama/çarpışma sıçramaları için.
    pub lift_leak_mps: f64,
    /// Zemin yüksekliği sağlayıcısı varsa: bu kadar metreden yüksek = havada.
    pub airborne_clearance_m: f64,
    /// ...ve bu süreden uzun havada kalırsa FlyHack (ms).
    pub max_airborne_ms: u32,

    /// Burst penceresi (ms) ve pencerede izin verilen azami paket sayısı - 1.
    pub burst_window_ms: u32,
    /// Pencerede bu kadar veya daha fazla paket = burst (2..=32).
    pub burst_max_packets: usize,
    /// Saat sapması bu değeri aşarsa paket bayattır (ms).
    pub max_delay_ms: u32,
    /// İstemci kristal sapması için taban ofsetinin yukarı sızma hızı (µs/s).
    /// 50_000 = 50 ms/s: geçici bir gecikme artışı (VPN, hücresel veri, yoğun ağ) saniyeler
    /// içinde normale döner. Eski 200 µs/s değeri bir 2.5 sn'lik gecikme artışının
    /// ~3.5 saatte (12_500 sn) sönmesi anlamına geliyordu ve oyuncuyu saatlerce kilitliyordu.
    pub clock_leak_us_per_s: i64,
    /// Lag/burst ihlali için ceza puanı en sık bu aralıkla yazılır (ms).
    pub lag_strike_cooldown_ms: u32,

    /// Resume (ağ takılması sonrası yeniden başlama) rebaseline'ı için azami
    /// sessizlik (s). Bu süreden uzun bir boşluk, bağlantının koptuğu / ekranın
    /// kapandığı anlamına gelir; oyuncu yeni el açmalıdır. Sınırsız bırakılırsa
    /// hileci "uzun bekle, sonra ışınlan" hilesini sınırsız kullanabilirdi.
    pub max_resume_gap_secs: f64,

    /// Ölçülen gecikme (ping) başına ek tolerans çarpanı (saniye başına).
    /// 0.5 → 300 ms'lik gecikmede hareket bütçesi %15 genişler (jitter payı).
    /// Değer 0 ise ping toleransı uygulanmaz.
    pub ping_tolerance_per_sec: f64,

    /// Dünya koordinat sınırı (|x|,|y|,|z| ≤ bu). Bozuk/NaN koordinat koruması.
    pub world_limit_m: f64,
    /// Bu ceza puanına ulaşan oyuncu atılır.
    pub kick_threshold: u32,
    /// İhlalsiz geçen her bu kadar saniyede 1 puan silinir.
    pub strike_decay_secs: u32,

    /// Meşru ETS2 feribot / hızlı seyahat geçişi için geçiş öncesi ve sonrası
    /// azami hız (km/s). Sadece durgun araçlar (< 5 km/s) geçiş yapabilir.
    pub fast_travel_max_speed_kph: f64,
    /// Meşru ETS2 feribot / hızlı seyahat geçişi için gereken asgari yükleme
    /// ekranı duraklaması (saniye). Varsayılan 2.0 s.
    pub fast_travel_min_pause_secs: f64,
    /// Bölge-dışı (unlisted ferry/fast-travel) geçişler arası asgari bekleme
    /// süresi (saniye). Tekrarlanan dur-ışınlan hilelerini engeller. Varsayılan 60 s.
    pub fast_travel_cooldown_secs: u64,
}

impl Default for AntiCheatConfig {
    fn default() -> Self {
        Self {
            max_speed_kph: 130.0,
            speed_tolerance: 1.05,
            downhill_boost_kph: 85.0, // Ağır tonaj ve dik inişlerde 200-215 km/s'ye kadar tam fiziksel tolerans
            position_slack_m: 2.0,
            burst_budget_secs: 1.5,
            // Bir duraklamadan sonra kabul edilen azami sıçrama: 500 m. Bir oyuncu
            // 500 m'den fazla "zıplarsa" bu artık bir ağ gecikmesi değildir.
            max_resync_jump_m: 500.0,
            // 5 saniyeden uzun bir boşluk yeni taban çizgisi gerektirir.
            max_resync_gap_secs: 5.0,
            // Aynı ağ olayından üretilen paket yığını tek bir ceza üretir.
            speed_strike_cooldown_ms: 2000,
            // Momentum tavanı en fazla 5 saniye yüksek kalabilir. Bu süre,
            // yokuş inişinden sonra düz yolda momentumun sürdürülmesi için
            // gereken fiziksel süreyi kapsar (ağır tonaj 200 km/s'den 130'a
            // doğal sürtünmeyle iner) ama istemciye sınırsız bir hız payı
            // vermez: hileci kendi bildirdiği hızla tavanı yükseltemez.
            momentum_grace_ms: 5_000,
            // İstemci zaman deltası en fazla 0.25 s ile sınırlanır (60 Hz için
            // beklenen ~0.017 s). Bu, ağ duraklamasından sonra gelen catch-up
            // paketlerinin bütçeyi doğru doldurmasını sağlar.
            max_client_dt_secs: 0.25,

            max_accel_mps2: 18.0,
            max_decel_mps2: 45.0,
            accel_window_ms: 100,

            max_climb_mps: 100.0,
            max_grade: 1.10,
            lift_limit_m: 8.0,
            lift_leak_mps: 1.0,
            airborne_clearance_m: 3.0,
            max_airborne_ms: 4000,

            burst_window_ms: 100,
            burst_max_packets: 10,
            max_delay_ms: 2500,
            // Fake-lag / paket yığını ihlali: Taban ofset çok hızlı toparlanmalı.
            //
            // ESKİ DEĞER: 200 µs/s -> 2.5 saniyelik bir gecikme artışının
            // toparlanması 12500 saniye (3.5 SAAT) sürüyordu. Oyuncu bu süre
            // boyunca "gecikmeli" görünüyor ve her paketi düşürülüyordu.
            // YENİ DEĞER: 50 ms/s -> aynı gecikme 50 saniyede toparlanır.
            clock_leak_us_per_s: 50_000,
            lag_strike_cooldown_ms: 1000,

            // Resume (ağ takılması sonrası yeniden başlama) en fazla 30 saniyelik
            // bir sessizlik için geçerlidir. Daha uzun bir boşluk bağlantının
            // koptuğu anlamına gelir → oyuncu yeni el açmalıdır.
            max_resume_gap_secs: 30.0,
            // Ölçülen ping başına tolerans: 300 ms ping -> bütçe %15 daha geniş.
            ping_tolerance_per_sec: 0.5,

            world_limit_m: 2_000_000.0,
            kick_threshold: 12,
            strike_decay_secs: 8,
            fast_travel_max_speed_kph: 5.0,
            fast_travel_min_pause_secs: 2.0,
            fast_travel_cooldown_secs: 60,
        }
    }
}

/// İsteğe bağlı: harita yükseklik verisi. Verirsen "havada asılı kalma" (hover fly) tespit edilir;
/// vermezsen yalnızca tırmanış/zıplama tabanlı tespit çalışır (sunucu zemini bilmez).
pub trait TerrainProvider: Send + Sync {
    /// (x, z) noktasındaki zemin yüksekliği; bilinmiyorsa `None`.
    fn ground_y(&self, x: f64, z: f64) -> Option<f64>;
}

// ───────────────────────────── Oyuncu durumu ─────────────────────────────

/// Sabit boyutlu, heap kullanmayan oyuncu durumu.
struct PlayerState {
    exempt: bool,
    strikes: u32,
    last_decay_us: u64,

    // sequence / saat
    seen_seq: bool,
    last_seq: u32,
    last_client_ms: u32,
    client_time_us: i64, // istemci saatinin ilk pakete göre birikimli değeri
    base_offset_us: i64, // en iyi (en düşük) sunucu-istemci ofseti
    last_clock_us: u64,
    last_lag_strike_us: Option<u64>,

    // burst ring
    arrivals: [u64; BURST_RING],
    arr_head: usize,
    arr_len: usize,

    // doğrulanmış taban çizgisi
    last_valid: Option<PlayerSyncPacket>,
    kin_us: u64,
    move_budget_m: f64,
    climb_budget_m: f64,
    lift_bucket_m: f64,
    air_since_us: Option<u64>,
    accel_ref_v: f64,
    accel_ref_client_us: i64,

    /// SUNUCU tarafından verilen meşru geçiş (doğma / respawn / servis ışınlaması).
    /// Bu süre boyunca gelen paket yeni taban çizgisi olarak kabul edilir.
    /// İSTEMCİ bayraklarına ASLA güvenilmez - `flags` alanı tamamen istemci
    /// kontrolündedir ve hileci tarafından değiştirilebilir.
    grace_until_us: Option<u64>,

    /// Sunucu tarafından ÖLÇÜLEN gecikme (ping, ms). 0 = henüz ölçülmedi.
    /// Hareket bütçesinin genişletilmesinde kullanılır: yüksek gecikmede
    /// jitter payı artar, böylece 300 ms'lik bir oyuncu 5 ms'lik oyuncuyla
    /// aynı toleransı almaz.
    ping_ms: u32,

    /// Hız ihlali (SpeedHack) için son ceza anı: aynı ağ duraklamasından
    /// kaynaklanan paket yığınının her biri ayrı ceza puanı yazmasın.
    last_speed_strike_us: Option<u64>,

    /// Momentum tavanının ne kadar süre daha yüksek kalabileceği (sunucu saati).
    momentum_grace_until_us: u64,
    /// Bir önceki paketin İSTEMCİ zaman damgası (µs cinsinden birikimli).
    /// Bütçe yenilemesinde kullanılan delta = client_time_us - prev_client_time_us
    /// şeklinde hesaplanır; ivme referansı (`accel_ref_client_us`) bunun için
    /// KULLANILMAZ, çünkü ivme penceresi kendi kopyasını tutar.
    prev_client_time_us: i64,

    /// Son bölge-dışı feribot / hızlı seyahat geçişi anı (sunucu saati, µs).
    /// 60 sn bekleme süresiyle açık otoyolda tekrarlanan dur-ışınlan hilelerini engeller.
    last_fast_travel_us: Option<u64>,

    /// Yüksek hızda imkânsız ani yön tersine çevirmeyi (180° vektör çevirme)
    /// yakalamak için önceki kabul edilen yatay hız vektörü (m/s).
    last_vx: f64,
    last_vz: f64,
    has_vel: bool,
}

impl PlayerState {
    fn new(exempt: bool) -> Self {
        Self {
            exempt,
            strikes: 0,
            last_decay_us: 0,
            seen_seq: false,
            last_seq: 0,
            last_client_ms: 0,
            client_time_us: 0,
            base_offset_us: 0,
            last_clock_us: 0,
            last_lag_strike_us: None,
            arrivals: [0; BURST_RING],
            arr_head: BURST_RING - 1,
            arr_len: 0,
            last_valid: None,
            kin_us: 0,
            move_budget_m: 0.0,
            climb_budget_m: 0.0,
            lift_bucket_m: 0.0,
            air_since_us: None,
            accel_ref_v: 0.0,
            accel_ref_client_us: 0,
            grace_until_us: None,
            ping_ms: 0,
            last_speed_strike_us: None,
            momentum_grace_until_us: 0,
            prev_client_time_us: 0,
            last_fast_travel_us: None,
            last_vx: 0.0,
            last_vz: 0.0,
            has_vel: false,
        }
    }
}

/// Oyuncu id'leri sunucu tarafından atandığı için SipHash'e gerek yok; hızlı çarpımlı hash.
#[derive(Default)]
struct IdHasher(u64);

impl Hasher for IdHasher {
    #[inline]
    fn finish(&self) -> u64 {
        self.0
    }
    #[inline]
    fn write(&mut self, bytes: &[u8]) {
        for &b in bytes {
            self.0 = (self.0 << 8) | u64::from(b);
        }
    }
    #[inline]
    fn write_u32(&mut self, i: u32) {
        self.0 = u64::from(i).wrapping_mul(0x9E37_79B9_7F4A_7C15);
    }
}

type Shard = HashMap<u32, PlayerState, BuildHasherDefault<IdHasher>>;

enum Reject {
    Drop,
    Rollback,
}

// ───────────────────────────── Motor ─────────────────────────────

pub struct AntiCheatEngine {
    cfg: AntiCheatConfig,
    epoch: Instant,
    shards: [Mutex<Shard>; SHARDS],
    terrain: Option<Arc<dyn TerrainProvider>>,
    stats: AtomicStats,
}

// Derleme zamanı garanti: motor thread'ler arası paylaşılabilir.
const _: fn() = || {
    fn assert_send_sync<T: Send + Sync>() {}
    assert_send_sync::<AntiCheatEngine>();
};

#[allow(dead_code)]
impl AntiCheatEngine {
    pub fn new(cfg: AntiCheatConfig) -> Self {
        Self {
            cfg,
            epoch: Instant::now(),
            shards: std::array::from_fn(|_| {
                Mutex::new(Shard::with_capacity_and_hasher(64, Default::default()))
            }),
            terrain: None,
            stats: AtomicStats::default(),
        }
    }

    /// Thread-safe snapshot of cumulative violation, rollback, and kick counters.
    pub fn stats_snapshot(&self) -> AntiCheatStats {
        self.stats.snapshot()
    }

    /// Current running violation total for a specific `Violation` kind.
    pub fn violation_count(&self, viol: Violation) -> u64 {
        self.stats.count_for(viol)
    }

    pub fn with_terrain(mut self, terrain: Arc<dyn TerrainProvider>) -> Self {
        self.terrain = Some(terrain);
        self
    }

    pub fn config(&self) -> &AntiCheatConfig {
        &self.cfg
    }

    // ── Oyuncu yaşam döngüsü ──

    /// Oyuncu oturumu açıldığında çağır. `exempt = session.is_admin` verebilirsin
    /// (muaf oyuncularda yalnızca bozuk veri/sequence kontrolü yapılır).
    ///
    /// **IDEMPOTENT**: Oyuncu zaten kayıtlıysa mevcut durumu KORUNUR. Aksi halde
    /// hileci, ceza puanlarını sıfırlamak için saniyede 5 kez yeniden handshake
    /// yapabilirdi (eski davranış `PlayerState::new` ile durumu tamamen
    /// değiştiriyordu). Yalnızca gerçekten yeni oyuncular yeni durum alır.
    pub fn register_player(&self, id: u32, exempt: bool) {
        let mut shard = self.shard(id);
        if let Some(st) = shard.get_mut(&id) {
            // Oyuncu zaten var: sadece muafiyet bayrağını tazele, CEZA PUANLARINI
            // ve konum geçmişini SIFIRLAMA.
            st.exempt = exempt;
            return;
        }
        shard.insert(id, PlayerState::new(exempt));
    }

    /// Oyuncu ayrıldığında / timeout olduğunda çağır.
    pub fn remove_player(&self, id: u32) {
        self.shard(id).remove(&id);
    }

    pub fn set_exempt(&self, id: u32, exempt: bool) {
        if let Some(st) = self.shard(id).get_mut(&id) {
            st.exempt = exempt;
        }
    }

    /// SUNUCUNUN verdiği meşru geçiş (doğma / respawn / servis ışınlaması) öncesi çağır:
    /// oyuncunun bir sonraki geçerli paketi yeni taban çizgisi olarak kabul edilir.
    pub fn authorize_teleport(&self, id: u32) {
        if let Some(st) = self.shard(id).get_mut(&id) {
            st.last_valid = None;
            st.air_since_us = None;
        }
    }

    /// SUNUCU tarafından verilen meşru geçiş için zamanlı muafiyet açar.
    ///
    /// Bu muafiyet `grace_secs` saniye boyunca gelen paketlerin yeni taban çizgisi
    /// olarak kabul edilmesini sağlar (respawn, garajdan çıkış, hile motoru hatası).
    ///
    /// **GÜVENLİK NOTU**: Muafiyet YALNIZCA sunucu tarafından verilebilir.
    /// İstemcinin gönderdiği `flags` alanındaki `FLAG_GHOST_MODE` biti
    /// doğrulama kararlarında ASLA kullanılmaz - o bit tamamen istemci
    /// kontrolündedir ve hileci tarafından kalıcı olarak açılabilir.
    ///
    /// Muafiyet TEK SEFERLİK bir yeniden tabanlama hakkıdır: kullanıldığında ilk
    /// pakette tüketilir. Aksi halde 15 saniyelik bir doğma penceresi, istemci
    /// bayrağından daha iyi olmayan bir "ücretsiz ışınlama" penceresi olurdu.
    pub fn grant_grace(&self, id: u32, grace_secs: u64) {
        let now_us = self.now_us();
        if let Some(st) = self.shard(id).get_mut(&id) {
            st.grace_until_us = Some(now_us + grace_secs * 1_000_000);
            st.move_budget_m = 0.0;
            st.climb_budget_m = 0.0;
        }
    }

    /// `grant_grace` için daha açık isimli varyant: sunucu meşru bir yeniden
    /// doğuş / konum değişimi (spawn, respawn, garaj→yol) bildiğinde çağrılır.
    pub fn authorize_respawn(&self, id: u32, grace_secs: u64) {
        self.grant_grace(id, grace_secs);
    }

    /// Grace (yeniden tabanlama) penceresini belirli bir ana kadar uzatır.
    /// `until` sunucu saatidir (`Instant::now() + Duration::...`).
    pub fn set_grace_until(&self, id: u32, until: Instant) {
        let until_us = until
            .saturating_duration_since(self.epoch)
            .as_micros() as u64;
        if let Some(st) = self.shard(id).get_mut(&id) {
            st.grace_until_us = Some(st.grace_until_us.map_or(until_us, |t| t.max(until_us)));
            st.move_budget_m = 0.0;
            st.climb_budget_m = 0.0;
        }
    }

    /// Sunucu tarafında ölçülen gecikme (ping) bilgisini anti-cheat motoruna yazar.
    /// Yüksek gecikmede hareket bütçesi biraz genişletilir (jitter payı).
    /// `ping_ms = 0` "bilinmiyor" anlamına gelir (tolerans uygulanmaz).
    pub fn set_ping(&self, id: u32, ping_ms: u32) {
        if let Some(st) = self.shard(id).get_mut(&id) {
            st.ping_ms = ping_ms;
        }
    }

    /// Günlükleme / admin paneli için mevcut ceza puanı.
    pub fn strikes(&self, id: u32) -> Option<u32> {
        self.shard(id).get(&id).map(|s| s.strikes)
    }

    // ── Doğrulama ──

    /// Ana giriş noktası. `now` = paketin sunucuya VARIŞ anı (`Instant::now()` recv'den hemen sonra).
    #[inline]
    pub fn validate(&self, player_id: u32, packet: &PlayerSyncPacket, now: Instant) -> Action {
        self.validate_verbose(player_id, packet, now).0
    }

    /// `validate` ile aynı, ek olarak log için ihlal türünü de döndürür.
    pub fn validate_verbose(
        &self,
        player_id: u32,
        packet: &PlayerSyncPacket,
        now: Instant,
    ) -> (Action, Option<Violation>) {
        let now_us = now.saturating_duration_since(self.epoch).as_micros() as u64;
        let mut guard = self.shard(player_id);
        match guard.get_mut(&player_id) {
            Some(st) => self.evaluate(st, player_id, now_us, packet),
            None => (Action::Drop, None), // kayıtsız oyuncu
        }
    }

    // ── İç mantık ──

    #[inline]
    fn shard(&self, id: u32) -> MutexGuard<'_, Shard> {
        self.shards[(id as usize) % SHARDS]
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
    }

    /// Sunucunun kendi monotonik saati (mikrosaniye). Tüm zamanlama kararları
    /// BUNU kullanır - istemci saatine asla güvenilmez.
    #[inline]
    fn now_us(&self) -> u64 {
        self.epoch.elapsed().as_micros() as u64
    }

    #[inline]
    fn vmax_mps(&self) -> f64 {
        self.cfg.max_speed_kph * self.cfg.speed_tolerance * KPH_TO_MPS
    }

    fn evaluate(
        &self,
        st: &mut PlayerState,
        player_id: u32,
        now_us: u64,
        p: &PlayerSyncPacket,
    ) -> (Action, Option<Violation>) {
        let cfg = &self.cfg;
        self.decay(st, now_us);

        // `packed` struct: alanları referans değil KOPYA olarak oku.
        let magic = p.magic;
        let ptype = p.packet_type;
        let pid = p.player_id;
        let seq = p.sequence;
        let ts = p.timestamp_ms;
        let (x, y, z) = (p.pos_x, p.pos_y, p.pos_z);
        let (heading, pitch, roll) = (p.heading, p.pitch, p.roll);
        let (speed_kph, steer) = (p.speed_kph, p.steer_angle);
        let wheel_rot = p.wheel_rotation;
        let (trl_yaw, trl_pitch) = (p.trailer_yaw, p.trailer_pitch);
        let (tx, ty, tz) = (p.trailer_pos_x, p.trailer_pos_y, p.trailer_pos_z);

        // 0) Yapısal doğrulama + NaN/Inf + dünya sınırı (durumu zehirlemesin).
        //    pos, trailer_pos, heading, pitch, roll, speed_kph, steer_angle, wheel_rotation
        //    tamamı sonluluk ve dünya sınırı açısından doğrulanır.
        let lim = cfg.world_limit_m;
        let sane = magic == PACKET_MAGIC
            && ptype == PACKET_TYPE_PLAYER_SYNC
            && pid == player_id
            && x.is_finite()
            && y.is_finite()
            && z.is_finite()
            && x.abs() <= lim
            && y.abs() <= lim
            && z.abs() <= lim
            && tx.is_finite()
            && ty.is_finite()
            && tz.is_finite()
            && tx.abs() <= lim
            && ty.abs() <= lim
            && tz.abs() <= lim
            && heading.is_finite()
            && pitch.is_finite()
            && roll.is_finite()
            && speed_kph.is_finite()
            && steer.is_finite()
            && steer.abs() <= 1.5
            && wheel_rot.is_finite()
            && trl_yaw.is_finite()
            && trl_pitch.is_finite();
        if !sane {
            return self.penalize(st, Violation::InvalidData, now_us, Reject::Drop);
        }

        // 0b) Dorse açı sınırı: sonlu ancak fiziksel aralığın dışındaki dorse
        //     eklem açıları ceza yazılmadan düşürülür (jackknife/istemci hatası).
        if trl_yaw.abs() > 120.0 || trl_pitch.abs() > 90.0 {
            return (Action::Drop, None);
        }

        // 1) Sequence: tekrar / eski paket → sessizce at (UDP'de yeniden sıralama meşrudur).
        if st.seen_seq {
            let d = seq.wrapping_sub(st.last_seq) as i32;
            if d <= 0 {
                return (Action::Drop, None);
            }
        }

        // 2) İstemci saati takibi (wrapping u32 ms → i64 µs).
        if !st.seen_seq {
            st.client_time_us = 0;
            st.base_offset_us = now_us as i64;
            st.last_clock_us = now_us;
            st.kin_us = now_us;
        } else {
            let dms = ts.wrapping_sub(st.last_client_ms) as i32;
            if dms < 0 && ts != 0 {
                st.last_seq = seq;
                return self.penalize(st, Violation::TimestampTamper, now_us, Reject::Drop);
            }
            if ts == 0 || (dms == 0 && speed_kph.abs() < 1.0) {
                // If client timestamp is uninitialized or player is stationary in menu/loading:
                let elapsed_clock = now_us.saturating_sub(st.last_clock_us) as i64;
                st.client_time_us += elapsed_clock;
            } else {
                st.client_time_us += i64::from(dms) * 1_000;
            }
        }
        // Önceki paketin istemci zamanı saklanır: bütçe yenilemesi için
        // paketler arası DELTA kullanılır (ağ olayından sonra catch-up burst'ta
        // sunucu saati çöker ama istemci deltası gerçek süreyi yansıtır).
        let client_delta_us = st.client_time_us - st.prev_client_time_us;
        st.prev_client_time_us = st.client_time_us;
        st.seen_seq = true;
        st.last_seq = seq;
        st.last_client_ms = ts;

        let v = f64::from(speed_kph) * KPH_TO_MPS; // işaretli (geri vites negatif)

        // Muaf oyuncular (admin): yalnızca yukarıdaki bütünlük kontrolleri.
        if st.exempt {
            self.rebaseline(st, p, now_us, v);
            return (Action::Accept, None);
        }

        // 3) Fake-lag: sunucu ofseti ile istemci saati arasındaki sapma.
        //    delay = (şimdiki ofset) - (görülen en iyi ofset). Bekletilen paketlerde delay büyür.
        let offset = now_us as i64 - st.client_time_us;
        let dclock = now_us.saturating_sub(st.last_clock_us) as i64;
        st.last_clock_us = now_us;
        let leak = cfg.clock_leak_us_per_s.saturating_mul(dclock) / 1_000_000;
        st.base_offset_us = st.base_offset_us.saturating_add(leak).min(offset);
        let delay_us = offset - st.base_offset_us;

        // 4) Burst: son N paketin hepsi `burst_window_ms` içinde mi geldi?
        //
        //    ÖNEMLİ: Bir ağ duraklamasından sonra bekleyen paketler sunucuya
        //    ARKA ARKAYA gelir (catch-up burst). Bu bir HİLE DEĞİL, ağın
        //    kuyruğunu boşaltmasıdır ve oyuncu o sürede GERÇEKTEN yol almıştır.
        //    Bu yüzden burst tespit edildiğinde paketler DÜŞÜRÜLMEZ; sadece
        //    günlüğe yazılır. Düşürülürse oyuncunun bütçesi tükenir ve
        //    meşru bir ağ olayı "speedhack" cezasına dönüşür.
        let bursting = push_arrival(
            st,
            now_us,
            cfg.burst_max_packets,
            u64::from(cfg.burst_window_ms) * 1_000,
        );

        // FakeLag GERÇEK bir gecikmedir: paket sunucuya çok geç ulaşmıştır ve
        // bu yüzden düşürülmelidir (eski/yeniden oynatılan paket).
        if delay_us > i64::from(cfg.max_delay_ms) * 1_000 {
            let cooldown = u64::from(cfg.lag_strike_cooldown_ms) * 1_000;
            let due = st
                .last_lag_strike_us
                .map_or(true, |t| now_us.saturating_sub(t) >= cooldown);
            if due {
                st.last_lag_strike_us = Some(now_us);
                // FakeLag bir AĞ SORUNUDUR, hile değildir: ceza puanı yazılır
                // ama KICK'e yol açmaz.
                return self.penalize_non_kickable(st, Violation::FakeLag, now_us, Reject::Drop);
            }
            self.stats.record_violation(Violation::FakeLag);
            return (Action::Drop, Some(Violation::FakeLag));
        }

        // Burst (catch-up) yalnızca kaydedilir, paket işlenmeye devam eder.
        if bursting {
            self.stats.record_violation(Violation::PacketBurst);
            let cooldown = u64::from(cfg.lag_strike_cooldown_ms) * 1_000;
            let due = st
                .last_lag_strike_us
                .map_or(true, |t| now_us.saturating_sub(t) >= cooldown);
            if due {
                st.last_lag_strike_us = Some(now_us);
                // Ceza puanı yazılır ama KICK'e yol açmaz ve paket DÜŞÜRÜLMEZ.
                st.strikes = st.strikes.saturating_add(Violation::PacketBurst.weight());
                st.last_decay_us = now_us;
            }
        }

        // 5) Taban çizgisi seçimi.
        //
        //    GÜVENLİK: `p.flags` içindeki FLAG_GHOST_MODE biti İSTEMCİ KONTROLÜNDEDİR
        //    ve hileci tarafından kalıcı olarak açılabilir. Bu yüzden karar hiçbir
        //    zaman istemci bayrağına dayandırılmaz; muafiyet yalnızca sunucunun
        //    kendi verdiği `grace_until_us` penceresinden gelir.
        let dt_gap = now_us.saturating_sub(st.kin_us) as f64 * 1e-6;
        let server_grace = st.grace_until_us.map_or(false, |t| now_us < t);
        let lv_opt = st.last_valid;
        let lv = match lv_opt {
            Some(lv) => lv,
            None => {
                // İlk paket (yeni oyuncu) veya sunucunun yetkilendirdiği ışınlanma
                // (`authorize_teleport`): bu paket yeni taban çizgisi olur.
                // Grace de burada tüketilir: ışınlmanın kendisi zaten ücretsiz
                // bir taban çizgisi verdi, ikinci bir ücretsiz sıçrama verilmez.
                st.grace_until_us = None;
                self.rebaseline(st, p, now_us, v);
                return (Action::Accept, None);
            }
        };

        // 6) Kinematik delta mesafe: dist = sqrt(dx² + dy² + dz²)
        let (lx, ly, lz) = (lv.pos_x, lv.pos_y, lv.pos_z);
        let (dx, dy, dz) = (x - lx, y - ly, z - lz);
        let horiz = (dx * dx + dz * dz).sqrt();
        let dist = (dx * dx + dy * dy + dz * dz).sqrt();

        // 6.1) ETS2 Fizik Motoru Bug'ı / Void Fall / Gökyüzüne Fırlama Tespiti:
        // Eğer tır yerin altına (y < -500m) düşmüşse veya gökyüzüne (y > 800m) fırlamışsa,
        // bu oyun motorunun fizik çökmesidir. Hile değildir.
        // OYUNCU ASLA KICK'LENMEZ VEYA CEZA PUANI ALMAZ!
        // Sadece son sağlam yol koordinatına kurtarılır (Rollback).
        let is_physics_glitch = y < -500.0 || y > 800.0 || (dist > 300.0 && dy.abs() > 150.0);
        if is_physics_glitch {
            return (Action::Rollback(lv), None);
        }

        // 6.2) SUNUCU MUAFİYETİ (grace): doğma / respawn / garaj→yol geçişi.
        //      Sunucu meşru bir geçişi doğruladığı için bu pakete tolerans
        //      gösterilir: paket yeni taban çizgisi olur.
        //
        //      Muafiyet TEK SEFERLİKTİR: gerçek bir yeniden konumlandırma
        //      paketinde tüketilir. Sürekli açık kalan bir 15 saniyelik pencere,
        //      istemci bayrağından daha iyi olmayan bir "ücretsiz ışınlama"
        //      penceresi olurdu.
        if server_grace && dist >= GRACE_REPOSITION_MIN_M && dist <= cfg.max_resync_jump_m {
            st.grace_until_us = None; // tek seferlik: tüket
            self.rebaseline(st, p, now_us, v);
            return (Action::Accept, None);
        }

        // 6.3) RESUME: ağ takılmasından sonra gelen ilk paket yeni taban olabilir.
        //      Üç koşulun HEPSİ sağlanmalıdır:
        //        (a) boşluk hem `max_resync_gap_secs`'ten uzun (gerçek bir takılma)
        //            hem de `max_resume_gap_secs`'ten kısa (bağlantı hâlâ canlı),
        //        (b) sıçrama mutlak `max_resync_jump_m` (500 m) sınırının altında,
        //        (c) sıçrama, oyuncunun boşluk boyunca kat edebileceği fiziksel
        //            mesafeyi aşmıyor. (c) olmadan "dur-paussla-ışınlan" hilesi
        //            500 m/5 sn = ~360 km/s'lik bir hız açığıydı.
        let resume_gap_ok =
            dt_gap > cfg.max_resync_gap_secs && dt_gap <= cfg.max_resume_gap_secs;
        let resume_jump_limit = cfg
            .max_resync_jump_m
            .min(self.vmax_mps() * dt_gap * RESUME_SPEED_MARGIN + cfg.position_slack_m);
        if resume_gap_ok && dist <= resume_jump_limit {
            self.rebaseline(st, p, now_us, v);
            return (Action::Accept, None);
        }

        // 6.3b) Meşru ETS2 hızlı seyahat / feribot geçişi (unlisted ferry / garage fast-travel):
        //       Hile açığı bırakmamak için BEŞ koşulun TAMAMI aynı anda sağlanmalıdır:
        //         (a) Sıçrama >= GRACE_REPOSITION_MIN_M (50 m) — normal sürüş cooldown harcamaz,
        //         (b) Sıçrama ÖNCESİNDE araç durgun (|lv.speed_kph| < 5 km/s),
        //         (c) Sıçrama SONRASINDA araç durgun (|speed_kph| < 5 km/s),
        //         (d) Yükleme ekranı duraklaması mevcut (dt_gap >= 2.0 s),
        //         (e) Cooldown geçmiş (son hızlı seyahatten >= 60 s).
        //       Otoyolda seyir halindeyken veya kısa dt ile ışınlanma ya da 60 sn içinde
        //       tekrarlanan dur-ışınlan denemeleri ASLA eşleşmez → doğrudan Violation::Teleport!
        let fast_travel_cooled = st.last_fast_travel_us.map_or(true, |t| {
            now_us.saturating_sub(t) >= cfg.fast_travel_cooldown_secs.saturating_mul(1_000_000)
        });
        let is_legit_fast_travel = dist >= GRACE_REPOSITION_MIN_M
            && dt_gap >= cfg.fast_travel_min_pause_secs
            && (lv.speed_kph as f64).abs() < cfg.fast_travel_max_speed_kph
            && (speed_kph as f64).abs() < cfg.fast_travel_max_speed_kph
            && fast_travel_cooled;
        if is_legit_fast_travel {
            st.last_fast_travel_us = Some(now_us);
            self.rebaseline(st, p, now_us, v);
            return (Action::Accept, None);
        }

        // 6.4) Yokuş aşağı yerçekimi, ağır tonaj ivmesi ve fiziksel eylemsizlik (momentum) toleransı:
        // Ağır vasıtalar ve ağır tonaj yükleri (30-70 ton) dağ geçitlerinde ve inişlerde
        // yerçekimi ivmesiyle 200 km/s ve üzeri hızlara rahatlıkla ulaşır.
        let dt = now_us.saturating_sub(st.kin_us) as f64 * 1e-6;
        let vmax = self.vmax_mps();
        let downhill_bonus_mps = if dy < -0.0005 && horiz > 0.02 {
            let slope = (-dy / horiz).clamp(0.0, 1.0);
            // %8 ve üzeri eğimlerde tam bonusa (cfg.downhill_boost_kph = 85 km/s -> tavan: 215 km/s) ulaşır
            let slope_ratio = (slope / 0.08).min(1.0);
            slope_ratio * (cfg.downhill_boost_kph * KPH_TO_MPS)
        } else {
            0.0
        };

        // Yokuş inişinde izin verilen anlık tavan (Düz yol: ~136.5 km/s, İniş: 215 km/s'ye kadar)
        let slope_vmax = (vmax + downhill_bonus_mps).min((cfg.max_speed_kph + cfg.downhill_boost_kph) * KPH_TO_MPS);

        // Fiziksel momentum (eylemsizlik) tavanı.
        //
        // Meşru fizik: yokuş aşağı 200 km/s'ye inen ağır bir tır düz yola
        // çıktığında anında 130 km/s'ye düşemez. Bu momentum, SUNUCUNUN kendi
        // ölçtüğü yokuş bonusu (`slope_vmax`) ile zaten karşılanır.
        //
        // Güvenlik: İstemci bildirdiği hız (`lv.speed_kph`) tavanı YALNIZCA
        // sunucunun kendi ölçtüğü bir yokuş inişi saptandığında ve sınırlı bir
        // süre için dikkate alınır; her hâlükârda mutlak `max_speed_kph`
        // sınırı ile kırpılır. Böylece hileci 1000 km/s bildirerek kendi
        // tavanını yükseltemez.
        let prev_v_mps = (lv.speed_kph as f64).abs() * KPH_TO_MPS;
        // MUTLAK TAVAN: yokuş inişiyle ulaşılabilecek en yüksek fiziksel hız.
        // İstemci bildirimi bunun ÜSTÜNE asla çıkamaz; yani hileci 1000 km/s
        // bildirerek tavanı yükseltemez, en fazla fiziksel olarak mümkün olan
        // hıza (ağır tonaj + dik iniş) ulaşabilir.
        let absolute_cap_mps = (cfg.max_speed_kph + cfg.downhill_boost_kph) * KPH_TO_MPS;
        // Momentum penceresi yalnızca gerçek bir yokuş inişinde açılır ve
        // KENDİ SÜRESİ (momentum_grace_ms) boyunca devam eder. Böylece yokuş
        // dibinden düz yola çıkarken fiziksel momentum korunur, ama pencere
        // bittiğinde tavan sertçe normale döner.
        //
        // NOT: `on_downhill` hesabı BİR PAKET GERİYE bakar (mevcut paketin
        // eğimi). Yokuş dibine gelindiğinde eğim sıfırlanır ama momentum
        // penceresi zaten açılmış ve süresi dolmamıştır; düz yolda kalan
        // süre boyunca tavan yüksek kalır. Bu fiziksel olarak doğrudur:
        // ağır tır yokuşta kazandığı hızı düz yolda da bir süre korur.
        let on_downhill = downhill_bonus_mps > 0.0;
        let momentum_grace_active = now_us < st.momentum_grace_until_us;
        let reported = if momentum_grace_active {
            prev_v_mps.min(absolute_cap_mps)
        } else {
            0.0
        };
        let momentum_vmax = if reported > vmax {
            // Doğal sürtünme (a ≈ 0.35 m/s²) yalnızca yüksek hızdan düşüşü
            // yavaşlatır: tavan bildirilen hızın KENDİSİNDEN başlar. Eski
            // davranış tavanı `reported - 0.35*dt` ile bildirilen hızın
            // ALTINA çekiyordu; 198 km/s bildiren meşru bir sürücü 196.7
            // km/s tavanına takılıp reddediliyordu.
            reported
        } else {
            vmax
        };
        // Yeni bir yokuş inişi tespit edildiyse momentum penceresi yenilenir.
        if on_downhill {
            st.momentum_grace_until_us = now_us + u64::from(cfg.momentum_grace_ms) * 1_000;
        }

        let effective_vmax = slope_vmax.max(momentum_vmax);

        // 7) Bildirilen hız kontrolü (Speed Unlocker)
        if v.abs() > effective_vmax {
            return self.penalize_speed(st, Violation::SpeedHack, now_us, Reject::Rollback);
        }

        // 8) Bütçeleri doldur.
        //    SORUN: Bir ağ duraklamasından sonra paketler kuyrukta birikir ve
        //    ARKA ARKAYA gelir. Sunucu saatinde aradaki fark ~1 ms olduğu için
        //    bütçe neredeyse hiç dolmaz, ama her paket oyuncunun GERÇEKTEN
        //    yol aldığı mesafeyi (0.6 m) tüketir. Bütçe tükenir ve meşru
        //    oyuncu "speedhack" ile atılır.
        //
        //    ÇÖZÜM: Bütçe iki kaynaktan büyük olan dt ile doldurulur:
        //      * sunucu saati (güvenilir, ama catch-up burst'ta küçük),
        //      * İSTEMCİ saatinin paketler arası DELTASI (ağ olayından sonra
        //        büyük, çünkü istemci gerçek zamanı yaşıyor).
        //    İstemci DELTASI kullanılır, ham istemci saati DEĞİL: hileci
        //    kendi saatini ileri atlayarak bütçeyi şişiremez, çünkü delta
        //    yalnızca iki paket arasındaki farkı ifade eder ve 60 Hz için
        //    ~16 ms'den büyükse `max_client_dt` ile sınırlanır.
        let client_dt = client_delta_us.max(0) as f64 * 1e-6;
        let bounded_client_dt = client_dt.min(cfg.max_client_dt_secs);
        //    `st.kin_us` YALNIZCA kabul edilen paketlerde ilerletilir (aşağıda).
        //    Reddedilen bir pakette ilerletilirse, sonraki paketlerin gerçek
        //    geçen süresi sıfıra çöker ve bütçe bir daha dolmaz - meşru bir
        //    catch-up paketi yığını boyunca sürekli ihlal üretirdi.
        //
        //    Bu yüzden `elapsed_since_kin` son KABUL EDİLEN pakete göre ölçülür
        //    ve bütçe o süreyle doldurulur. Böylece bir catch-up burst boyunca
        //    toplam bütçe, oyuncunun gerçekten aldığı yola eşdeğerdir.
        let elapsed_since_kin = now_us.saturating_sub(st.kin_us) as f64 * 1e-6;
        let refill_dt = elapsed_since_kin.max(bounded_client_dt).max(dt);
        // Bütçe TAVANI düz yolun taban hızına göre hesaplanır, yokuş
        // bonusuna göre DEĞİL. Aksi halde 215 km/s'e çıkan `effective_vmax`
        // tavanı 92 m'ye şişirir ve 150 m'lik MEŞRU bir yokuş sıçraması
        // "Teleport" sayılırdı. Yokuşta alınan mesafe bütçeyi aşmaz, çünkü
        // bütçe yenilemesi de `budget_vmax` ile yapılır.
        let budget_vmax = vmax;
        // Bütçe tavanı, paketler arasındaki GERÇEK boşluğa göre ölçeklenir.
        // Sabit `burst_budget_secs` (1.5 sn) kullanılırsa, 3 saniyelik bir
        // yokuş inişinde alınan 150 m'lik mesafe "teleport" sayılırdı.
        // Tavan = vmax * (burst_budget_secs + since_last_accept_secs).
        //
        // Tavan hızı düz yolun taban hızıdır; yokuşta alınan mesafe bütçeyi
        // aşabilir çünkü fiziksel olarak 200 km/s'ye inilebilir. Bu yüzden
        // tavan, meşru fizik için `slope_vmax` ile genişletilir ama 500 m
        // teleport eşiği korunur.
        let since_accept_secs = elapsed_since_kin.max(0.0);
        let budget_speed = budget_vmax.max(slope_vmax);
        // PING PAYI: sunucu tarafında ölçülen gecikme kadar eski konumla
        // çalışıyoruz. 5 ms'lik oyuncu ile 300 ms'lik oyuncuya aynı toleransı
        // vermek meşru oyuncuyu haksız yere cezalandırır; bu yüzden ölçülen
        // gecikmeyle orantılı bir ek mesafe payı tanınır (aşağıda).
        let ping_allowance_m =
            (st.ping_ms as f64 / 1000.0) * budget_speed * cfg.ping_tolerance_per_sec;
        let cap = budget_speed * (cfg.burst_budget_secs + since_accept_secs) + cfg.position_slack_m;
        st.move_budget_m = (st.move_budget_m + budget_speed * refill_dt).min(cap);
        let climb_cap = cfg.max_climb_mps * cfg.burst_budget_secs + cfg.position_slack_m;
        st.climb_budget_m = (st.climb_budget_m + cfg.max_climb_mps * refill_dt).min(climb_cap);
        st.lift_bucket_m = (st.lift_bucket_m - cfg.lift_leak_mps * refill_dt).max(0.0);

        // PING PAYI (jitter toleransı): sunucu, oyuncunun konumunu ölçülen
        // gecikme kadar ESKİ bilir. 5 ms'lik oyuncu ile 300 ms'lik oyuncuya
        // aynı toleransı vermek meşru oyuncuyu haksız yere cezalandırır.
        // Ölçülen gecikme kadar ek mesafe payı verilir (300 ms & 0.5 katsayı
        // -> ~6 m). Bu, hız tavanını gevşetmez; yalnızca jitter payını büyütür.
        if dist > st.move_budget_m + ping_allowance_m {
            // Bütçenin tamamı bile yetmiyorsa bu bir sıçramadır; yetiyorsa süreklilik hızıdır.
            let is_short_dt_teleport = dt < 1.0 && dist > 100.0 && dist > cap + ping_allowance_m;
            if dist > cfg.max_resync_jump_m || is_short_dt_teleport {
                // TELEPORT: mesafe 500 m'yi (veya <1 sn içinde >100 m bütçe üstünü) aşıyor.
                // Bu kesin bir hiledir (meşru bir ağ olayı ya da fiziksel iniş bu kadar büyük
                // bir sıçrama yapamaz), bu yüzden HER PAKET ayrı ceza yazmalıdır - cooldown
                // uygulanmaz. Aksi halde hileci cooldown ile ceza puanını sıfırlayabilirdi.
                return self.penalize(st, Violation::Teleport, now_us, Reject::Rollback);
            }
            // Hız/süreklilik ihlali: cooldown uygulanır (ağ duraklaması
            // kaynaklı meşru bir catch-up paketi yığını tek ceza üretir).
            return self.penalize_speed(st, Violation::SpeedHack, now_us, Reject::Rollback);
        }

        // 9) Anti-flyhack (dikey).
        //    a) tek paket / kısa sürede imkânsız tırmanış (jump hack)
        if dy > st.climb_budget_m {
            return self.penalize(st, Violation::FlyHack, now_us, Reject::Rollback);
        }
        //    b) eğim payının üstünde net irtifa kazancı (fly hack). İniş kovayı boşaltır,
        //       süspansiyon titreşimi birbirini götürür.
        let lift = (st.lift_bucket_m + dy - cfg.max_grade * horiz).max(0.0);
        if lift > cfg.lift_limit_m {
            return self.penalize(st, Violation::FlyHack, now_us, Reject::Rollback);
        }
        //    c) zemin verisi varsa: uzun süre havada kalma (hover)
        if let Some(t) = self.terrain.as_ref() {
            if let Some(g) = t.ground_y(x, z) {
                if y - g > cfg.airborne_clearance_m {
                    let since = *st.air_since_us.get_or_insert(now_us);
                    if now_us.saturating_sub(since) > u64::from(cfg.max_airborne_ms) * 1_000 {
                        return self.penalize(st, Violation::FlyHack, now_us, Reject::Rollback);
                    }
                } else {
                    st.air_since_us = None;
                }
            }
        }

        // 10) İvme zarfı: bildirilen hızın değişimi (Super Brake / ani itme / anlık sıçrama)
        //     ve yüksek hızda imkânsız vektör tersine çevirme (180° flip) kontrolü.
        //     Pencere istemci saatiyle ölçülür; saat sapması (3) ile zaten sınırlandırıldı.
        let win_us = i64::from(cfg.accel_window_ms) * 1_000;
        let elapsed_us = st.client_time_us - st.accel_ref_client_us;
        let mut roll_ref = false;
        if elapsed_us >= win_us && elapsed_us > 0 {
            let a = (v - st.accel_ref_v) / (elapsed_us as f64 * 1e-6);
            let max_accel = cfg.max_accel_mps2;
            if a > max_accel || a < -cfg.max_decel_mps2 {
                st.accel_ref_v = v;
                st.accel_ref_client_us = st.client_time_us;
                return self.penalize(st, Violation::Acceleration, now_us, Reject::Rollback);
            }
            roll_ref = true;
        } else if elapsed_us > 0 {
            // Pencere-içi (< accel_window_ms) anlık hız sıçraması koruması:
            // Örn. tek 33 ms pakette 0 -> 120 km/s itme veya pencere içinde ileri-geri hile.
            let win_s = f64::from(cfg.accel_window_ms) * 1e-3;
            let dv = v - st.accel_ref_v;
            let instant_pos_limit = cfg.max_accel_mps2 * win_s + 5.0;
            let instant_neg_limit = -(cfg.max_decel_mps2 * win_s + 8.0);
            if dv > instant_pos_limit || dv < instant_neg_limit {
                st.accel_ref_v = v;
                st.accel_ref_client_us = st.client_time_us;
                return self.penalize(st, Violation::Acceleration, now_us, Reject::Rollback);
            }
        }

        // 10b) Yüksek hızda ani yön tersine çevirme (> 120° vektör terslenmesi ve > max_decel_mps2):
        let mut next_vel: Option<(f64, f64)> = None;
        if dt > 0.005 && dt <= 0.5 && horiz > 0.2 {
            let vx = dx / dt;
            let vz = dz / dt;
            let cur_spd = (vx * vx + vz * vz).sqrt();
            if st.has_vel {
                let prev_spd = (st.last_vx * st.last_vx + st.last_vz * st.last_vz).sqrt();
                if prev_spd >= 15.0 && cur_spd >= 15.0 {
                    let cos_theta = (vx * st.last_vx + vz * st.last_vz) / (cur_spd * prev_spd);
                    let dv_vec =
                        ((vx - st.last_vx).powi(2) + (vz - st.last_vz).powi(2)).sqrt();
                    let a_vec = dv_vec / dt;
                    if cos_theta < -0.5 && a_vec > cfg.max_decel_mps2 {
                        st.has_vel = false;
                        return self.penalize(st, Violation::Acceleration, now_us, Reject::Rollback);
                    }
                }
            }
            next_vel = Some((vx, vz));
        }

        // 11) Paket temiz → taban çizgisini ilerlet.
        //
        //     `kin_us` BURADA güncellenir (kabul edilen pakette). Daha önce
        //     ihlal durumunda ilerletiliyordu; bu, bir ağ duraklamasından
        //     sonra gelen catch-up paketlerinde `dt`'nin sıfıra çökmesine ve
        //     bütçenin bir daha dolmamasına yol açıyordu. Reddedilen pakette
        //     kin_us ilerlemez, böylece bir sonraki paket gerçek geçen süreyi
        //     kullanarak bütçeyi doğru şekilde doldurur.
        st.kin_us = now_us;
        st.move_budget_m = (st.move_budget_m - dist).max(0.0);
        if dy > 0.0 {
            st.climb_budget_m = (st.climb_budget_m - dy).max(0.0);
        }
        st.lift_bucket_m = lift;
        if roll_ref {
            st.accel_ref_v = v;
            st.accel_ref_client_us = st.client_time_us;
        }
        if let Some((vx, vz)) = next_vel {
            st.last_vx = vx;
            st.last_vz = vz;
            st.has_vel = true;
        } else if dt > 0.5 || horiz <= 0.05 {
            st.has_vel = false;
        }
        st.last_valid = Some(*p);
        (Action::Accept, None)
    }

    /// Paketi yeni referans konum yap ve bütçeleri sıfırla.
    fn rebaseline(&self, st: &mut PlayerState, p: &PlayerSyncPacket, now_us: u64, v: f64) {
        let cfg = &self.cfg;
        st.last_valid = Some(*p);
        st.kin_us = now_us;
        st.move_budget_m = self.vmax_mps() * cfg.burst_budget_secs + cfg.position_slack_m;
        st.climb_budget_m = cfg.max_climb_mps * cfg.burst_budget_secs + cfg.position_slack_m;
        st.lift_bucket_m = 0.0;
        st.air_since_us = None;
        st.accel_ref_v = v;
        st.accel_ref_client_us = st.client_time_us;
        st.last_vx = 0.0;
        st.last_vz = 0.0;
        st.has_vel = false;
    }

    /// Ceza puanı ekle; eşik aşıldıysa Kick, değilse Rollback/Drop.
    fn penalize(
        &self,
        st: &mut PlayerState,
        viol: Violation,
        now_us: u64,
        kind: Reject,
    ) -> (Action, Option<Violation>) {
        self.stats.record_violation(viol);
        st.strikes = st.strikes.saturating_add(viol.weight());
        st.last_decay_us = now_us; // temiz süre sayacı ihlalden itibaren başlar
        if st.strikes >= self.cfg.kick_threshold {
            self.stats.kicks.fetch_add(1, Ordering::Relaxed);
            return (Action::Kick(viol), Some(viol));
        }
        let action = match (kind, st.last_valid) {
            (Reject::Rollback, Some(valid)) => {
                self.stats.rollbacks.fetch_add(1, Ordering::Relaxed);
                Action::Rollback(valid)
            }
            _ => Action::Drop,
        };
        (action, Some(viol))
    }

    /// AĞ kaynaklı ihlaller için ceza: FakeLag / PacketBurst.
    ///
    /// Bu ihlaller bir HİLE değil, bir AĞ SORUNUDUR (Wi-Fi kopması, VPN
    /// geçişi, paket kaybı). Bu yüzden ceza puanı yazılır ve günlüğe düşer,
    /// ancak KICK'e ASLA yol açmaz. Aksi halde zayıf bir bağlantı oyuncuyu
    /// sunucudan atardı.
    fn penalize_non_kickable(
        &self,
        st: &mut PlayerState,
        viol: Violation,
        now_us: u64,
        kind: Reject,
    ) -> (Action, Option<Violation>) {
        self.stats.record_violation(viol);
        st.strikes = st.strikes.saturating_add(viol.weight());
        st.last_decay_us = now_us;
        // Kick yok: eşik aşılsa bile oyuncu atılmaz, sadece puan artar.
        let action = match (kind, st.last_valid) {
            (Reject::Rollback, Some(valid)) => {
                self.stats.rollbacks.fetch_add(1, Ordering::Relaxed);
                Action::Rollback(valid)
            }
            _ => Action::Drop,
        };
        (action, Some(viol))
    }

    /// Hız kaynaklı ihlaller için cooldown'lu ceza.
    ///
    /// SORUN: Bir ağ duraklamasından sonra bekleyen paketler arka arkaya gelir.
    /// Her biri bütçeyi tüketir ve `last_valid` ilerlemediği için HER PAKET aynı
    /// ihlali tekrar üretir. 4 ihlal = 12 puan = KICK. Yani 1 saniyelik meşru bir
    /// ağ takılması masum oyuncuyu "speedhack" ile sunucudan atıyordu.
    ///
    /// ÇÖZÜM: Cooldown süresi içinde aynı ihlal türü için yeni ceza puanı
    /// YAZILMAZ. Paket yine de reddedilir/rollback uygulanır (güvenlik korunur),
    /// ama tek bir ağ olayı tek bir ceza üretir.
    fn penalize_speed(
        &self,
        st: &mut PlayerState,
        viol: Violation,
        now_us: u64,
        kind: Reject,
    ) -> (Action, Option<Violation>) {
        let cooldown = u64::from(self.cfg.speed_strike_cooldown_ms) * 1_000;
        let due = st
            .last_speed_strike_us
            .map_or(true, |t| now_us.saturating_sub(t) >= cooldown);
        if due {
            st.last_speed_strike_us = Some(now_us);
            return self.penalize(st, viol, now_us, kind);
        }
        // Cooldown içindeyken ceza puanı EKLENMEZ, ancak ihlal sayacı işlenir
        // ve oyuncu konumundan geri çekilir (görsel tutarlılık korunur).
        self.stats.record_violation(viol);
        let action = match (kind, st.last_valid) {
            (Reject::Rollback, Some(valid)) => {
                self.stats.rollbacks.fetch_add(1, Ordering::Relaxed);
                Action::Rollback(valid)
            }
            _ => Action::Drop,
        };
        (action, Some(viol))
    }

    /// İhlalsiz geçen her `strike_decay_secs` için 1 puan sil.
    fn decay(&self, st: &mut PlayerState, now_us: u64) {
        if st.strikes == 0 {
            st.last_decay_us = now_us;
            return;
        }
        let interval = u64::from(self.cfg.strike_decay_secs) * 1_000_000;
        if interval == 0 {
            return;
        }
        let steps = now_us.saturating_sub(st.last_decay_us) / interval;
        if steps > 0 {
            st.strikes = st.strikes.saturating_sub(steps.min(u64::from(u32::MAX)) as u32);
            st.last_decay_us += steps * interval;
        }
    }
}

/// Varış zamanını ring buffer'a yaz; son `n` paket `window_us` içindeyse `true`.
#[inline]
fn push_arrival(st: &mut PlayerState, now_us: u64, n: usize, window_us: u64) -> bool {
    st.arr_head = (st.arr_head + 1) % BURST_RING;
    st.arrivals[st.arr_head] = now_us;
    if st.arr_len < BURST_RING {
        st.arr_len += 1;
    }
    let n = n.clamp(2, BURST_RING);
    if st.arr_len < n {
        return false;
    }
    let oldest = st.arrivals[(st.arr_head + BURST_RING - (n - 1)) % BURST_RING];
    now_us.saturating_sub(oldest) < window_us
}

// ───────────────────────────── Testler ─────────────────────────────

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    fn pkt(seq: u32, ts: u32, x: f64, y: f64, z: f64, kph: f32) -> PlayerSyncPacket {
        PlayerSyncPacket {
            magic: PACKET_MAGIC,
            packet_type: PACKET_TYPE_PLAYER_SYNC,
            player_id: 1,
            sequence: seq,
            timestamp_ms: ts,
            pos_x: x,
            pos_y: y,
            pos_z: z,
            heading: 0.0,
            pitch: 0.0,
            roll: 0.0,
            speed_kph: kph,
            steer_angle: 0.0,
            flags: 0,
            truck_model_id: [0; 16],
            wheel_rotation: 0.0,
            trailer_yaw: 0.0,
            trailer_pitch: 0.0,
            trailer_pos_x: 0.0,
            trailer_pos_y: 0.0,
            trailer_pos_z: 0.0,
            light_state: 0,
        }
    }

    fn engine() -> (AntiCheatEngine, Instant) {
        let e = AntiCheatEngine::new(AntiCheatConfig::default());
        e.register_player(1, false);
        (e, Instant::now())
    }

    fn at(base: Instant, ms: u64) -> Instant {
        base + Duration::from_millis(ms)
    }

    #[test]
    fn legit_driving_is_accepted() {
        let (e, base) = engine();
        for i in 0..300u32 {
            let t = i * 33;
            let p = pkt(i + 1, 5000 + t, 20.0 * f64::from(t) / 1000.0, 0.0, 0.0, 72.0);
            let a = e.validate(1, &p, at(base, u64::from(t)));
            assert!(matches!(a, Action::Accept), "i={i}");
        }
    }

    #[test]
    fn hidden_speedhack_is_caught_by_distance() {
        // 100 m/s hareket ediyor ama paketlerde 150 km/s bildiriyor.
        let (e, base) = engine();
        let mut flagged = false;
        for i in 0..120u32 {
            let t = i * 33;
            let p = pkt(i + 1, 5000 + t, 100.0 * f64::from(t) / 1000.0, 0.0, 0.0, 150.0);
            if !matches!(e.validate(1, &p, at(base, u64::from(t))), Action::Accept) {
                flagged = true;
                break;
            }
        }
        assert!(flagged);
    }

    #[test]
    fn teleport_rolls_back_then_kicks() {
        let (e, base) = engine();
        for i in 0..10u32 {
            let t = i * 33;
            let p = pkt(i + 1, 5000 + t, f64::from(t) * 0.02, 0.0, 0.0, 72.0);
            assert!(matches!(e.validate(1, &p, at(base, u64::from(t))), Action::Accept));
        }
        let p = pkt(11, 5000 + 330, 5000.0, 0.0, 0.0, 72.0);
        assert!(matches!(e.validate(1, &p, at(base, 330)), Action::Rollback(_)));
        let p = pkt(12, 5000 + 363, 5000.0, 0.0, 0.0, 72.0);
        assert!(matches!(e.validate(1, &p, at(base, 363)), Action::Kick(Violation::Teleport)));
    }

    #[test]
    fn super_brake_is_caught() {
        let (e, base) = engine();
        let mut flagged = false;
        for i in 0..60u32 {
            let t = i * 33;
            let moving = i < 30;
            let x = if moving { 25.0 * f64::from(t) / 1000.0 } else { 25.0 * 0.99 };
            let kph = if moving { 90.0 } else { 0.0 };
            let p = pkt(i + 1, 5000 + t, x, 0.0, 0.0, kph);
            if i >= 30 && !matches!(e.validate(1, &p, at(base, u64::from(t))), Action::Accept) {
                flagged = true;
                break;
            } else if i < 30 {
                assert!(matches!(e.validate(1, &p, at(base, u64::from(t))), Action::Accept));
            }
        }
        assert!(flagged);
    }

    #[test]
    fn fly_hack_is_caught() {
        let (e, base) = engine();
        let mut flagged = false;
        for i in 0..400u32 {
            let t = i * 33;
            let p = pkt(i + 1, 5000 + t, 0.0, 0.1 * f64::from(i), 0.0, 0.0);
            if !matches!(e.validate(1, &p, at(base, u64::from(t))), Action::Accept) {
                flagged = true;
                break;
            }
        }
        assert!(flagged);
    }

    /// REGRESYON: Bir catch-up burst (ağ duraklamasından sonra bekleyen
    /// paketlerin arka arkaya gelmesi) paketleri düşürmemeli.
    ///
    /// ESKİ DAVRANIŞ: Burst tespit edildiğinde paket `Drop` ediliyordu. Bu,
    /// meşru bir ağ olayında oyuncunun bütçesini tüketip onu "speedhack"
    /// cezasına yol açıyordu. Artık burst yalnızca kaydedilir, paket işlenir.
    #[test]
    fn burst_does_not_drop_packets() {
        let (e, base) = engine();
        let mut last = Action::Accept;
        let mut accepted = 0;
        for i in 0..12u32 {
            let p = pkt(i + 1, 5000 + i * 33, 0.5 * f64::from(i), 0.0, 0.0, 0.0);
            last = e.validate(1, &p, at(base, 0));
            if matches!(last, Action::Accept) {
                accepted += 1;
            }
        }
        assert!(
            !matches!(last, Action::Drop),
            "catch-up burst paketleri düşürülmemeli"
        );
        assert!(
            accepted >= 11,
            "burst boyunca paketler işlenmeye devam etmeli, kabul edilen: {}",
            accepted
        );
    }

    #[test]
    fn delayed_packet_is_dropped_as_fake_lag() {
        let (e, base) = engine();
        for i in 0..30u32 {
            let t = i * 33;
            let p = pkt(i + 1, 5000 + t, 0.0, 0.0, 0.0, 0.0);
            assert!(matches!(e.validate(1, &p, at(base, u64::from(t))), Action::Accept));
        }
        // İstemci saatine göre t=990 ms'de üretilmiş paket 3.0 sn sonra ulaşıyor (max_delay_ms 2500 ms eşiğini aşıyor).
        let p = pkt(31, 5000 + 990, 0.0, 0.0, 0.0, 0.0);
        assert!(matches!(e.validate(1, &p, at(base, 990 + 3000)), Action::Drop));
    }

    #[test]
    fn duplicate_sequence_is_dropped_without_strike() {
        let (e, base) = engine();
        let p = pkt(1, 5000, 0.0, 0.0, 0.0, 0.0);
        assert!(matches!(e.validate(1, &p, at(base, 0)), Action::Accept));
        assert!(matches!(e.validate(1, &p, at(base, 10)), Action::Drop));
        assert_eq!(e.strikes(1), Some(0));
    }

    #[test]
    fn nan_position_is_rejected() {
        let (e, base) = engine();
        let p = pkt(1, 5000, f64::NAN, 0.0, 0.0, 0.0);
        let (a, v) = e.validate_verbose(1, &p, at(base, 0));
        assert!(matches!(a, Action::Drop));
        assert_eq!(v, Some(Violation::InvalidData));
    }

    #[test]
    fn speed_above_130_is_rejected_by_server_authoritative_limiter() {
        let (e, base) = engine();
        // 130 km/s hız (~36.1 m/s) kabul edilmeli
        let p_ok = pkt(1, 5000, 36.0, 0.0, 0.0, 130.0);
        let a_ok = e.validate(1, &p_ok, at(base, 0));
        assert!(matches!(a_ok, Action::Accept), "Legit 130 km/h must be accepted");

        // 175 km/s hız (~48.6 m/s) hız limiti aşımı nedeniyle reddedilmeli / rollback verilmeli
        let p_fast = pkt(2, 5033, 84.6, 0.0, 0.0, 175.0);
        let a_fast = e.validate(1, &p_fast, at(base, 33));
        assert!(matches!(a_fast, Action::Rollback(_)), "175 km/h exceeding 130 km/h limit must trigger rollback");

        // 260 km/s hız reddedilmeli
        let p_extreme = pkt(3, 5066, 156.6, 0.0, 0.0, 260.0);
        let a_extreme = e.validate(1, &p_extreme, at(base, 66));
        assert!(matches!(a_extreme, Action::Rollback(_)), "260 km/h must trigger rollback");
    }

    #[test]
    fn heavy_cargo_downhill_reaches_200_kmh_is_accepted() {
        let (e, base) = engine();
        // Başlangıç: 130 km/s hızda yokuş başına varış (t=0)
        let p1 = pkt(1, 5000, 36.0, 100.0, 0.0, 130.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        // Ağır tonaj dik yokuş aşağı (%8 eğim: dx=150m, dy=-12.0m, dt=3.0s): hız yerçekimi ve tam gazla 130'dan 170'e çıkıyor (a=3.7 m/s²)
        let p2 = pkt(2, 8000, 186.0, 88.0, 0.0, 170.0);
        let (a2, v2) = e.validate_verbose(1, &p2, at(base, 3000));
        assert!(matches!(a2, Action::Accept), "Downhill acceleration to 170 km/h must be accepted: {:?}", v2);

        // İniş devam ediyor (dx=200m, dy=-16.0m, dt=3.5s): hız 200 km/s'ye ulaşıyor (a=2.4 m/s²)
        let p3 = pkt(3, 11500, 386.0, 72.0, 0.0, 200.0);
        let (a3, v3) = e.validate_verbose(1, &p3, at(base, 6500));
        assert!(matches!(a3, Action::Accept), "Heavy cargo reaching 200 km/h on downhill grade must be accepted: {:?}", v3);

        // Yokuş dibinde düzlüğe çıkış (dy=0.0, dt=1.0s): momentum sayesinde 130'a çökmeden 198 km/s süzülüş kabul edilmeli
        let p_flat = pkt(4, 12500, 441.0, 72.0, 0.0, 198.0);
        let (a4, v4) = e.validate_verbose(1, &p_flat, at(base, 7500));
        assert!(matches!(a4, Action::Accept), "Physical momentum after downhill descent must be accepted: {:?}", v4);
    }

    #[test]
    fn catapult_physics_glitch_rescues_without_kick() {
        let (e, base) = engine();
        // Normal sürüş
        let p1 = pkt(1, 5000, 10.0, 0.0, 0.0, 70.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        // Tır bir fizik bug'ı ile aniden y = 950m gökyüzüne fırlıyor
        let p2 = pkt(2, 5033, 11.0, 950.0, 0.0, 70.0);
        let (action, viol) = e.validate_verbose(1, &p2, at(base, 33));
        
        // Hile değil fizik bug'ı sayılmalı, strike verilmemeli ve oyuncu yere kurtarılmalı
        assert!(matches!(action, Action::Rollback(_)));
        assert_eq!(viol, None);
        assert_eq!(e.strikes(1), Some(0)); // Sıfır ceza puanı!
    }

    #[test]
    fn transient_acceleration_spike_recovers_without_sticky_kick_loop() {
        let (e, base) = engine();
        // Normal sürüş 90 km/s (i=0..5 -> t=0..165ms, i=5'te accel_ref_client_us = 165ms güncellenir)
        for i in 0..6u32 {
            let t = i * 33;
            let p = pkt(i + 1, 5000 + t, 25.0 * f64::from(t) / 1000.0, 0.0, 0.0, 90.0);
            assert!(matches!(e.validate(1, &p, at(base, u64::from(t))), Action::Accept));
        }

        // Tek seferlik ani çarpışma/duruş (90 -> 0 km/s, t=330ms'de elapsed=165ms >= 150ms):
        // İlk pakette 1 kez Rollback(Acceleration) almalı, ardından 0 km/s'de durmaya devam ederken
        // sonraki 33ms paketlerde (t=363ms, 396ms...) sonsuz Rollback/Kick döngüsüne GİRMEMELİ!
        let stop_x = 25.0 * 5.0 * 33.0 / 1000.0;
        let p_spike = pkt(7, 5000 + 330, stop_x, 0.0, 0.0, 0.0);
        let (a_spike, v_spike) = e.validate_verbose(1, &p_spike, at(base, 330));
        assert!(matches!(a_spike, Action::Rollback(_)));
        assert_eq!(v_spike, Some(Violation::Acceleration));
        assert_eq!(e.strikes(1), Some(2));

        // Sonraki paketlerde 0 km/s ile dururken Accept almalı ve asla kicklenmemeli
        for i in 11..25u32 {
            let t = i * 33;
            let p = pkt(i + 1, 5000 + t, stop_x, 0.0, 0.0, 0.0);
            let a = e.validate(1, &p, at(base, u64::from(t)));
            assert!(matches!(a, Action::Accept), "Stationary packet {i} after spike should be accepted");
        }
        assert_eq!(e.strikes(1), Some(2));
    }

    // ── Yeni düzeltmelerin regresyon testleri ───────────────────────────

    /// REGRESYON: İstemci kontrolündeki FLAG_GHOST_MODE biti anti-cheat'i
    /// devre dışı bırakmamalı. Düzeltme öncesi bu bit set edilirse oyuncu
    /// sınırsız teleport yapabiliyordu.
    #[test]
    fn client_controlled_ghost_flag_does_not_bypass_validation() {
        let (e, base) = engine();
        // İlk paket: normal kabul.
        let p1 = pkt(1, 5000, 0.0, 0.0, 0.0, 0.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        // İkinci paket: FLAG_GHOST_MODE (bit 14) set edilmiş OLSA BİLE
        // 10 km'lik sıçrama reddedilmeli.
        let mut p2 = pkt(2, 5033, 10_000.0, 0.0, 0.0, 0.0);
        p2.flags |= 1 << 14; // FLAG_GHOST_MODE - istemci kontrollü
        let (action, viol) = e.validate_verbose(1, &p2, at(base, 33));
        assert!(
            !matches!(action, Action::Accept),
            "istemci bayrağı hız/konum kontrolünü atlamamalı, action={:?}",
            action
        );
        assert!(viol.is_some(), "ihlal kaydedilmeli");
    }

    /// REGRESYON: Sunucunun verdiği meşru geçiş (doğma/respawn) muafiyeti
    /// büyük bir konum sıçramasını ihlal saymamalı.
    #[test]
    fn server_grace_allows_large_reposition_without_violation() {
        let (e, base) = engine();
        let p1 = pkt(1, 5000, 0.0, 0.0, 0.0, 0.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        // Sunucu doğma muafiyeti veriyor (respawn).
        e.grant_grace(1, 15);
        // 500 m'lik sıçrama - normalde Teleport ihlali olurdu.
        let p2 = pkt(2, 5033, 500.0, 0.0, 0.0, 0.0);
        let (action, viol) = e.validate_verbose(1, &p2, at(base, 33));
        assert!(matches!(action, Action::Accept), "grace içinde sıçrama kabul edilmeli: {:?}", viol);
        assert_eq!(e.strikes(1), Some(0), "grace içinde ceza puanı oluşmamalı");
    }

    /// REGRESYON: ~1 saniyelik ağ duraklaması masum oyuncuyu kick'lememeli.
    /// Düzeltme öncesi 4 ihlal = 12 puan = KICK oluyordu.
    #[test]
    fn one_second_network_stall_does_not_kick_innocent_player() {
        let (e, base) = engine();
        // Normal sürüş: 130 km/s = 36.1 m/s
        let mut x = 0.0f64;
        let mut ts = 5000u32;
        let mut seq = 1u32;
        for _ in 0..10 {
            x += 36.1 * 0.033;
            ts += 33;
            seq += 1;
            let p = pkt(seq, ts, x, 0.0, 0.0, 130.0);
            assert!(matches!(e.validate(1, &p, at(base, u64::from(ts - 5000))), Action::Accept));
        }

        // 1 saniyelik duraklama: bu sürede oyuncu ~36 m ilerledi.
        // Paketler kuyrukta birikir ve arka arkaya gelir (sunucu zamanında ~1 ms
        // aralıkla). Bu, "catch-up burst" durumudur: her paket sunucuya
        // 1 ms'de gelir ama oyuncunun GERÇEKTEN yol aldığı mesafe 0.6 m'dir.
        let stall_end_ms: u64 = u64::from(ts - 5000) + 1000;
        let packets_in_stall: u32 = 30; // ~1 saniyelik 60 Hz paket
        let mut violations = 0;
        for i in 0..packets_in_stall {
            // Her paket 1/60 sn'lik ilerlemeyi temsil eder.
            x += 36.1 * (1.0 / 60.0);
            ts += 16;
            seq += 1;
            let p = pkt(seq, ts, x, 0.0, 0.0, 130.0);
            let (action, viol) = e.validate_verbose(1, &p, at(base, stall_end_ms + u64::from(i)));
            if !matches!(action, Action::Accept) {
                violations += 1;
                if violations <= 2 {
                    println!("      pkt {i}: violation = {:?}, strikes = {:?}", viol, e.strikes(1));
                }
            }
            // Kick olmamalı
            assert!(
                !matches!(action, Action::Kick(_)),
                "ağ duraklaması oyuncuyu kick'lememeli (i={})",
                i
            );
        }
        assert!(
            violations <= 1,
            "tek bir duraklama en fazla 1 ihlal üretmeli, üretilen: {}",
            violations
        );
        assert!(
            e.strikes(1).unwrap_or(0) < 12,
            "ceza puanı kick eşiğine ulaşmamalı, puan: {:?}",
            e.strikes(1)
        );
    }

    /// REGRESYON: İstemcinin bildirdiği absürt hız (1000 km/s) kendi hız
    /// tavanını yükseltmemeli.
    #[test]
    fn absurd_reported_speed_does_not_raise_own_ceiling() {
        let (e, base) = engine();
        // İlk paket taban çizgisini kurar.
        let p1 = pkt(1, 5000, 0.0, 0.0, 0.0, 100.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        // İkinci pakette hileci 1000 km/s bildiriyor. Tavan 130 km/s (yokuş
        // bonusu olmadan 136.5) olduğu için reddedilmelidir.
        let p2 = pkt(2, 5033, 0.6, 0.0, 0.0, 1000.0);
        let (a2, v2) = e.validate_verbose(1, &p2, at(base, 33));
        assert!(
            !matches!(a2, Action::Accept),
            "1000 km/s tavanı aşan hız reddedilmeli: {:?}",
            v2
        );

        // Arka arkaya gelen yüksek bildirimler de tavanı yükseltmemeli.
        let mut violations = 0;
        for i in 2..10u32 {
            let t = i * 33;
            let p = pkt(i + 1, 5000 + t, 0.6 * f64::from(i), 0.0, 0.0, 1000.0);
            if !matches!(e.validate(1, &p, at(base, u64::from(t))), Action::Accept) {
                violations += 1;
            }
        }
        assert!(violations > 0, "yüksek bildirilen hız tavanı yükseltmemeli");
    }

    /// REGRESYON: Yeniden handshake ceza puanlarını sıfırlamamalı.
    #[test]
    fn re_handshake_does_not_reset_strikes() {
        let (e, base) = engine();
        // İlk paket taban çizgisini kurar (rebaseline) - ihlal sayılmaz.
        let p1 = pkt(1, 5000, 0.0, 0.0, 0.0, 100.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        // Hileci 5000 m'lik sıçrama yapar -> Teleport ihlali, ceza puanı yazılır.
        let p2 = pkt(2, 5033, 5000.0, 0.0, 0.0, 100.0);
        let (a2, v2) = e.validate_verbose(1, &p2, at(base, 33));
        assert!(matches!(a2, Action::Rollback(_)), "sıçrama geri alınmalı: {:?}", v2);
        let strikes_before = e.strikes(1).unwrap_or(0);
        assert!(strikes_before > 0, "ihlal ceza puanı yazmalı, puan: {}", strikes_before);

        // Hileci yeniden handshake yapıyor (sunucu register_player'ı tekrar çağırıyor).
        e.register_player(1, false);
        let strikes_after = e.strikes(1).unwrap_or(0);
        assert_eq!(
            strikes_before, strikes_after,
            "yeniden handshake ceza puanlarını sıfırlamamalı"
        );
    }

    /// REGRESYON: FakeLag tek başına kick'e yol açmamalı (ağ sorunu hile değildir).
    #[test]
    fn fake_lag_alone_does_not_kick() {
        let (e, base) = engine();
        let mut ts = 5000u32;
        let mut seq = 1u32;
        // Oyuncu 2 saniyelik bir gecikme yaşıyor: paketler geç geliyor.
        for i in 0..40u32 {
            ts += 33;
            seq += 1;
            // İstemci saati sunucudan 2 saniye geride kalıyor.
            let p = pkt(seq, ts - 2000, 1.0 * f64::from(i), 0.0, 0.0, 100.0);
            let action = e.validate(1, &p, at(base, u64::from(i) * 33 + 2500));
            assert!(
                !matches!(action, Action::Kick(_)),
                "FakeLag tek başına kick'e yol açmamalı (i={})",
                i
            );
        }
    }

    /// REGRESYON: Gecikme (fake-lag) artışı makul bir sürede kendiliğinden
    /// sönmlenmeli ve tek başına kick'e yol açmamalı.
    ///
    /// Düzeltme öncesi taban ofset yalnızca 200 µs/s ile sızıyordu; 2.5 sn'lik
    /// bir gecikme artışının toparlanması 12_500 sn (3.5 saat) sürüyordu ve
    /// oyuncu bu süre boyunca "gecikmeli" görünüyordu.
    #[test]
    fn fake_lag_delay_decays_and_never_kicks_on_own() {
        let (e, base) = engine();
        let mut ts = 5000u32;
        let mut seq = 1u32;

        // Faz 1: normal paketler (gecikme yok).
        for i in 0..10u32 {
            ts += 100;
            seq += 1;
            let p = pkt(seq, ts, f64::from(i) * 10.0, 0.0, 0.0, 100.0);
            assert!(
                matches!(e.validate(1, &p, at(base, u64::from(i + 1) * 100)), Action::Accept),
                "normal paket kabul edilmeli (i={})",
                i
            );
        }

        // Faz 2: paketler 3 saniye gecikmeli geliyor (gecikme artışı).
        // Taban ofset 50 ms/s ile yukarı sızdığı için gecikme zamanla azalır
        // ve ~10 saniye içinde eşiğin (2.5 sn) altına iner.
        let mut violations_before = 0;
        let mut violations_after = 0;
        for i in 0..200u32 {
            ts += 100;
            seq += 1;
            let p = pkt(seq, ts, 100.0 + f64::from(i) * 1.0, 0.0, 0.0, 100.0);
            let (action, viol) =
                e.validate_verbose(1, &p, at(base, 1100 + u64::from(i) * 100 + 3000));
            assert!(
                !matches!(action, Action::Kick(_)),
                "FakeLag tek başına kick'e yol açmamalı (i={})",
                i
            );
            if viol == Some(Violation::FakeLag) {
                if i < 100 {
                    violations_before += 1;
                } else {
                    violations_after += 1;
                }
            }
        }
        assert!(
            violations_before > 0,
            "gecikme artışı FakeLag olarak yakalanmalı, yakalanan: {}",
            violations_before
        );
        assert!(
            violations_after < violations_before,
            "gecikme kendiliğinden sönmlenmeli (önce: {}, sonra: {})",
            violations_before,
            violations_after
        );

        // Faz 3: gecikme normale döndükten sonra paketler tekrar kabul edilir.
        for i in 0..5u32 {
            ts += 100;
            seq += 1;
            let p = pkt(seq, ts, 300.0 + f64::from(i), 0.0, 0.0, 100.0);
            let (action, viol) = e.validate_verbose(1, &p, at(base, 21_100 + u64::from(i) * 100));
            assert!(
                matches!(action, Action::Accept),
                "gecikme normale döndükten sonra paket kabul edilmeli: {:?}",
                viol
            );
        }
    }

    /// REGRESYON: Sunucu tarafında ölçülen yüksek gecikme (ping), hareket
    /// bütçesinde jitter payı tanır. 5 ms'lik oyuncu ile 300 ms'lik oyuncu
    /// aynı toleransı almamalıdır.
    #[test]
    fn measured_ping_relaxes_movement_tolerance() {
        // Aynı paket dizisi: bütçe tüketildikten sonra 6 m'lik sıçrama
        // ping'siz reddedilmeli, 300 ms ping ile kabul edilmelidir.
        let run = |ping_ms: u32| -> Action {
            let (e, base) = engine();
            if ping_ms > 0 {
                e.set_ping(1, ping_ms);
            }
            // Bütçeyi tüketen bir dizi (raporlanan hız meşru, konum hız limitini
            // aşıyor -> bütçe yavaş yavaş erir).
            assert!(matches!(e.validate(1, &pkt(1, 5000, 0.0, 0.0, 0.0, 100.0), at(base, 0)), Action::Accept));
            assert!(matches!(e.validate(1, &pkt(2, 5033, 30.0, 0.0, 0.0, 100.0), at(base, 33)), Action::Accept));
            assert!(matches!(e.validate(1, &pkt(3, 5066, 60.0, 0.0, 0.0, 100.0), at(base, 66)), Action::Accept));
            // Bütçe artık ~2.6 m: 6 m'lik sıçrama ping'siz ihlaldir.
            e.validate(1, &pkt(4, 5099, 66.0, 0.0, 0.0, 100.0), at(base, 99))
        };

        assert!(
            !matches!(run(0), Action::Accept),
            "ping ölçülmemişken sıçrama reddedilmeli"
        );
        assert!(
            matches!(run(300), Action::Accept),
            "300 ms ping'li oyuncuya jitter payı tanınmalı"
        );
    }

    /// REGRESYON: Sunucunun yetkilendirmediği uzun bir duraklamadan sonra
    /// sınırsız ışınlama yapılamamalı (dur-paussla-ışınlan hilesi).
    #[test]
    fn long_pause_does_not_allow_unbounded_teleport() {
        let (e, base) = engine();
        let p1 = pkt(1, 5000, 0.0, 0.0, 0.0, 100.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        // 6 saniye sonra 5 km'lik sıçrama: 500 m sınırını aşıyor -> ihlal.
        let p2 = pkt(2, 5000 + 6000, 5000.0, 0.0, 0.0, 100.0);
        let (action, viol) = e.validate_verbose(1, &p2, at(base, 6000));
        assert!(
            !matches!(action, Action::Accept),
            "uzun duraklamadan sonra sınırsız ışınlama kabul edilmemeli: {:?}",
            viol
        );
        assert!(viol.is_some(), "ihlal kaydedilmeli");
        assert!(e.strikes(1).unwrap_or(0) > 0, "ceza puanı yazılmalı");
    }

    /// REGRESYON: Sunucu grace'i TEK SEFERLİKTİR. Kullanıldıktan sonra ikinci
    /// bir büyük sıçrama cezalandırılmalıdır (sürekli açık bir muafiyet penceresi
    /// "ücretsiz ışınlama" açığıdır).
    #[test]
    fn server_grace_is_single_use() {
        let (e, base) = engine();
        let p1 = pkt(1, 5000, 0.0, 0.0, 0.0, 100.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        // Sunucu meşru geçiş (respawn) yetkisi veriyor.
        e.authorize_respawn(1, 15);
        let p2 = pkt(2, 5033, 400.0, 0.0, 0.0, 100.0);
        let (a2, v2) = e.validate_verbose(1, &p2, at(base, 33));
        assert!(matches!(a2, Action::Accept), "grace içinde sıçrama kabul edilmeli: {:?}", v2);
        assert_eq!(e.strikes(1), Some(0), "grace içinde ceza puanı oluşmamalı");

        // Grace tüketildi: ikinci bir büyük sıçrama artık cezalandırılmalı.
        let p3 = pkt(3, 5066, 900.0, 0.0, 0.0, 100.0);
        let (a3, v3) = e.validate_verbose(1, &p3, at(base, 66));
        assert!(
            !matches!(a3, Action::Accept),
            "grace tükendikten sonra sıçrama kabul edilmemeli: {:?}",
            v3
        );
        assert!(e.strikes(1).unwrap_or(0) > 0, "ceza puanı yazılmalı");
    }

    /// REGRESYON: Momentum tavanı mutlak hız sınırını aşamaz ve yalnızca
    /// sınırlı bir süre yüksek kalır (istemci kendi tavanını yükseltemez).
    #[test]
    fn momentum_ceiling_is_bounded_in_time_and_value() {
        let (e, base) = engine();
        // Dik yokuş inişi: sunucu 215 km/s'lik (mutlak fiziksel sınır) tavanı
        // kendisi verir ve momentum penceresini açar.
        let p1 = pkt(1, 5000, 36.0, 100.0, 0.0, 130.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        let p2 = pkt(2, 8000, 86.0, 92.0, 0.0, 200.0);
        assert!(matches!(e.validate(1, &p2, at(base, 3000)), Action::Accept));

        // Düz yolda momentum penceresi hâlâ açık (5 sn): 190 km/s kabul edilir.
        let p3 = pkt(3, 9000, 136.0, 92.0, 0.0, 190.0);
        assert!(matches!(e.validate(1, &p3, at(base, 4000)), Action::Accept));

        // Momentum penceresi doldu (t=8000) ve düz yoldayız: tavan 136.5 km/s.
        // 190 km/s bildirimi artık ihlaldir.
        let p4 = pkt(4, 13100, 180.0, 92.0, 0.0, 190.0);
        let (a4, v4) = e.validate_verbose(1, &p4, at(base, 8100));
        assert!(
            !matches!(a4, Action::Accept),
            "momentum penceresi sonrası yüksek hız kabul edilmemeli: {:?}",
            v4
        );
    }

    #[test]
    fn highway_teleport_jump_caught_and_increments_counters() {
        let (e, base) = engine();
        // Driving on highway at 90 km/h (25 m/s)
        for i in 0..10u32 {
            let t = i * 33;
            let p = pkt(i + 1, 5000 + t, 25.0 * f64::from(t) / 1000.0, 0.0, 0.0, 90.0);
            assert!(matches!(e.validate(1, &p, at(base, u64::from(t))), Action::Accept));
        }

        // Sudden 250 m mid-highway jump in 33 ms -> caught as Teleport even below 500 m
        let p_tp1 = pkt(11, 5000 + 330, 260.0, 0.0, 0.0, 90.0);
        let (a1, v1) = e.validate_verbose(1, &p_tp1, at(base, 330));
        assert!(matches!(a1, Action::Rollback(_)), "First highway teleport must rollback");
        assert_eq!(v1, Some(Violation::Teleport));

        // Second jump -> Kick
        let p_tp2 = pkt(12, 5000 + 363, 4000.0, 0.0, 0.0, 90.0);
        let (a2, v2) = e.validate_verbose(1, &p_tp2, at(base, 363));
        assert!(matches!(a2, Action::Kick(Violation::Teleport)));
        assert_eq!(v2, Some(Violation::Teleport));

        let stats = e.stats_snapshot();
        assert_eq!(stats.teleport, 2);
        assert_eq!(stats.rollbacks, 1);
        assert_eq!(stats.kicks, 1);
        assert_eq!(stats.count_for(Violation::Teleport), 2);
    }

    #[test]
    fn legit_f7_service_garage_ferry_transition_no_false_positive_and_no_cheat_loophole() {
        let (e, base) = engine();

        // 1. Zone-authorized F7 service / garage transition (even while moving)
        let p1 = pkt(1, 5000, 1000.0, 10.0, 2000.0, 80.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        e.authorize_teleport(1);
        e.authorize_respawn(1, 12);
        let p_service = pkt(2, 5033, -59601.3, 12.0, -7667.9, 0.0);
        let (a_srv, v_srv) = e.validate_verbose(1, &p_service, at(base, 33));
        assert!(matches!(a_srv, Action::Accept), "Authorized F7/service teleport must be accepted: {:?}", v_srv);
        assert_eq!(e.strikes(1), Some(0));

        // 2. Legit unlisted ferry crossing: stationary (< 5 km/h) before & after + >= 2.0 s loading pause
        let p_ferry_wait = pkt(3, 5500, -59601.3, 12.0, -7667.9, 0.0);
        assert!(matches!(e.validate(1, &p_ferry_wait, at(base, 500)), Action::Accept));

        // 3.5 s loading screen -> Dover port 35 km away at 0 km/h
        let p_ferry_land = pkt(4, 9000, -25000.0, 10.0, -4000.0, 0.0);
        let (a_ferry, v_ferry) = e.validate_verbose(1, &p_ferry_land, at(base, 4000));
        assert!(matches!(a_ferry, Action::Accept), "Legit ferry crossing must be accepted: {:?}", v_ferry);
        assert_eq!(e.strikes(1), Some(0));
        assert_eq!(e.stats_snapshot().teleport, 0);

        // 3. Anti-loophole check: repeated stationary pause-and-teleport within 60 s MUST be caught!
        let p_abuse = pkt(5, 13000, 15000.0, 10.0, 10000.0, 0.0);
        let (a_abuse, v_abuse) = e.validate_verbose(1, &p_abuse, at(base, 8000));
        assert!(matches!(a_abuse, Action::Rollback(_)), "Repeated pause-teleport within 60 s must be caught");
        assert_eq!(v_abuse, Some(Violation::Teleport));
        assert_eq!(e.stats_snapshot().teleport, 1);

        // 4. Anti-loophole check: stationary jump WITHOUT >= 2s pause MUST be caught even after 60s!
        let (e2, base2) = engine();
        assert!(matches!(e2.validate(1, &pkt(1, 5000, 0.0, 0.0, 0.0, 0.0), at(base2, 0)), Action::Accept));
        let (a_fast, v_fast) = e2.validate_verbose(1, &pkt(2, 5500, 10_000.0, 0.0, 0.0, 0.0), at(base2, 500));
        assert!(matches!(a_fast, Action::Rollback(_)));
        assert_eq!(v_fast, Some(Violation::Teleport));
    }

    #[test]
    fn impossible_positive_acceleration_and_vector_reversal_caught_with_counter() {
        // Part A: Impossible instantaneous positive acceleration spike (0 -> 115 km/h in 33 ms)
        let (e, base) = engine();
        let p1 = pkt(1, 5000, 0.0, 0.0, 0.0, 0.0);
        assert!(matches!(e.validate(1, &p1, at(base, 0)), Action::Accept));

        let p_boost = pkt(2, 5033, 1.0, 0.0, 0.0, 115.0);
        let (a_boost, v_boost) = e.validate_verbose(1, &p_boost, at(base, 33));
        assert!(matches!(a_boost, Action::Rollback(_)), "Instant 0->115 km/h boost must rollback");
        assert_eq!(v_boost, Some(Violation::Acceleration));
        assert_eq!(e.stats_snapshot().acceleration, 1);
        assert_eq!(e.stats_snapshot().rollbacks, 1);

        // Part B: Sustained impossible positive acceleration over window (0 -> 108 km/h = 30 m/s in 150 ms -> 200 m/s^2)
        let (e2, base2) = engine();
        assert!(matches!(e2.validate(1, &pkt(1, 5000, 0.0, 0.0, 0.0, 0.0), at(base2, 0)), Action::Accept));
        let (a2, v2) = e2.validate_verbose(1, &pkt(2, 5150, 4.0, 0.0, 0.0, 108.0), at(base2, 150));
        assert!(matches!(a2, Action::Rollback(_)));
        assert_eq!(v2, Some(Violation::Acceleration));
        assert_eq!(e2.stats_snapshot().acceleration, 1);

        // Part C: High-speed 180-degree velocity vector reversal (moving +X at 90 km/h -> instant -X at 90 km/h)
        let (e3, base3) = engine();
        assert!(matches!(e3.validate(1, &pkt(1, 5000, 0.0, 0.0, 0.0, 90.0), at(base3, 0)), Action::Accept));
        assert!(matches!(e3.validate(1, &pkt(2, 5033, 0.825, 0.0, 0.0, 90.0), at(base3, 33)), Action::Accept));
        // Instant 180-deg flip: moved -0.825 m in 33 ms while still reporting 90 km/h!
        let (a_rev, v_rev) = e3.validate_verbose(1, &pkt(3, 5066, 0.0, 0.0, 0.0, 90.0), at(base3, 66));
        assert!(matches!(a_rev, Action::Rollback(_)), "180-deg high-speed vector reversal must rollback");
        assert_eq!(v_rev, Some(Violation::Acceleration));
        assert_eq!(e3.stats_snapshot().acceleration, 1);
    }

    #[test]
    fn nan_inf_and_out_of_bounds_fields_rejected_as_invalid_data_with_counter() {
        let mut cfg = AntiCheatConfig::default();
        cfg.kick_threshold = 100; // Keep player alive across all field checks
        let e = AntiCheatEngine::new(cfg);
        e.register_player(1, false);
        let base = Instant::now();

        let cases: Vec<(&str, PlayerSyncPacket)> = vec![
            ("pos_x NaN", pkt(1, 5000, f64::NAN, 0.0, 0.0, 0.0)),
            ("pos_z Inf", pkt(2, 5033, 0.0, 0.0, f64::INFINITY, 0.0)),
            ("pos_x > world_limit_m", pkt(3, 5066, 2_500_000.0, 0.0, 0.0, 0.0)),
            ("trailer_pos_x NaN", {
                let mut p = pkt(4, 5099, 0.0, 0.0, 0.0, 0.0);
                p.trailer_pos_x = f64::NAN;
                p
            }),
            ("trailer_pos_z > world_limit_m", {
                let mut p = pkt(5, 5132, 0.0, 0.0, 0.0, 0.0);
                p.trailer_pos_z = -3_000_000.0;
                p
            }),
            ("heading NaN", {
                let mut p = pkt(6, 5165, 0.0, 0.0, 0.0, 0.0);
                p.heading = f32::NAN;
                p
            }),
            ("pitch Inf", {
                let mut p = pkt(7, 5198, 0.0, 0.0, 0.0, 0.0);
                p.pitch = f32::NEG_INFINITY;
                p
            }),
            ("roll NaN", {
                let mut p = pkt(8, 5231, 0.0, 0.0, 0.0, 0.0);
                p.roll = f32::NAN;
                p
            }),
            ("speed_kph Inf", pkt(9, 5264, 0.0, 0.0, 0.0, f32::INFINITY)),
            ("steer_angle OOB", {
                let mut p = pkt(10, 5297, 0.0, 0.0, 0.0, 0.0);
                p.steer_angle = 2.0;
                p
            }),
            ("wheel_rotation NaN", {
                let mut p = pkt(11, 5330, 0.0, 0.0, 0.0, 0.0);
                p.wheel_rotation = f32::NAN;
                p
            }),
        ];

        for (idx, (label, p)) in cases.iter().enumerate() {
            let (action, viol) = e.validate_verbose(1, p, at(base, (idx as u64) * 33));
            assert!(matches!(action, Action::Drop), "{label} must be dropped");
            assert_eq!(viol, Some(Violation::InvalidData), "{label} must report InvalidData");
        }

        let stats = e.stats_snapshot();
        assert_eq!(stats.invalid_data, cases.len() as u64);
        assert_eq!(stats.total_violations(), cases.len() as u64);
    }
}


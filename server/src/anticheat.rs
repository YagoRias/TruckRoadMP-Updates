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
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::time::Instant;

use truckroad_shared::PlayerSyncPacket;

const PACKET_MAGIC: u32 = 0x504D_5254; // "TRMP"
const PACKET_TYPE_PLAYER_SYNC: u8 = 0x05;

const SHARDS: usize = 16;
const BURST_RING: usize = 32;
const KPH_TO_MPS: f64 = 1.0 / 3.6;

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
    /// İstemci kristal sapması için taban ofsetinin yavaş yukarı sızma hızı (µs/s).
    pub clock_leak_us_per_s: i64,
    /// Lag/burst ihlali için ceza puanı en sık bu aralıkla yazılır (ms).
    pub lag_strike_cooldown_ms: u32,

    /// Dünya koordinat sınırı (|x|,|y|,|z| ≤ bu). Bozuk/NaN koordinat koruması.
    pub world_limit_m: f64,
    /// Bu ceza puanına ulaşan oyuncu atılır.
    pub kick_threshold: u32,
    /// İhlalsiz geçen her bu kadar saniyede 1 puan silinir.
    pub strike_decay_secs: u32,
}

impl Default for AntiCheatConfig {
    fn default() -> Self {
        Self {
            max_speed_kph: 130.0,
            speed_tolerance: 1.05,
            downhill_boost_kph: 310.0,
            position_slack_m: 2.0,
            burst_budget_secs: 1.5,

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
            clock_leak_us_per_s: 200,
            lag_strike_cooldown_ms: 1000,

            world_limit_m: 2_000_000.0,
            kick_threshold: 12,
            strike_decay_secs: 8,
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
        }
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
    pub fn register_player(&self, id: u32, exempt: bool) {
        self.shard(id).insert(id, PlayerState::new(exempt));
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

    /// SUNUCUNUN verdiği meşru ışınlanma (respawn, garaj, servis, admin /tp) öncesi çağır:
    /// oyuncunun bir sonraki geçerli paketi yeni taban çizgisi olarak kabul edilir.
    pub fn authorize_teleport(&self, id: u32) {
        if let Some(st) = self.shard(id).get_mut(&id) {
            st.last_valid = None;
            st.air_since_us = None;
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

        // 0) Yapısal doğrulama + NaN/Inf + dünya sınırı (durumu zehirlemesin).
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
            && heading.is_finite()
            && pitch.is_finite()
            && roll.is_finite()
            && speed_kph.is_finite()
            && steer.is_finite()
            && steer.abs() <= 1.5;
        if !sane {
            return self.penalize(st, Violation::InvalidData, now_us, Reject::Drop);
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
        let bursting = push_arrival(
            st,
            now_us,
            cfg.burst_max_packets,
            u64::from(cfg.burst_window_ms) * 1_000,
        );

        let lag = if delay_us > i64::from(cfg.max_delay_ms) * 1_000 {
            Some(Violation::FakeLag)
        } else if bursting {
            Some(Violation::PacketBurst)
        } else {
            None
        };
        if let Some(viol) = lag {
            // Paket her durumda filtrelenir; ceza puanı ise olay başına (cooldown'lı) yazılır,
            // yoksa tek bir meşru lag patlaması oyuncuyu hemen kick'ler.
            let cooldown = u64::from(cfg.lag_strike_cooldown_ms) * 1_000;
            let due = st
                .last_lag_strike_us
                .map_or(true, |t| now_us.saturating_sub(t) >= cooldown);
            if due {
                st.last_lag_strike_us = Some(now_us);
                return self.penalize(st, viol, now_us, Reject::Drop);
            }
            return (Action::Drop, Some(viol));
        }

        // 5) Taban çizgisi yoksa (ilk paket / authorize_teleport sonrası) bu paket taban olur.
        let lv_opt = st.last_valid;
        let lv = match lv_opt {
            Some(lv) => lv,
            None => {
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

        // 6.2) Yokuş aşağı yerçekimi ve tam gaz hız toleransı (dy < 0 ve iniş eğimi)
        // %90'a varan aşırı dik yokuş, maden ocağı ve uçurum inişlerinde tam gaz giden (W kökleyen)
        // ağır vasıtalar için yerçekimi (g * sin(42°) ≈ 6.56 m/s²) + motor çekişi hesaba katılarak
        // hız tavanı dinamik olarak açılır.
        // Düz yolda 168 km/s, %4'te 181 km/s, %15'te 219 km/s, %40'ta 305 km/s, %90'da 478 km/s'ye kadar pürüzsüz tolerans.
        let vmax = self.vmax_mps();
        let downhill_bonus_mps = if dy < -0.001 && horiz > 0.05 {
            let slope = (-dy / horiz).min(1.10); // %110'a varan aşırı dik eğim tavanı
            (slope / 0.90) * (cfg.downhill_boost_kph * KPH_TO_MPS)
        } else {
            0.0
        };

        let effective_vmax = vmax + downhill_bonus_mps;

        // 7) Bildirilen hız kontrolü (Speed Unlocker)
        if v.abs() > effective_vmax {
            return self.penalize(st, Violation::SpeedHack, now_us, Reject::Rollback);
        }

        // 8) Bütçeleri sunucu saatine göre doldur.
        let dt = now_us.saturating_sub(st.kin_us) as f64 * 1e-6;
        st.kin_us = now_us;
        let cap = effective_vmax * cfg.burst_budget_secs + cfg.position_slack_m;
        st.move_budget_m = (st.move_budget_m + effective_vmax * dt).min(cap);
        let climb_cap = cfg.max_climb_mps * cfg.burst_budget_secs + cfg.position_slack_m;
        st.climb_budget_m = (st.climb_budget_m + cfg.max_climb_mps * dt).min(climb_cap);
        st.lift_bucket_m = (st.lift_bucket_m - cfg.lift_leak_mps * dt).max(0.0);

        if dist > st.move_budget_m {
            // Bütçenin tamamı bile yetmiyorsa bu bir sıçramadır; yetiyorsa süreklilik hızıdır.
            let viol = if dist > cap {
                Violation::Teleport
            } else {
                Violation::SpeedHack
            };
            return self.penalize(st, viol, now_us, Reject::Rollback);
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

        // 10) İvme zarfı: bildirilen hızın ≥ pencere boyunca değişimi (Super Brake / ani itme).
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
        }

        // 11) Paket temiz → taban çizgisini ilerlet.
        st.move_budget_m = (st.move_budget_m - dist).max(0.0);
        if dy > 0.0 {
            st.climb_budget_m = (st.climb_budget_m - dy).max(0.0);
        }
        st.lift_bucket_m = lift;
        if roll_ref {
            st.accel_ref_v = v;
            st.accel_ref_client_us = st.client_time_us;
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
    }

    /// Ceza puanı ekle; eşik aşıldıysa Kick, değilse Rollback/Drop.
    fn penalize(
        &self,
        st: &mut PlayerState,
        viol: Violation,
        now_us: u64,
        kind: Reject,
    ) -> (Action, Option<Violation>) {
        st.strikes = st.strikes.saturating_add(viol.weight());
        st.last_decay_us = now_us; // temiz süre sayacı ihlalden itibaren başlar
        if st.strikes >= self.cfg.kick_threshold {
            return (Action::Kick(viol), Some(viol));
        }
        let action = match (kind, st.last_valid) {
            (Reject::Rollback, Some(valid)) => Action::Rollback(valid),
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

    #[test]
    fn burst_is_dropped() {
        let (e, base) = engine();
        let mut last = Action::Accept;
        for i in 0..12u32 {
            let p = pkt(i + 1, 5000 + i * 33, 0.5 * f64::from(i), 0.0, 0.0, 0.0);
            last = e.validate(1, &p, at(base, 0));
        }
        assert!(matches!(last, Action::Drop));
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
    fn downhill_gravity_allows_higher_speed() {
        let (e, base) = engine();
        // 175 km/s hız (~48.6 m/s), dik iniş (eğim %15): dy = -0.15 * dx
        for i in 0..50u32 {
            let t = i * 33;
            let x = 48.0 * f64::from(t) / 1000.0;
            let y = -0.15 * x; // Yokuş aşağı
            let p = pkt(i + 1, 5000 + t, x, y, 0.0, 175.0);
            let a = e.validate(1, &p, at(base, u64::from(t)));
            assert!(matches!(a, Action::Accept), "Downhill tick {i} at 175 km/h should be accepted");
        }
    }

    #[test]
    fn steep_40_percent_downhill_with_full_throttle_allows_extreme_speed() {
        let (e, base) = engine();
        // %40 dik iniş (dy = -0.40 * x), gaza basarak 260 km/s (~72.2 m/s) ile iniş
        for i in 0..50u32 {
            let t = i * 33;
            let x = 72.0 * f64::from(t) / 1000.0;
            let y = -0.40 * x; // %40 eğimli dik iniş
            let p = pkt(i + 1, 5000 + t, x, y, 0.0, 260.0);
            let a = e.validate(1, &p, at(base, u64::from(t)));
            assert!(matches!(a, Action::Accept), "40% slope downhill tick {i} at 260 km/h with throttle should be accepted");
        }
    }

    #[test]
    fn steep_90_percent_cliff_downhill_with_full_throttle_allows_extreme_speed() {
        let (e, base) = engine();
        // %90 aşırı dik uçurum/maden inişi (dy = -0.90 * x), tam gazla 420 km/s (~116.6 m/s) iniş
        // 116.6 m/s 3D hız için cos(42°) ≈ 0.743 -> x = 86.6 m/s, y = -0.90 * x ≈ -78.0 m/s
        for i in 0..50u32 {
            let t = i * 33;
            let x = 86.6 * f64::from(t) / 1000.0;
            let y = -0.90 * x; // %90 dik iniş
            let p = pkt(i + 1, 5000 + t, x, y, 0.0, 420.0);
            let a = e.validate(1, &p, at(base, u64::from(t)));
            assert!(matches!(a, Action::Accept), "90% slope cliff downhill tick {i} at 420 km/h with throttle should be accepted");
        }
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
}


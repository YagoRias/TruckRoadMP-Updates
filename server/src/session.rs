use std::collections::HashMap;
use std::net::SocketAddr;
use std::time::Instant;
use truckroad_shared::PlayerSyncPacket;

/// Oturum tokenının uzunluğu (bayt): 128 bit.
///
/// Token, sunucu tarafından oturum açılırken üretilir ve istemciye ayrı bir
/// "TRMS" mesajı ile gönderilir. UDP kaynak adresi YALNIZCA oturumun kimliği
/// değildir (uzak bir saldırgan kurbanın adresini taklit edebilir), bu yüzden
/// her paket token ile de yetkilendirilir.
pub const SESSION_TOKEN_LEN: usize = 16;

/// Anti-cheat toleransının gecikmeden türetilen kısmı için ÜST SINIR (ms).
///
/// Anti-cheat, hareket bütçesini `ping_ms` ile genişletir
/// (`ping_allowance_m = ping_ms/1000 * hız * tolerans`). Değer İSTEMCİDEN
/// etkilenebildiği için (istemci kendi zaman damgasını, ya da PONG yankısını
/// geç göndererek gecikmeyi şişirebilir) HİÇBİR ölçüm bu sınırın üstüne
/// çıkamaz:
///
/// * Güvenilmeyen tahmin (istemcinin kendi saatinden türetilen) → kırpılır.
/// * Ölçülen RTT (istemci PONG damgasını yankılıyor) → kırpılır.
///
/// 500 ms, normal oyuncuların tamamını kapsar; anti-cheat'in hareket
/// toleransı bu değerin ötesinde keyfî olarak genişletilemez. Daha yüksek
/// bir değer isteniyorsa sabit buradan değiştirilebilir.
pub const MAX_PING_MS: u32 = 500;

#[allow(dead_code)]
#[derive(Debug, Clone)]
pub struct PlayerSession {
    pub id: u32,
    pub addr: SocketAddr,
    pub name: String,
    pub base_username: String,
    pub steam_id: u64,
    pub last_seen: Instant,
    /// Sunucu tarafında ÖLÇÜLEN gecikme (ms). 0 = henüz ölçülmedi.
    ///
    /// İki kaynak kullanılır:
    /// * **Güvenilir** (`ping_trusted == true`): istemci sunucunun PONG damgasını
    ///   yankıladığında ölçülen GERÇEK round-trip süresi.
    /// * **Güvenilmeyen** (`ping_trusted == false`): istemcinin kendi saatinden
    ///   türetilen tahmin (üst sınıra kırpılmıştır, hileci tarafından
    ///   şişirilebilir).
    pub ping_ms: u32,
    /// Ölçülen gecikme hangi yoldan geldi?
    /// `true` = sunucunun PONG damgasından ölçülen değer (istemcinin saatine
    /// bağlı değildir, ama istemci yankıyı geç göndererek şişirebilir → üst
    /// sınıra kırpılır). `false` = istemcinin kendi saatinden türetilen,
    /// güvenilmeyen tahmin (yine üst sınıra kırpılır).
    pub ping_trusted: bool,
    /// Sunucunun gönderdiği son PONG'un damgası. İstemci bir sonraki PING'in
    /// `sequence` alanında bu değeri yankılar; sunucu böylece gerçek RTT'yi
    /// ölçebilir (istemci değişikliği gerektiren, güvenilir yol).
    pub pong_stamp: u32,
    /// Son PONG'un gönderildiği an (yalnızca `pong_stamp` yanıtlanırsa RTT
    /// hesaplanır).
    pub pong_sent_at: Option<Instant>,
    /// Bu oturumun sunucu tarafından verilen oturum tokenı (128 bit).
    ///
    /// Paketler yalnızca kaynak adresine göre yetkilendirilirse, UDP kaynak
    /// adresini taklit eden bir saldırgan kurbanın (hatta yöneticinin)
    /// oturumunu ele geçirebilir. Token bunu engeller.
    pub token: [u8; SESSION_TOKEN_LEN],
    /// İstemci tokenı bir kez doğru gönderdi mi? (yalnızca gözlem amaçlı)
    pub token_confirmed: bool,
    /// Token'sız paket kabul edildiğinde bir kez uyarı basıldı mı?
    pub token_warning_logged: bool,
    /// "Token eksik" reddi için istemciye bilgilendirme gönderildi mi?
    pub token_reject_notified: bool,
    /// Son başarılı handshake'in zamanı. Token "muafiyet penceresi" bu
    /// andan itibaren işler.
    pub last_handshake_at: Instant,
    /// (sunucu_saat_ms - istemci_zaman_damgası_ms) farkının öğrenilmiş EN DÜŞÜK
    /// değeri. İstemci saati sunucudan bağımsız bir epoch kullandığı için mutlak
    /// fark "anlamlı gecikme" değildir; farkın tabanı sabittir (kayma + en iyi
    /// gecikme) ve mevcut farkla arasındaki fark gerçek ağ gecikmesidir.
    pub ping_offset_ms: Option<i64>,
    pub last_sync: Option<PlayerSyncPacket>,
    pub is_admin: bool,
    pub spawned_at: Instant,
    pub last_telemetry_log: Instant,
    pub aoi_known_players: std::collections::HashSet<u32>,
    /// Secondary 1000m/1150m Road-Event AOI subscription set (max 16 active).
    pub known_road_events: std::collections::HashSet<u64>,
    /// Oyuncu şu an bir NCZ bölgesinde mi (yalnızca doğrulanmış paketlerle güncellenir).
    pub in_zone: bool,
    /// NCZ/servis çıkışı sonrası geçici hayalet modu bitiş zamanı.
    pub ghost_until: Option<Instant>,
    /// Son servis ışınlanma yetkisi verilme zamanı (kötüye kullanım sınırı).
    pub last_zone_tp: Option<Instant>,
    /// Oyuncu tırının/dorsesinin tam yapılandırması (birleştirilmiş blob).
    pub customization: Option<Vec<u8>>,
    /// Yapılandırma parçalarının birleştirme durumu.
    pub customization_hash: u32,
    pub customization_received: u8,
    pub customization_expected: u8,
    /// Oyuncu aracinin tam tanimi (ham .sii) - tirma ve dorse icin ayri ayri.
    pub definition_truck: Option<Vec<u8>>,
    pub definition_trailer: Option<Vec<u8>>,
    /// Parca birlestirme durumu (stream 0 = tir, 1 = dorse).
    pub definition_state: [DefinitionStreamState; 2],
}

/// Bir tanim akisinin birlestirme durumu.
#[allow(dead_code)]
#[derive(Debug, Clone, Default)]
pub struct DefinitionStreamState {
    pub received: u8,
    pub expected: u8,
    pub data: Vec<u8>,
}

/// Üretilen oturum tokenı (128 bit, işletim sistemi CSPRNG'sinden).
///
/// `truckroad_shared::crypto::random_nonce()` işletim sistemi rastgelelik
/// kaynağını (`OsRng`) kullanır; sunucu için ek bir bağımlılık gerekmez.
pub fn generate_session_token() -> [u8; SESSION_TOKEN_LEN] {
    truckroad_shared::crypto::random_nonce()
}

/// Sunucu kurucusuna / yöneticilere ait sayılan kullanıcı adları.
///
/// Bu adlar GÖRÜNEN AD etiketi olarak da kullanılamaz: aksi halde bir oyuncu
/// "[YAGOME] KendiAdi" görünümüyle kurucuyu taklit edebilirdi.
pub const RESERVED_ACCOUNT_NAMES: [&str; 4] = ["yagome", "founder", "owner", "admin"];

/// Bir ad (etiket dahil) kurucu/yönetici adı mı?
fn is_reserved_account_name(name: &str) -> bool {
    let cleaned: String = name
        .chars()
        .filter(|c| c.is_alphanumeric())
        .collect::<String>()
        .to_ascii_lowercase();
    RESERVED_ACCOUNT_NAMES.iter().any(|r| cleaned == *r)
}

/// Görünen oyuncu adını güvenli hale getirir.
///
/// İstemci istediği bir "etiket" (`[TRMP] Driver`) gönderebilir. Etiket
/// korunur, ancak asıl isim DAHİ KİMLİĞİ doğrulanmış `base_username` ile
/// değiştirilir: aksi halde bir istemci kendi adıyla başka bir sürücüyü
/// taklit edebilirdi. Kurucu/yönetici adlarını taşıyan etiketler (ör.
/// "[YAGOME]") tamamen düşürülür.
///
/// Dürüst istemcide ad DEĞİŞMEZ.
pub fn sanitize_display_name(raw: &str, base_username: &str) -> String {
    let raw = raw.trim();
    let mut prefix = String::new();
    let mut rest = raw;
    // `extract_base_username` ile aynı mantık: baştaki tüm "[...]" grupları
    // etikettir, geri kalan kısım asıl isimdir.
    loop {
        if !rest.starts_with('[') {
            break;
        }
        let close = match rest.find(']') {
            Some(c) => c,
            None => break,
        };
        let tag = &rest[1..close];
        if !is_reserved_account_name(tag) {
            prefix.push_str(&rest[..=close]);
        }
        rest = rest[close + 1..].trim_start();
    }
    if prefix.is_empty() {
        base_username.to_string()
    } else {
        format!("{} {}", prefix, base_username)
    }
}

#[allow(dead_code)]
impl PlayerSession {
    /// Oturum tokenını hex olarak döndürür (log/istek için).
    pub fn token_hex(&self) -> String {
        truckroad_shared::crypto::hex_encode(&self.token)
    }

    /// Gelen token ile bu oturumun tokenını sabit zamanlı karşılaştırır.
    ///
    /// `truckroad_shared::crypto::constant_time_eq_hex` ham bayt dizileri
    /// üzerinde de sabit zamanlı çalışır (hex metin değil).
    pub fn token_matches(&self, token: &[u8; SESSION_TOKEN_LEN]) -> bool {
        truckroad_shared::crypto::constant_time_eq_hex(&self.token, token)
    }

    /// Sunucu tarafı gecikme (ping) tahminini günceller.
    ///
    /// `server_now_ms`: sunucunun kendi monotonik saati (ms) - `SessionManager::server_now_ms()`.
    /// `client_ts_ms`: istemcinin gönderdiği zaman damgası (istemcinin `steady_clock` epoch'u, ms).
    ///
    /// İstemci saati sunucudan BAĞIMSIZ bir epoch kullandığı için mutlak fark
    /// "anlamlı gecikme" değildir (muhtemelen büyük veya negatif olur). Ancak
    /// farkın gözlenen EN DÜŞÜK değeri (sabit kayma + en iyi gecikme) sabittir;
    /// mevcut fark ile bu taban arasındaki fark gerçek ağ gecikmesini verir.
    ///
    /// GÜVENLİK: Bu tahmin istemcinin bildirdiği zamana dayanır, yani
    /// HİLECİ TARAFINDAN ŞİŞİRİLEBİLİR. Anti-cheat toleransı bu değerle
    /// genişlediği için sonuç `MAX_PING_MS` ile sınırlanır. Gerçek
    /// RTT için `observe_pong_echo` kullanılmalıdır.
    ///
    /// Güncelleme "outlier'a dayanıklı"dır: tek bir sıçrama tahmini sadece
    /// %25 kaydırır, aşırı büyük ölçümler tamamen yok sayılır.
    pub fn update_ping(&mut self, server_now_ms: i64, client_ts_ms: u64) {
        /// 2 saniyeden büyük ölçüm geçersiz sayılır (istemci saati sıfırlanmış
        /// ya da sahte veri gönderilmiş olabilir).
        const MAX_VALID_SAMPLE_MS: i64 = 2_000;

        if client_ts_ms == 0 {
            // İstemci zaman damgası başlatılmamış - ölçüm yapılamaz.
            return;
        }
        let delta = server_now_ms - client_ts_ms as i64;
        match self.ping_offset_ms {
            None => {
                // İlk ölçüm: taban = kayma + en iyi gecikme.
                self.ping_offset_ms = Some(delta);
                self.ping_ms = 0;
            }
            Some(base) => {
                if delta < base - MAX_VALID_SAMPLE_MS {
                    // İstemci saati sıfırlanmış (bilgisayar yeniden başlamış):
                    // tabanı sıfırla, tahmini sıfırla.
                    self.ping_offset_ms = Some(delta);
                    self.ping_ms = 0;
                } else if delta < base {
                    // Ağ iyileşti: yeni taban (en iyi gecikme düştü).
                    self.ping_offset_ms = Some(delta);
                } else {
                    let sample = delta - base;
                    if sample <= MAX_VALID_SAMPLE_MS {
                        // Yumuşatılmış (EMA, a = 0.25) outlier'a dayanıklı tahmin.
                        let est = self.ping_ms as f64 * 0.75 + sample as f64 * 0.25;
                        self.ping_ms = (est.round().clamp(0.0, u32::MAX as f64) as u32)
                            .min(MAX_PING_MS);
                    }
                }
            }
        }
    }

    /// Bir sonraki PONG için sunucu damgası üretir ve gönderim anını kaydeder.
    ///
    /// Damga `pong_stamp` alanına yazılır; istemci bir sonraki PING'in
    /// `sequence` alanında bu değeri yankıladığında sunucu gerçek RTT'yi
    /// ölçebilir. Mevcut C++ istemci PONG'un `sequence` alanını kullanmadığı
    /// için bu değişiklik mevcut istemciyle de uyumludur.
    pub fn next_pong_stamp(&mut self, now: Instant) -> u32 {
        self.pong_stamp = self.pong_stamp.wrapping_add(1);
        if self.pong_stamp == 0 {
            // 0 "damga yok" anlamına gelmesin.
            self.pong_stamp = 1;
        }
        self.pong_sent_at = Some(now);
        self.pong_stamp
    }

    /// İstemcinin PING paketinde yankıladığı PONG damgasını doğrular.
    ///
    /// Damga eşleşirse, PONG'un gönderildiği an ile yankının geldiği an
    /// arasındaki fark sunucu tarafında ölçülen round-trip süresidir
    /// (istemcinin saati kullanılmaz).
    ///
    /// ÖNEMLİ: İstemci yankıyı istediği kadar GEÇ gönderebilir; bu yüzden
    /// sonuç gerçek RTT'nin bir ÜST SINIRIDIR ve `MAX_PING_MS` ile kırpılır
    /// (anti-cheat toleransı keyfî olarak genişletilemez).
    ///
    /// Ölçümün anlamlı olması için istemci, PONG'u ALDIĞI AN bir "yankı
    /// ping'i" göndermelidir (sıradaki periyodik ping'i beklemek ölçümü
    /// ping periyodu kadar bozar).
    pub fn observe_pong_echo(&mut self, stamp: u32, now: Instant) -> Option<u32> {
        let sent_at = self.pong_sent_at?;
        if self.pong_stamp != stamp || stamp == 0 {
            return None;
        }
        self.pong_sent_at = None;
        let rtt = now.duration_since(sent_at).as_millis() as u32;
        Some(rtt.min(MAX_PING_MS))
    }
}

pub struct SessionManager {
    next_id: u32,
    players: HashMap<u32, PlayerSession>,
    addr_to_id: HashMap<SocketAddr, u32>,
    /// Token -> oturum kimliği. Token ile yetkilendirme için O(1) arama.
    token_to_id: HashMap<[u8; SESSION_TOKEN_LEN], u32>,
    /// Sunucunun kendi monotonik saati (başlangıç anı). Ping ölçümünde
    /// istemci saatinden BAĞIMSIZ bir referans noktası olarak kullanılır.
    epoch: Instant,
}

#[allow(dead_code)]
impl SessionManager {
    pub fn new() -> Self {
        Self {
            next_id: 1,
            players: HashMap::new(),
            addr_to_id: HashMap::new(),
            token_to_id: HashMap::new(),
            epoch: Instant::now(),
        }
    }

    /// Sunucunun kendi monotonik saati (ms). İstemci saatinden bağımsızdır.
    pub fn server_now_ms(&self) -> i64 {
        self.epoch.elapsed().as_millis() as i64
    }

    pub fn register(&mut self, addr: SocketAddr, name: String, base_username: String, steam_id: u64) -> u32 {
        if let Some(&existing_id) = self.addr_to_id.get(&addr) {
            if let Some(player) = self.players.get_mut(&existing_id) {
                // GÜVENLİK: Aynı adresten gelen bir handshake'te SteamID DEĞİŞTİRİLEMEZ.
                // Eski davranış steam_id'yi güncellemiyordu, böylece oturum eski
                // (doğrulanmamış) SteamID'yi koruyordu; yeni davranış ise kimliği
                // sessizce değiştiriyordu. İkisi de hileci bir oturumu devralabilirdi.
                // Doğru davranış: kimlik değişikliğini reddetmek.
                if player.steam_id != steam_id {
                    // Oturum başka bir SteamID'ye devredilmeye çalışılıyor.
                    return 0;
                }
                player.last_seen = Instant::now();
                player.last_handshake_at = Instant::now();
                // Yeniden handshake'te token KORUNUR: istemci aynı bağlantı
                // üzerinden yeniden bağlandığında tokenını değiştirmeden
                // devam edebilmelidir.
                player.name = sanitize_display_name(&name, &player.base_username);
                return existing_id;
            }
        }

        let id = self.next_id;
        self.next_id += 1;

        // YENİ oturum: sunucu tarafından üretilen 128 bitlik rastgele token.
        // Token, oturumun gerçek sahipliğinin kanıtıdır; UDP kaynak adresi
        // taklit edilebildiği için tek başına yeterli değildir.
        let token = generate_session_token();

        let session = PlayerSession {
            id,
            addr,
            name: sanitize_display_name(&name, &base_username),
            base_username,
            steam_id,
            last_seen: Instant::now(),
            ping_ms: 0,
            ping_trusted: false,
            pong_stamp: 0,
            pong_sent_at: None,
            token,
            token_confirmed: false,
            token_warning_logged: false,
            token_reject_notified: false,
            last_handshake_at: Instant::now(),
            ping_offset_ms: None,
            last_sync: None,
            is_admin: false,
            spawned_at: Instant::now(),
            last_telemetry_log: Instant::now(),
            aoi_known_players: std::collections::HashSet::new(),
            known_road_events: std::collections::HashSet::new(),
            in_zone: false,
            ghost_until: None,
            last_zone_tp: None,
            customization: None,
            customization_hash: 0,
            customization_received: 0,
            customization_expected: 0,
            definition_truck: None,
            definition_trailer: None,
            definition_state: [DefinitionStreamState::default(), DefinitionStreamState::default()],
        };

        self.players.insert(id, session);
        self.addr_to_id.insert(addr, id);
        self.token_to_id.insert(token, id);
        id
    }

    pub fn get_by_id(&self, id: u32) -> Option<&PlayerSession> {
        self.players.get(&id)
    }

    pub fn update_name(&mut self, player_id: u32, new_name: String) -> bool {
        if let Some(player) = self.players.get_mut(&player_id) {
            // Etiket korunur, asıl isim daima oturumun DOĞRULANMIŞ taban
            // adına sabitlenir (taklit koruması).
            player.name = sanitize_display_name(&new_name, &player.base_username);
            return true;
        }
        false
    }

    pub fn get_by_id_mut(&mut self, id: u32) -> Option<&mut PlayerSession> {
        self.players.get_mut(&id)
    }

    pub fn get_id_by_addr(&self, addr: &SocketAddr) -> Option<u32> {
        self.addr_to_id.get(addr).copied()
    }

    /// Token ile oturum kimliğini bulur.
    ///
    /// Paketler yalnızca kaynak adresine göre yetkilendirilirse, kaynak
    /// adresini taklit eden bir saldırgan kurbanın oturumunu (hatta yönetici
    /// oturumunu) ele geçirebilir. Token bunu engeller.
    pub fn get_by_token(&self, token: &[u8; SESSION_TOKEN_LEN]) -> Option<u32> {
        self.token_to_id.get(token).copied()
    }

    /// Bir oturumun tokenını döndürür (istemciye gönderilecek ödül için).
    pub fn token_for_id(&self, id: u32) -> Option<[u8; SESSION_TOKEN_LEN]> {
        self.players.get(&id).map(|p| p.token)
    }

    /// Oturumun tokenını yeniler; eski token geçersizleşir.
    pub fn rotate_token(&mut self, id: u32) -> Option<[u8; SESSION_TOKEN_LEN]> {
        let new_token = {
            let player = self.players.get_mut(&id)?;
            let new_token = generate_session_token();
            player.token = new_token;
            player.token_confirmed = false;
            new_token
        };
        self.token_to_id.retain(|_, sid| *sid != id);
        self.token_to_id.insert(new_token, id);
        Some(new_token)
    }

    pub fn remove(&mut self, id: u32) -> Option<PlayerSession> {
        if let Some(player) = self.players.remove(&id) {
            self.addr_to_id.remove(&player.addr);
            self.token_to_id.remove(&player.token);
            Some(player)
        } else {
            None
        }
    }

    pub fn active_count(&self) -> usize {
        self.players.len()
    }

    pub fn iter(&self) -> impl Iterator<Item = &PlayerSession> {
        self.players.values()
    }

    pub fn prune_timeouts(&mut self, timeout_secs: u64) -> Vec<PlayerSession> {
        let now = Instant::now();
        let timed_out_ids: Vec<u32> = self.players
            .iter()
            .filter_map(|(&id, session)| {
                if now.duration_since(session.last_seen).as_secs() >= timeout_secs {
                    Some(id)
                } else {
                    None
                }
            })
            .collect();

        let mut removed = Vec::new();
        for id in timed_out_ids {
            if let Some(player) = self.remove(id) {
                removed.push(player);
            }
        }
        removed
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    #[test]
    fn test_session_registration_and_base_username_anchor() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40001".parse().unwrap();
        let id = mgr.register(addr, "[VTC] Demir".to_string(), "Demir".to_string(), 76561198888313060);

        let session = mgr.get_by_id(id).expect("Session should exist");
        assert_eq!(session.id, id);
        assert_eq!(session.name, "[VTC] Demir");
        assert_eq!(session.base_username, "Demir");
        assert_eq!(session.steam_id, 76561198888313060);

        // Update tag / name
        assert!(mgr.update_name(id, "[NEWTAG] Demir".to_string()));
        let updated = mgr.get_by_id(id).unwrap();
        assert_eq!(updated.name, "[NEWTAG] Demir");
        assert_eq!(updated.base_username, "Demir"); // base_username remains anchored
    }

    /// BUG 10 regresyonu: Aynı adresten FARKLI bir SteamID ile handshake
    /// gelirse oturum devralma denemesidir ve REDDEDİLMELİDİR. Eski
    /// davranış steam_id'yi sessizce değiştiriyordu (kimlik taklidi), yeni
    /// davranış da güncelleme yapıyordu (ikisi de hileciydi).
    #[test]
    fn steam_id_change_on_existing_address_is_rejected() {        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40002".parse().unwrap();
        let id = mgr.register(addr, "A".to_string(), "A".to_string(), 111);
        assert_ne!(id, 0, "ilk kayıt başarılı olmalı");

        // Aynı adres, farklı SteamID -> reddedilir (0 döner).
        let id2 = mgr.register(addr, "B".to_string(), "B".to_string(), 222);
        assert_eq!(id2, 0, "farklı SteamID ile handshake reddedilmeli");

        // Mevcut oturum bozulmamış olmalı.
        let s = mgr.get_by_id(id).expect("oturum korunmalı");
        assert_eq!(s.steam_id, 111, "oturumun SteamID'si değişmemeli");
        assert_eq!(s.name, "A", "oturumun adı değişmemeli");
    }

    /// BUG 9 regresyonu: Gecikme sunucu tarafında ölçülür. İstemcinin saati
    /// farklı bir epoch kullandığı için mutlak fark değil, öğrenilen taban
    /// farkı kullanılır; ölçüm yumuşatılmış (EMA) olarak güncellenir.
    #[test]
    fn server_side_ping_measurement_tracks_delay() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40003".parse().unwrap();
        let id = mgr.register(addr, "P".to_string(), "P".to_string(), 7);

        // İstemcinin steady_clock epoch değeri (ms) - sunucu saatiyle ilgisi yok.
        let client_base = 1_000_000u64;
        let server0 = mgr.server_now_ms();

        // İlk ölçüm: taban kurulur, henüz gecikme bilinmiyor.
        mgr.get_by_id_mut(id).unwrap().update_ping(server0, client_base);
        assert_eq!(mgr.get_by_id(id).unwrap().ping_ms, 0);

        // 80 ms'lik gecikmeli paketler: tahmin ~80 ms'ye yakınsar.
        for i in 0..20i64 {
            let server_now = server0 + i * 100 + 80;
            let client_ts = client_base + (i as u64) * 100;
            mgr.get_by_id_mut(id).unwrap().update_ping(server_now, client_ts);
        }
        let ping = mgr.get_by_id(id).unwrap().ping_ms;
        assert!(
            (70..=90).contains(&ping),
            "ölçülen ping ~80 ms olmalı, ölçülen: {}",
            ping
        );
    }

    // ── OTURUM TOKENI (DEFECT 1) ────────────────────────────────────────

    /// Her yeni oturum benzersiz bir 128 bitlik token alır ve token ile
    /// oturum arasında çift yönlü bir eşleme kurulur.
    #[test]
    fn session_token_is_unique_and_resolvable() {
        let mut mgr = SessionManager::new();
        let a: SocketAddr = "127.0.0.1:40010".parse().unwrap();
        let b: SocketAddr = "127.0.0.1:40011".parse().unwrap();

        let id_a = mgr.register(a, "A".to_string(), "A".to_string(), 111);
        let id_b = mgr.register(b, "B".to_string(), "B".to_string(), 222);

        let token_a = mgr.token_for_id(id_a).expect("token alınmalı");
        let token_b = mgr.token_for_id(id_b).expect("token alınmalı");

        assert_ne!(token_a, token_b, "farklı oturumlar farklı token almalı");
        assert_eq!(mgr.get_by_token(&token_a), Some(id_a));
        assert_eq!(mgr.get_by_token(&token_b), Some(id_b));

        // Bilinmeyen token eşleşmemeli.
        let mut bogus = token_a;
        bogus[0] ^= 0xFF;
        assert_eq!(mgr.get_by_token(&bogus), None);
    }

    /// Yeniden handshake'te token KORUNUR: istemci tokenını değiştirmeden
    /// bağlantısını sürdürebilmelidir.
    #[test]
    fn re_handshake_keeps_the_same_token() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40012".parse().unwrap();
        let id = mgr.register(addr, "A".to_string(), "A".to_string(), 111);
        let token_before = mgr.token_for_id(id).unwrap();

        let id2 = mgr.register(addr, "A".to_string(), "A".to_string(), 111);
        assert_eq!(id, id2);
        assert_eq!(mgr.token_for_id(id).unwrap(), token_before);
    }

    /// Oturum kaldırıldığında token eşlemesi de temizlenir (ölü token
    /// ile yeni bir oturuma erişilememeli).
    #[test]
    fn removing_a_session_invalidates_its_token() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40013".parse().unwrap();
        let id = mgr.register(addr, "A".to_string(), "A".to_string(), 111);
        let token = mgr.token_for_id(id).unwrap();

        mgr.remove(id);
        assert_eq!(mgr.get_by_token(&token), None);
    }

    /// Token rotasyonu eski tokenı geçersiz kılar.
    #[test]
    fn rotating_the_token_invalidates_the_old_one() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40014".parse().unwrap();
        let id = mgr.register(addr, "A".to_string(), "A".to_string(), 111);
        let old = mgr.token_for_id(id).unwrap();

        let new = mgr.rotate_token(id).expect("rotasyon başarılı olmalı");
        assert_ne!(old, new);
        assert_eq!(mgr.get_by_token(&old), None);
        assert_eq!(mgr.get_by_token(&new), Some(id));
    }

    /// Token karşılaştırması sabit zamanlıdır ve yalnızca birebir eşleşmede
    /// true döner.
    #[test]
    fn token_matching_is_exact() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40015".parse().unwrap();
        let id = mgr.register(addr, "A".to_string(), "A".to_string(), 111);
        let token = mgr.token_for_id(id).unwrap();
        let session = mgr.get_by_id(id).unwrap();

        assert!(session.token_matches(&token));
        let mut wrong = token;
        wrong[15] ^= 0x01;
        assert!(!session.token_matches(&wrong));
    }

    // ── GÖRÜNEN AD TAKLİT KORUMASI ─────────────────────────────────────

    /// İstemci, etiket arkasına başka bir sürücünün adını yazarak taklit
    /// edemez: etiket korunur, asıl isim doğrulanmış taban ada sabitlenir.
    #[test]
    fn display_name_cannot_impersonate_another_driver() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40016".parse().unwrap();
        // base_username "Demir" (ticket ile doğrulanmış), istemci "[YAGOME] ..." diyor.
        let id = mgr.register(addr, "[YAGOME] Demir".to_string(), "Demir".to_string(), 111);

        let name = mgr.get_by_id(id).unwrap().name.clone();
        assert!(
            !name.to_ascii_lowercase().contains("yagome"),
            "görünen ad başka bir sürücünün adını taşımamalı: {}",
            name
        );
        assert!(name.ends_with("Demir"), "asıl isim korunmalı: {}", name);
    }

    /// Dürüst istemcinin görünen adı DEĞİŞMEZ.
    #[test]
    fn honest_display_name_is_preserved() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40017".parse().unwrap();
        let id = mgr.register(addr, "[VTC] Demir".to_string(), "Demir".to_string(), 111);
        assert_eq!(mgr.get_by_id(id).unwrap().name, "[VTC] Demir");

        assert!(mgr.update_name(id, "[NEWTAG] Demir".to_string()));
        assert_eq!(mgr.get_by_id(id).unwrap().name, "[NEWTAG] Demir");
    }

    // ── GERÇEK RTT ÖLÇÜMÜ (DEFECT 3) ───────────────────────────────────

    /// İstemci PONG damgasını yankıladığında sunucu GERÇEK round-trip süresini
    /// ölçer (istemcinin saati kullanılmaz).
    #[test]
    fn pong_echo_yields_the_real_round_trip_time() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40018".parse().unwrap();
        let id = mgr.register(addr, "P".to_string(), "P".to_string(), 7);

        let now = Instant::now();
        let stamp = {
            let session = mgr.get_by_id_mut(id).unwrap();
            session.next_pong_stamp(now)
        };
        assert!(stamp != 0, "damga 0 olmamalı");

        // 120 ms sonra istemci damgayı yankılıyor.
        let rtt = mgr
            .get_by_id_mut(id)
            .unwrap()
            .observe_pong_echo(stamp, now + Duration::from_millis(120))
            .expect("yankı eşleşmeli");
        assert!((100..=200).contains(&rtt), "ölçülen RTT ~120 ms, ölçülen: {}", rtt);

        // Yanlış damga ölçüm üretmez.
        assert!(mgr
            .get_by_id_mut(id)
            .unwrap()
            .observe_pong_echo(stamp.wrapping_add(7), Instant::now())
            .is_none());
    }

    /// İstemci saatine dayalı (güvenilmeyen) tahmin ÜST SINIRLA kırpılır:
    /// hileci bir istemci kendi zaman damgasını şişirerek anti-cheat
    /// toleransını keyfî olarak genişletemez.
    #[test]
    fn untrusted_ping_estimate_is_clamped() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40019".parse().unwrap();
        let id = mgr.register(addr, "P".to_string(), "P".to_string(), 7);

        let client_base = 1_000_000u64;
        let server0 = mgr.server_now_ms();
        mgr.get_by_id_mut(id).unwrap().update_ping(server0, client_base);

        // İstemci 900 ms'lik bir gecikme varmış gibi davranıyor.
        for i in 0..20i64 {
            let server_now = server0 + i * 100 + 900;
            let client_ts = client_base + (i as u64) * 100;
            mgr.get_by_id_mut(id).unwrap().update_ping(server_now, client_ts);
        }
        let ping = mgr.get_by_id(id).unwrap().ping_ms;
        assert!(
            ping <= MAX_PING_MS,
            "güvenilmeyen ping tahmini {} ms sınırını aşmamalı (sınır: {} ms)",
            ping,
            MAX_PING_MS
        );
    }

    /// Ölçülen RTT de ÜST SINIRLA kırpılır: istemci yankıyı geç göndererek
    /// anti-cheat toleransını keyfî olarak genişletemez.
    #[test]
    fn measured_round_trip_time_is_clamped() {
        let mut mgr = SessionManager::new();
        let addr: SocketAddr = "127.0.0.1:40020".parse().unwrap();
        let id = mgr.register(addr, "P".to_string(), "P".to_string(), 7);

        let now = Instant::now();
        let stamp = mgr.get_by_id_mut(id).unwrap().next_pong_stamp(now);

        // İstemci yankıyı 4 saniye sonra gönderiyor (keyfî şişirme).
        let rtt = mgr
            .get_by_id_mut(id)
            .unwrap()
            .observe_pong_echo(stamp, now + Duration::from_secs(4))
            .expect("yankı eşleşmeli");
        assert!(
            rtt <= MAX_PING_MS,
            "ölçülen RTT {} ms sınırını aşmamalı (sınır: {} ms)",
            rtt,
            MAX_PING_MS
        );
    }
}

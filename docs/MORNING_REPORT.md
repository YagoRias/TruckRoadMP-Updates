# TruckRoadMP — Sabah Raporu (Gece Otonom Oturum)

> **Tarih:** 21–23 Kasım 2026 · **Dal:** `master` · **Oyun Sürümü Doğrulaması:** `eurotrucks2.exe` **`1.62.3.3s`** (`53.747.600` B) & `amtrucks.exe` **`1.62.2.2s`** (`53.640.592` B) — 1.63'e güncellenmemiş, tüm imza tarayıcıları her iki binary'de de `%100` tekil eşleşiyor.

---

## 0. Önce Tek Satırlık VDS Deploy Komutu (Şifre Beklemeden Hazırlandı)

Ortamda `TRMP_SFTP_PASSWORD` tanımlı olmadığı için gece VDS'e dokunulmadı; bunun yerine yeni Rust sunucu binary'leri (`x86_64-unknown-linux-musl` + `aarch64-unknown-linux-musl`) derlenip `server-deploy-vds/` içine hazır bırakıldı:

- `server-deploy-vds\truckroad-server-x64` (`890.400` bayt, statik ELF)
- `server-deploy-vds\truckroad-server-linux` (`890.400` bayt, statik ELF)
- `server-deploy-vds\truckroad-server-arm64` (`753.144` bayt, statik ELF)

**Sabah ilk iş olarak çalıştıracağın tek satırlık komut** (yeni sunucuyu yükler, uzak `.env`'ye dokunmaz, yerel `YAGOME` `auth_secret` değerini diğer hesaplara zarar vermeden VDS'e birleştirip servisi yeniden başlatır):

```powershell
$env:TRMP_SFTP_PASSWORD='BURAYA_SFTP_SIFRENI_YAZ'; python tools\deploy_remote.py --skip-env --sync-account YAGOME
```

*(Yerel `bin\truckroad.dll` (`5.591.134` B), `Desktop\TruckRoadMP\bin\truckroad.dll` ve `TruckRoadLauncher.exe` (`5.177.856` B) zaten derlenip dağıtıldı — tekrar derlemene gerek yok.)*

---

## 1. Hat Bazlı Özet & Kök Neden Kanıtları

### [HAT A — ACİL BLOKER] `INVALID_TICKET` ve `YAGOME` `INVALID_PROOF` — ✅ ÇÖZÜLDÜ (`a4ebae4`)

**Bulunan Kök Nedenler:**
1. **Çift `HandshakeRequest` yarışı (`client.log` 05:17:17 & 05:18:48 kanıtlı):** `NetClient::start()` ile `network_thread_func()` aynı milisaniyede iki ayrı `HandshakeRequest` gönderiyordu. İlki `HandshakeResponse(Ok)` alıp `UsedTickets`'a işleniyor, 1 ms sonra gelen ikincisi `TICKET_ALREADY_USED` -> `HandshakeResponse(5 / InvalidTicket)` dönüp bağlantıyı hemen düşürüyordu!
2. **`YAGOME` `INVALID_PROOF` kök nedeni:** `launcher-rust/src/vault.rs::tests::test_ensure_founder_account_dynamic` testi her `cargo test` çalıştığında **gerçek** `%APPDATA%\truckroad-launcher\truckroad_accounts_vault.dat` ve `server-deploy-vds\accounts.json` dosyalarını rastgele yeni bir `auth_secret` ile eziyordu! (Test artık tamamen geçici dizine yalıtıldı; `cargo test` artık canlı kasaya/JSON'a dokunmuyor.)
3. **Saat kayması & yenileme gecikmesi:** Sunucu ticket'ı istemcinin kaymış saatiyle imzalıyordu; reconnect sırasında istemci 60 sn'lik launcher yenilemesini bekliyordu.

**Uygulanan Düzeltmeler:**
- **İstemci (`net_client.cpp`, `session_shared.hpp`, `hook.cpp`):** Tüm `send_handshake()` çağrıları `network_thread_func()` içinde serileştirildi; `m_handshake_requested` + `m_auth_mutex` kilidi, bağlıyken geç gelen `HandshakeResponse(status != 0)` reddi, `TRMP_FLAG_REFRESH_REQUESTED = 0x08` talep bayrağı ve SteamID doğrulaması eklendi.
- **Launcher (`game.rs`, `vault.rs`, `launcher.rs`):** İstek üzerine (~2 sn içinde) veya proaktif 45 sn'de bir paylaşılan belleğe taze ticket yazımı; gerçek sunucu hata kodunun (`INVALID_PROOF` vb.) kullanıcıya gösterilmesi; `vault.rs` test izolasyonu; kurucu kaydında mevcut `auth_secret` korunması.
- **Sunucu & Protokol (`server/src/main.rs`, `shared/src/packet.rs`):** `handle_ticket_request` ±600 sn saat kayması toleransı + sunucu kendi `now` zamanıyla imzalama; `UsedTickets` yalnızca aynı `(src_addr, steam_id)` + aktif oturum için 10 sn idempotent retry izni (tüm diğer replay'ler reddedilir); `HandshakeResponse` durum 4–7 deserializasyon düzeltmesi.
- **Deploy (`tools/deploy_remote.py`):** `--sync-account <kullanici>` güvenli birleştirme bayrağı (`.bak` yedeği alarak yalnızca o hesabın `auth_secret`'ını günceller).

---

### [HAT B — ACİL BUG] `/fix` Sürülen Aracı Tamir Etmiyor — ✅ ÇÖZÜLDÜ (`5a32311`)

**Bulunan Kök Nedenler:**
1. `/fix` eski konsol yolundan çalışıyordu; retail build'de `cheat` alt tablosu boş olduğu için sessizce başarısız oluyor ama UI yine de yeşil başarı rozeti gösterip 120 sn bekleme süresini yakıyordu.
2. **Kritik Altyapı Hatası (RC5):** `LoadedModuleReader::at()` PE imajı dışındaki **heap işaretçilerini** reddediyordu — bu yüzden `world_access.hpp` oyun dünyasında bile `false` dönüyordu!

**Uygulanan Düzeltmeler (ETS2 `1.62.3.3s` & ATS `1.62.2.2s` doğrulanmış):**
- `cheat repair` alt handler'ı (`0x1405BDE50` ETS2 / `0x1405BEB90` ATS) dinamik taranıp doğrudan çağrılıyor: **sürülen her aracı (tır, otobüs, araba)** (`vehicle_u::vtable[+0x68]`), bağlı **tüm dorse zincirini** (`actor+0xC8` -> `slave_trailer +0x1B8` -> `trailer_u::vtable[+0x68]` + `cargo_damage +0x1B0`) ve **yük hasarını** (`player_car_job`) tek seferde sıfırlar (mod kilidi yoktur).
- `cheat_invoke.hpp::parse_repair_access()` + `cheat_command.cpp::IsRepairTargetReady()` ile menü/garaj çökmesini önleyen **7 noktalı canlı bellek (`VirtualQuery`) + vtable koruması**.
- `world_access.hpp::read_ptr_or_live()` ile RC5 heap-pointer hatası kalıcı olarak düzeltildi.
- `gui.cpp`: `/fix` yalnızca gerçek başarıda yeşil rozet verir ve başarısızlıkta 120 sn bekleme süresini yakmaz.

---

### [HAT C — ANA MÜHENDİSLİK §1.4] Motor-Native 3B Spawn, 60 Hz Yerleşim, Despawn & Çarpışma Güvenliği — ✅ 31/31 ÇÖZÜLDÜ & KODLANDI (`9d24b74`)

**Büyük RE Kırılması (ETS2 `1.62.3.3s` & ATS `1.62.2.2s`):**
- Önceki 22.11 notlarında "sanal / çağıranı yok" sanılan `0x1405DCCD1` ve `0x1405D6260` aslında MSVC hot/cold kod bölmesinin x64 `.pdata` **`UNW_FLAG_CHAININFO`** parçalarıydı.
- `cheat load_truck <yol> -k` oyun dünyasında `-k` bayrağını atıp oyuncunun kendi tırını değiştiriyor (sadece UI configurator ekranında `-k` geçerli); `game_actor_u::teleport` (`0x1405DCAF0`) ise oyuncu-özel sektör streaming + `Sleep(1)` yaptığı için 60 Hz uzak araçta kullanılamaz.
- **Gerçek motor-native çoklu araç yolu (`NativeActorRuntime`):** SCS'nin kendi bağımsız spawner yolu üzerinden **31/31 primitif** tekil imza taramasıyla (`count == 1`, sabit adres YOK) hem ETS2 hem ATS'te çözüldü:
  1. **Spawn:** 4 katmanlı DLC fallback'ten geçmiş `.sii` -> `/home/truckroad_staged_<id>_<truck|trailer>.sii` -> `load_unit_tree<vehicle_u>` (`0x1405CAC30`) / `<trailer_u>` (`0x1404E8950`) -> bağımsız `game_physics_vehicle` (`0x140974820`) + `game_trailer_actor` (`0x14062A330`, `slave_trailer +0x1058`) -> karesel non-blocking asenkron yükleme (`[+0xC68] >= 6`) -> `scene_add` (`0x1415B0800`).
  2. **60 Hz Yerleşim & İnterpolasyon:** `interp_math.hpp` -> **80 ms** (67–100 ms bandı) **Kübik Hermite Spline + Unit Quaternion SLERP + 250 ms Sınırlı Dead Reckoning** (yumuşak yavaşlama; >250 ms paket kaybında donma + otomatik `desync_ghost`) -> **`vtable[+0x110](&placement_t)`** (`0x140641E90` / trailer `0x140771C60`).
  3. **Fizik Güvenliği, 10 sn Ghost Mode & NCZ:** `vtable[+0x190](false)` ile HEM Bullet HEM PhysX fizikleri dondurulur (`DISABLE_SIMULATION`); `vtable[+0x1E8](layer, true)` ile **10 sn Ghost Mode** (`0` = çarpışmasız, 2B SAT sınır kutusu ayrılana kadar asla katılaşmaz!) + NCZ + >250 ms desync ghost uygulanır; ayrılınca katı katmana (`6/7` tır, `8` dorse) geçer.
  4. **Görsel Aktarım:** `[+0x2A0]` + `apply_lights` (`0x140975F80`) ile 3B far, fren, sol/sağ sinyal, dörtlü, geri vites, tepe lambası ve DRL; `[+0x150]` tekerlek dönüşü ve `[+0x6C0]` ön tekerlek direksiyon açısı.
  5. **Sızıntısız Despawn:** Oyuncu çıkınca, >520 m AOI dışına çıkınca veya sürüşten çıkınca `couple_trailer(false)` -> `scene_remove` (`0x1415B08F0`) -> `vt[+0x08]` (`uninit`) -> `unit_destroy_free` (`0x1400FF360`).
  6. **Güvenli Aktivasyon Anahtarı:** İlk kez canlı oyunda test edileceği için varsayılan güvenli **KAPALI** (`kDefaultNativeSpawnEnabled = false`; ImGui 3B yedeği devrede kalır). Oyun içinde tek satırda canlı açıp kapatabilirsin:
     - Sohbette: **`/nativespawn on`**, **`/nativespawn off`**, **`/nativespawn status`**
     - Veya ortam değişkeni / dosya: `TRMP_NATIVE_SPAWN=1` veya `%APPDATA%\truckroad-launcher\native_spawn.cfg` (`1`/`0`)

---

### [HAT D — DLC FALLBACK & DÜNYA SENKRONU] — ✅ ÇÖZÜLDÜ (`f36287b`)

1. **`g_set_time` +24 Saat Sıçrama Koruması & `g_time_zones` Kilidi:**
   - Binary kanıtı: `g_set_time` kesinlikle ileri yönlü `(target - cur + 1440) % 1440` hesaplıyor; yerel saat 1 dk bile ilerideyse `+23s59dk` sıçrayıp teslimat sürelerini yakıyordu.
   - `telemetry.cpp` `time_abs % 1440` hatası + `world_access.hpp` `[weather_ctrl + 0x3E80]` yedek saat okuması + `should_issue_forward_time_sync()` işaretli dairesel fark koruması (gece yarısı `23:58→00:03` `+5 dk` izinli, `00:02→23:59` `-3 dk` BEKLET!) eklendi.
   - `g_time_zones "0"`, `g_road_events "0.0"`, `g_detours "0.0"`, `g_bad_weather_factor` profil kapsamlı (`+0xA4 = 2`) olduğu için doğru dosya olan **`config_local.cfg`** içine taşındı (`sii_injector.cpp`, `game.rs`, `hook.cpp` 30 sn koruma döngüsü).
2. **İkili `g_bad_weather_factor` (`0.0` / `1.0`) & Yumuşak `g_set_weather <0|1> i/f`:**
   - Disassembly (`0x1404EDCE0`/`0x1404F45B0`) kesirli değerlerin yerel RNG'yi tetiklediğini, `0.0`'ın ise `g_set_weather 1`'i bir sonraki karede geri çevirdiğini kanıtladı. Artık `g_bad_weather_factor` kesinlikle `"0.0"`/`"1.0"` yazılır, ilk girişte `f`, canlı geçişlerde `[weather_ctrl+0x457C]` korumalı `i` (yumuşak geçiş) kullanılır.
3. **4 Katmanlı DLC Yedekleme Çözümleyicisi (`dlc_fallback.hpp`, `sii_sanitize.hpp`, `vehicle_appearance.hpp`, `vehicle_customization.cpp`, `standin.rs`):**
   - `get_game_root()` `bin\win_x64` hatası düzeltildi; `sii_sanitize.hpp` tek-blok kesme yerine çok bloklu `SiiNunit` (tüm aksesuar, tekerlek, kargo ve `slave_trailer` blokları) destekler hale getirildi.
   - **Katman 1 (Güvenlik kritik):** Far, stop/arka tampon, tekerlekler, şasi, kabin, boya, motor/şanzıman ASLA silinmez; gerçek `def.scs` doğrulamalı vanilya yedeğe çevrilir (tüm tekerlek akslarında çoklu ikame!).
   - **Katman 2 (Dorse):** `length`/`axles`/`body_type`/`chain_type` eşleşen standart `trailer_def.scs.*` (örn. Feldbinder -> `scs.silo`, Krone B-double reefer -> `scs.box.bdouble_2_2.reefer`) + `slave_trailer` zinciri korunur.
   - **Katman 3 (1.54+ Ayrık Cargo DLC):** Eksik kargo DLC modelleri eşleşen vanilya `def.scs` yük vekiline (20ft/40ft konteyner, ekskavatör/ağır yük, tomruk, boru, tuğla) bağlanır — hayalet çarpışma / boş dorse engellenir.
   - **Katman 4 (Kozmetik):** Eksik eklenti blokları kaldırılırken üst `accessories[]` ardışık yeniden indekslenir ve hayatta kalan eklentilerde `slot_name[]` / `slot_hookup[]` eşli olarak sıkıştırılır.
   - `standin.rs`: Yanlış blok tipleri (`accessory_paint_job_data`, `accessory_wheel_data`) düzeltildi; 12 çoklu profil + Tier 3 kargo vekili eklendi ve gerçek ETS2 `def.scs` üzerinde test edildi.
4. **Deterministik Yol Olayları & Bölgesel Hava Tasarımı:** `docs\ROAD_EVENTS_DESIGN.md` yazıldı.

---

## 2. Commit Listesi (Bu Geceki Otonom Oturum)

| Sıra | Commit | İçerik |
|---|---|---|
| 1 | `841925c` | Checkpoint: 22.11 `actor_probe.hpp`, RE araçları ve devir notları |
| 2 | `a4ebae4` | **Hat A:** `INVALID_TICKET` & `YAGOME` `INVALID_PROOF` düzeltmesi, `vault.rs` test izolasyonu, `deploy_remote.py --sync-account` |
| 3 | `5a32311` | **Hat B:** `/fix` native `cheat repair` + 7 nokta koruma + RC5 heap-pointer düzeltmesi |
| 4 | `f36287b` | **Hat D:** 4 katmanlı DLC fallback, +24s saat sıçrama koruması, ikili hava kilidi, `ROAD_EVENTS_DESIGN.md` |
| 5 | `9d24b74` | **Hat C:** §1.4 Motor-native 3B runtime (`31/31` ETS2+ATS), Hermite+SLERP+250ms DR, Ghost/NCZ, dorse zinciri, `/nativespawn` |
| 6 | *(bu commit)* | `MORNING_REPORT.md`, güncel `DEV_ handover.md` & `ETS2_ENGINE_RE_NOTES.md`, derlenmiş Linux musl VDS binary'leri |

---

## 3. Doğrulama & Test Kanıtları

| Test Paketi | Sonuç | Kapsam |
|---|---|---|
| `cargo test --workspace` | ✅ **160+ geçti, 0 hata** | `truckroad-core` (55, gerçek `def.scs` stand-in dahil), `truckroad-server` (75 + 2 canlı UDP), `truckroad-shared` (28) |
| `test_cheat_bridge` | ✅ **49/49** | Konsol dispatcher + ETS2 & ATS `cheat` düğümü |
| `test_cheat_invoke` | ✅ **64/64** | ETS2 `0x1405BDE50` & ATS `0x1405BEB90` `repair` + `RepairAccess` |
| `test_actor_probe` | ✅ **71/71** | **31/31** motor-native 3B primitif HEM `eurotrucks2.exe` (`1.62.3.3s`) HEM `amtrucks.exe` (`1.62.2.2s`) üzerinde tekil |
| `test_interp_ghost` | ✅ **25/25** | Kübik Hermite + SLERP + 250 ms sınırlı DR + 10 sn Ghost Mode + SAT ayrılma + NCZ |
| `test_interpolation_and_payload_guard` | ✅ **TÜMÜ GEÇTİ** | Paket boyutu korumaları + interpolasyon geriye uyumluluk |
| `test_vehicle_render` | ✅ **16/16** | Tır / Otobüs / Araba / Van / Dorse 3B yedek renderer |
| `test_session_auth` | ✅ **22/22** | 246 B shared-memory düzeni + `TRMP_FLAG_REFRESH_REQUESTED` |
| `test_env_sync` | ✅ **30/30** | +24s sıçrama koruması + gece yarısı geçişleri + ikili `g_bad_weather_factor` |
| `test_dlc_fallback` | ✅ **59/59** | 4 katmanlı çok bloklu tır + B-double + `slave_trailer` + 1.54 cargo + `slot_name[]`/`slot_hookup[]` |
| `test_sii_sanitize` | ✅ **23/23** | Çok bloklu SII güvenliği + `@include` reddi |
| `test_vehicle_appearance` | ✅ **155/155** | DLC aileleri, stand-in ve görünüm sınıflandırması |
| `python tools\sync_test.py` | ✅ **SENKRON TESTI BASARILI** | Yeni derlenen Windows `truckroad-server.exe` üzerinde 2 bot + 130 km/s kırpma |
| `python tools\remote_verify.py` | ✅ **UZAK SUNUCU DOGRULAMASI BASARILI** | Canlı `olivia.hidencloud.com:24699`, 60 Hz, strict token, 130 km/s kırpma |

---

## 4. Sabah 5 Dakikalık Sürüş Kontrol Listesi

1. **VDS Deploy & `YAGOME` Senkronu (30 sn):**
   ```powershell
   $env:TRMP_SFTP_PASSWORD='<sifren>'; python tools\deploy_remote.py --skip-env --sync-account YAGOME
   ```
   Ardından hızlı doğrulama:
   ```powershell
   python tools\request_ticket.py --host olivia.hidencloud.com --port 24699 --username YAGOME --steam-id 76561198888313060
   ```
   Beklenen: `TRMP-V4-ED25519-...` ticket dönmesi (`INVALID_PROOF` yok!).

2. **Launcher ile Oyuna Giriş (1 dk):**
   - `TruckRoadLauncher.exe`'yi aç, `YAGOME` ile oyna → "Kariyere Devam Et" → dünyaya gir.
   - Beklenen: `INVALID_TICKET` olmadan tek seferde bağlantı (`Handshake accepted! ... (60Hz)`), HUD'da aktif oyuncu sayısı ve `130 km/s` hız sınırı.

3. **`/fix` ve Saat/Hava Testi (1 dk):**
   - Duvara hafif sürtüp %1+ hasar al (mümkünse dorse bağlıyken) → sohbetten **`/fix`** yaz.
   - Beklenen: Tır + bağlı dorse + yük hasarı anında **%0** olur (menüdeyken basarsan çökmeden uyarı verir, bekleme süresi yanmaz).
   - Konsoldan veya `config_local.cfg`'den `g_time_zones "0"`, `g_road_events "0.0"`, `g_detours "0.0"` aktif; oyunun saati `+24 saat` sıçramaz.

4. **2. Oyuncu / Mirror Bot & Motor-Native 3B Canlı Testi (2 dk):**
   - İkinci bir PowerShell'de yanına mirror bot gönder:
     ```powershell
     $t = (python tools\request_ticket.py --host olivia.hidencloud.com --port 24699 --steam-id 76561198999999998 --username BOT_BETA | Select-String "TRMP-").ToString().Trim()
     python tools\standalone_test_bot.py --server olivia.hidencloud.com --port 24699 --steam-id 76561198999999998 --name BOT_BETA --ticket $t --mirror
     ```
   - Önce varsayılan ImGui 3B görünümünün akıcı (80 ms Hermite/SLERP) olduğunu gör.
   - Ardından oyun içi sohbette **`/nativespawn status`** yaz (`Bindings=31/31 (READY)` görmelisin), sonra gerçek 2. oyuncuyla (veya `.sii` gönderen bir istemciyle) **`/nativespawn on`** yazarak motor-native 3B aracı dene! Sorun görürsen **`/nativespawn off`** anında geri alır.

5. **Kullanıcı Tarafında Kalan Bağımsız İşler (Dokunulmadı):**
   - Discord bot token rotate + uzak `.env` güncellemesi.
   - `api.truckroadmp.com` DNS kaydı (oyun sunucusunu etkilemez).

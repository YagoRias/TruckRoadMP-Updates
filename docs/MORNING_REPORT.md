# TruckRoadMP — Sabah Raporu (Gece Otonom Oturum)

> **Tarih:** 21–23 Kasım 2026 · **Dal:** `master` · **Oyun Sürümü Doğrulaması:** `eurotrucks2.exe` **`1.62.3.3s`** (`53.747.600` B) & `amtrucks.exe` **`1.62.2.2s`** (`53.640.592` B) — 1.63'e güncellenmemiş, tüm imza tarayıcıları her iki binary'de de `%100` tekil eşleşiyor.

---

## 0. Önce Tek Satırlık VDS Deploy Komutu (Şifre Beklemeden Hazırlandı)

Ortamda `TRMP_SFTP_PASSWORD` tanımlı olmadığı için gece VDS'e dokunulmadı; bunun yerine yeni Rust sunucu binary'leri (`x86_64-unknown-linux-musl` + `aarch64-unknown-linux-musl`) derlenip `server-deploy-vds/` içine hazır bırakıldı:

- `server-deploy-vds\truckroad-server-x64` (`969.824` bayt, statik ELF)
- `server-deploy-vds\truckroad-server-linux` (`969.824` bayt, statik ELF)
- `server-deploy-vds\truckroad-server-arm64` (`815.944` bayt, statik ELF)

**Sabah ilk iş olarak çalıştıracağın tek satırlık komut** (yeni sunucuyu yükler, uzak `.env`'ye dokunmaz, yerel `YAGOME` `auth_secret` değerini diğer hesaplara zarar vermeden VDS'e birleştirip servisi yeniden başlatır):

```powershell
$env:TRMP_SFTP_PASSWORD='BURAYA_SFTP_SIFRENI_YAZ'; python tools\deploy_remote.py --skip-env --sync-account YAGOME
```

*(Yerel `bin\truckroad.dll` (`5.694.029` B), `Desktop\TruckRoadMP\bin\truckroad.dll` ve `TruckRoadLauncher.exe` (`5.177.856` B) zaten derlenip dağıtıldı — tekrar derlemene gerek yok.)*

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
| 6 | `3e4700e` | İlk sabah raporu, güncel `DEV_ handover.md` & `ETS2_ENGINE_RE_NOTES.md`, ilk Linux musl VDS binary'leri |
| 7 | `52f54e9` | **HAT 1:** `standalone_test_bot.py` `0x12` SII önayarları (`vanilla`, `krone-bdouble`, `heavy-cargo`, `bad-slots`), `--send-sii`, 30 Hz görsel döngü ve `sync_test.py` uçtan uca `0x12` relay testi |
| 8 | `e221eb3` | **HAT 3:** 3 halkalı uyarlamalı AOI (`0–150` / `150–350` / `350–500 m`), 15+ oyuncu kalabalık AI sönümlemesi, kinematik anti-cheat (teleport vs servis/garaj/feribot, ivme, NaN/Inf, atomik sayaçlar) ve `±150 km` 512 m karo tabanlı render hassasiyet düzeltmesi |
| 9 | `0a48310` | **HAT 4:** `[GHOST: 8s]` / `[NCZ]` HUD rozetleri + SAT 2B kesişim uyarısı, ikili uzamsal+telemetri NCZ (`ncz_zones.hpp` + 67 AB merkezi), `ClockDriftController` (1:19 otoyol / 1:3 şehir), 23.11 belge hizalaması ve sahipsiz kalıntı temizliği |
| 10 | `969a522` | **HAT 2:** 2B deterministik bölgesel hava (`0x16`, kesinlikle ikili `g_bad_weather_factor`), silecek senkronu (ImGui 3B + `35/35` ETS2+ATS native `[gpv+0xFE0]` dış silecek animasyonu) ve sunucu-otoriter dinamik yol olayları (`0x14`/`0x15` DOS Faz 1, 1000 m AOI, `/roadevent`, `/storm`, DX11 3B koni/bariyer/beacon/chevron) |
| 11 | *(bu commit)* | Güncel `MORNING_REPORT.md` (Ek Oturum Özeti + solo test komutları), `bin\truckroad.dll`, `Desktop\TruckRoadMP\bin\truckroad.dll`, `TruckRoadLauncher.exe` ve `server-deploy-vds/` statik Linux musl ELF'leri |

---

## 3. Doğrulama & Test Kanıtları

| Test Paketi | Sonuç | Kapsam |
|---|---|---|
| `cargo test --workspace` | ✅ **200/200 geçti, 0 hata** | `truckroad-core` (55), `truckroad-server` (94 + 2 canlı UDP), `truckroad-shared` (20 birim + 8 dispatch + 16 ticket + 5 md5) |
| `test_cheat_bridge` | ✅ **49/49** | Konsol dispatcher + ETS2 & ATS `cheat` düğümü |
| `test_cheat_invoke` | ✅ **64/64** | ETS2 `0x1405BDE50` & ATS `0x1405BEB90` `repair` + `RepairAccess` |
| `test_actor_probe` | ✅ **87/87** | **35/35** motor-native 3B + dış silecek (`[gpv+0xFE0]`) primitifi HEM `eurotrucks2.exe` (`1.62.3.3s`) HEM `amtrucks.exe` (`1.62.2.2s`) üzerinde tekil |
| `test_interp_ghost` | ✅ **25/25** | Kübik Hermite + SLERP + 250 ms sınırlı DR + 10 sn Ghost Mode + SAT ayrılma + NCZ |
| `test_interpolation_and_payload_guard` | ✅ **TÜMÜ GEÇTİ** | Paket boyutu korumaları + interpolasyon geriye uyumluluk |
| `test_vehicle_render` | ✅ **16/16** | Tır / Otobüs / Araba / Van / Dorse 3B yedek renderer |
| `test_vehicle_render_math` | ✅ **84/84** | 3B projeksiyon, silecek/ışık bayrakları ve `±150 km` (`< 0.027 mm`) 512 m karo hassasiyet regresyonu |
| `test_session_auth` | ✅ **22/22** | 246 B shared-memory düzeni + `TRMP_FLAG_REFRESH_REQUESTED` |
| `test_env_sync` | ✅ **283/283** | +24s sıçrama koruması + `ClockDriftController` (1:19 otoyol tutma / 1:3 şehir yakalama) + ikili `g_bad_weather_factor` |
| `test_dlc_fallback` | ✅ **59/59** | 4 katmanlı çok bloklu tır + B-double + `slave_trailer` + 1.54 cargo + `slot_name[]`/`slot_hookup[]` |
| `test_sii_sanitize` | ✅ **23/23** | Çok bloklu SII güvenliği + `@include` reddi |
| `test_vehicle_appearance` | ✅ **155/155** | DLC aileleri, stand-in ve görünüm sınıflandırması |
| `test_world_events` | ✅ **971/971** | `0x14`/`0x15`/`0x16` boyut & §8 sanitizasyon, 2B fırtına çekirdeği (Rust/C++ bit-eşdeğer), kesinlikle ikili hava histerezisi, 3B silecek + koni/bariyer/beacon/chevron |
| `test_ncz_ghost_ux` | ✅ **56/56** | `ncz_zones.txt` (1.161 bölge) + 67 yerleşik AB merkezi + telemetri NCZ + `[GHOST: 8s]`/`[NCZ]` + SAT 2B kesişim uyarısı |
| `python tools\sync_test.py` | ✅ **SENKRON TESTI BASARILI** | 2 bot + 130 km/s kırpma + uçtan uca `0x12` (`krone-bdouble` çekici + `slave_trailer` dorse zinciri) byte-for-byte relay + görsel/silecek senkronu |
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

---

## 5. Ek Oturum Özeti (HAT 1–4 Paralel Swarm Teslimatı)

### [HAT 1 — SOLO TEST ALTYAPISI] `standalone_test_bot.py` `0x12` DLC & Native Spawn Desteği (`52f54e9`)
- `tools\standalone_test_bot.py` içine `--preset <vanilla|krone-bdouble|heavy-cargo|bad-slots>`, `--send-sii <dosya>`, `--send-trailer-sii <dosya>`, `--no-cycle-visuals` ve etkileşimli konsol komutları (`sendsii`, `visuals`) eklendi.
- Bot `TRMS` oturum tokenını alır almaz (ve yeni oyuncu girdiğinde) çok bloklu `0x12 VehicleDefinition` çekici (`stream=0`) + dorse zinciri (`stream=1`, `slave_trailer` dahil) paketlerini gönderir; gelen `0x12` parçalarını da yeniden birleştirip loglar.
- 30 Hz sürüş döngüsünde `steer_angle`, `wheel_rotation`, `trailer_yaw`, `trailer_pos_x/y/z` ve 6 fazlı far/sol-sağ sinyal/fren/dörtlü/tepe lambası/silecek (`FLAG_WIPERS` + `LSTATE_WIPERS`) bayraklarını canlı döndürür.
- `tools\sync_test.py`: Bot A (`--preset krone-bdouble`) -> Sunucu -> Bot B üzerinden çekici (`2.113` B, 3 parça) ve B-double dorse zincirinin (`1.662` B, 2 parça, `slave_trailer=yes`) byte-for-byte eksiksiz ulaştığını otomatik doğrular.

### [HAT 2 — DÜNYA: BÖLGESEL HAVA, SİLECEK & DOS YOL OLAYLARI] (`969a522`)
- **Protokol (`0x14`–`0x16`):** `RoadEventSyncPacket` (`0x14`, `335` B), `RoadEventDespawnPacket` (`0x15`, `21` B) ve `RegionalWeatherSyncPacket` (`0x16`, `469` B, 8×`StormCellNet` `56` B `f64` merkezli) Rust ve C++ derleme zamanı boyut korumalarıyla (`static_assert`) eklendi.
- **2B Deterministik Fırtına Hücreleri (`server/src/regional_weather.rs`, `client/include/world_events.hpp`):**
  - Sunucu 8 adede kadar hareketli 2B fırtına hücresini (60 sn yumuşak doğuş/sönüm zarfı, adveksiyon hız vektörü) 0.5 Hz'de yayınlar; istemci `I(p, t)` yükseltilmiş-kosinüs çekirdeğini Rust ile bit-eşdeğer (`0.76819805`) hesaplar.
  - Hücreye giriş (`>= 0.35`) / çıkışta (`<= 0.20`) 45 sn dwell histerezisi + `[weather_ctrl + 0x457C] == 0` geçiş kilidiyle **kesinlikle ikili** `uset g_bad_weather_factor "1.0"`/`"0.0"` + `g_set_weather <1|0> i` (ilk girişte `f`) sürülür (**asla kesirli değer üretilmez**). HUD'da canlı `% Wet Grip` tutunma bilgisi gösterilir.
- **Silecek (Wiper) Senkronu (Protokol + ImGui 3B + `35/35` Motor-Native `[gpv + 0xFE0]`):**
  - `FLAG_WIPERS` (`1<<12`) ve `LSTATE_WIPERS` (`1<<9`) telemetri -> ağ -> ImGui 3B çift silecek kolu animasyonu (`add_windshield_wipers`) + HUD/isim etiketi (`[W]`/`[WIPERS]`) boyunca uçtan uca bağlandı.
  - Binary RE (`re-probe`) ile `game_physics_vehicle` üzerinde bağımsız dış silecek `model_inst_u*` (`[gpv + 0xFE0]`) ve 4 tekil (`count == 1`) fonksiyon (`gpv::set_ext_anim_phase` `0x140643650` ETS2 / `0x140644390` ATS, `get_cabin_data`, `model_inst::add_anim`, `setup_ext_anims_ref`) hem ETS2 hem ATS'te doğrulanıp `actor_probe.hpp` (`35/35`, `test_actor_probe` **87/87**) ve `native_actor_runtime.cpp` içine (`[gpv+0xC68] >= 6` ve `anim_idx < [wiper_inst+0x218]` sınır korumalı) entegre edildi.
- **Sunucu-Otoriter Dinamik Yol Olayları (DOS Faz 1 — `server/src/road_events.rs`, `client/src/world_events.cpp`):**
  - `Announced` (10 sn) -> `Active` -> `Clearing` (15 sn) -> `Expired` yaşam döngüsü, 1.000 m giriş / 1.150 m çıkış histerezisli ikincil AOI ızgarası, `/roadevent` ve `/storm` komutları eklendi.
  - İstemcide §8 paket sanitizasyonu (`[a-z0-9_]` token, 16 olay sınırı), HUD uyarı bandı, dünya haritası (M) işaretçisi ve 512 m karo-orijinli DX11 3B koni, şeritli bariyer, çakarlı tepe lambası ve yön oku (chevron) çizimi eklendi (`.sbd` yalnızca Map Editor formatı olduğu ve `journey_events` KDOP ağacına doğrudan müdahale ettiği RE notlarına işlendi).

### [HAT 3 — SUNUCU ÖLÇEKLEME, AI SÖNÜMLEME, KİNEMATİK ANTİ-CHEAT & 150 KM HASSASİYET] (`e221eb3`)
- **3 Halkalı Uyarlamalı AOI (`server/src/spatial.rs`, `server/src/main.rs`):** Protokolü değiştirmeden (`121` B `PlayerSyncPacket`) yayın frekansı mesafeye göre katmanlandı: `0–150 m` tam hız (60 Hz), `150–350 m` 15 Hz, `350–500 m` 5 Hz (`(receiver_id ^ sender_id)` faz dağıtımlı; AOI'ye ilk girişte sıfır gecikmeli anında gönderim).
- **Kalabalık Duyarlı AI Sönümleme (`server/src/world.rs`):** 500 m içinde `<15` oyuncuda %100 (16 AI), `15–19` oyuncuda %50 (8 AI), `20–24` oyuncuda %25 (4 AI), `>=25` oyuncuda `0` AI araç/koridor üretimi.
- **Kinematik Anti-Cheat (`server/src/anticheat.rs`, `server/src/zones.rs`):** `ZoneKind::Ferry` ve `ZoneKind::Garage` + meşru F7 servis/garaj/feribot/hızlı seyahat geçişlerini otoyol teleport hilesinden ayıran 5 koşullu doğrulama, alt-pencere ani hız sıçraması ve `>120°` yüksek hız vektör terslenmesi (`Violation::Acceleration`), tüm paket alanlarında NaN/Inf/harita-dışı (`Violation::InvalidData`) filtresi ve lock-free atomik `AntiCheatStats` sayaçları + yapılandırılmış sunucu logları eklendi.
- **Ağ & Render Koordinat Hassasiyeti Denetimi (`client/include/vehicle_render_math.hpp`):** Ağ paketlerinin (`PlayerSyncPacket`, `PlayerSpawnPacket`, `AiTrafficVehicleEntry`) zaten `f64` (`double`) taşıdığı doğrulandı; ancak `vehicle_render_math.hpp::pose_to_world()` içinde kamera çıkarmasından önce `float`'a daraltma nedeniyle `±150 km`'de oluşan `7,8–15,6 mm` kuantizasyon titremesi 512 m karo-orijinli `double` (`RenderModel::origin_x/y/z`) ile giderildi (`±150 km`'de maksimum 3B hata **`0,0040 mm`**, `test_vehicle_render_math` **84/84**).

### [HAT 4 — NCZ / GHOST MODE UX, SAAT KAYMASI & BELGE TEMİZLİĞİ] (`0a48310`)
- **Ghost Mode & NCZ HUD (`client/include/ncz_zones.hpp`, `client/src/gui.cpp`, `client/src/hook.cpp`):**
  - `ncz_zones.txt` (1.161 bölge) + 67 yerleşik Avrupa şehir/servis/liman yedeği + telemetri tabanlı NCZ tespiti (`paused` + `scale <= 3.5`, `ferry`/`train`/`refuel`, `parkBrake` + motor/elektrik kapalı) birleştirildi (`test_ncz_ghost_ux` **56/56**).
  - HUD'da canlı **`[GHOST: 8s]`** / **`[GHOST: OVERLAP]`** ve **`[NCZ]`** rozetleri ile SAT 2B araç kesişimi devam ederken yanıp sönen **`ARAC KESISIMI - AYRILINIZ (GHOST AKTIF)`** görsel uyarısı (hem ImGui hem Native modda) gösterilir.
- **Saat Kayması İyileştirmesi (`ClockDriftController` — `client/include/sii_injector.hpp`):**
  - Binary RE (`[g_world + 0x31BC]` her kare `world::update_local_scale` tarafından eziliyor; `.data` `3.0f`/`19.0f` sabitlerinin 15/21 çapraz referansı var) doğrultusunda `+24 saat` geri sıçrama koruması `%100` korunarak telemetri `common_f.scale` (`offset 700`) destekli uyarlamalı `ClockDriftController` eklendi (`1:19` otoyolda ileri kaçışı tutar, `1:3` şehirde `+2 dk` eşik ve 8 sn yumuşak hız sınırlamasıyla yakalar; `test_env_sync` **283/283**).
- **Belge Tutarlılığı & Temizlik:** `docs\DEV_ handover.md` içindeki eski 22.11 çelişkileri giderildi, `tools\ETS2_ENGINE_RE_NOTES.md` başına **23.11 Güncel Özet Tablosu** ve §5 RE bulguları eklendi, `tools/` altındaki 8 sahipsiz geçici dosya (`_tmp_spawn.txt`, `dis_*.txt`, `find_lockers.cpp`, `trmp_*.exe`, `debug_console_list.exe`) temizlendi.

---

### Tek Komutluk Solo Bot (`0x12` DLC & Dorse Zinciri) ve `/roadevent` Test Komutları

1. **Tek Başınayken Krone B-Double (`slave_trailer`) veya Heavy Cargo Botu Gönderme:**
   ```powershell
   # 1) Bot için ticket al (canlı VDS veya yerel 127.0.0.1):
   $t = (python tools\request_ticket.py --host olivia.hidencloud.com --port 24699 --steam-id 76561198999999998 --username BOT_BETA | Select-String "TRMP-").ToString().Trim()

   # 2) Krone B-Double (2 halkalı slave_trailer + 30 Hz direksiyon/far/sinyal/tepe lambası/silecek döngüsü) ile yanına çağır:
   python tools\standalone_test_bot.py --server olivia.hidencloud.com --port 24699 --steam-id 76561198999999998 --name BOT_BETA --ticket $t --mirror --preset krone-bdouble

   # Diğer hazır 4 katmanlı DLC fallback test profilleri:
   #   --preset vanilla        (tam vanilya Scania S + SCS perdeli dorse)
   #   --preset heavy-cargo    (8x4 çekici + 1.54+ Heavy Cargo DLC -> Katman 3 yük vekili testi)
   #   --preset bad-slots      (eksik DLC far/tekerlek/kabin + bozuk slot_name[]/slot_hookup[] -> Katman 1 & 4 testi)
   #   --send-sii <dosya.sii>  (kendi export ettiğin .sii dosyasını 0x12 üzerinden canlı gönderir)
   ```

2. **Oyun İçi Sohbetten Dinamik Yol Olayı (`/roadevent`) ve Bölgesel Fırtına (`/storm`) Testi:**
   ```text
   /roadevent spawn roadwork 600     -> 120 m önünde 10 dk TTL'li yol çalışması (DX11 3B koni/bariyer/çakar + HUD/harita uyarısı)
   /roadevent spawn accident 600     -> 120 m önünde kaza & şerit daraltma
   /roadevent spawn police 600       -> 120 m önünde polis kontrol noktası
   /roadevent list                   -> Aktif yol olaylarını, kalan TTL'yi ve koordinatları listeler
   /roadevent clear all              -> Tüm yol olaylarını temizler (0x15 RoadEventDespawn yayını)

   /storm spawn 12000 0.90 900       -> Bulunduğun konuma 12 km yarıçaplı, %90 şiddetli, 15 dk TTL'li 2B fırtına hücresi indirir
   /storm list                       -> Aktif 2B fırtına hücrelerini listeler
   /storm clear                      -> Tüm fırtına hücrelerini temizler (ikili g_bad_weather_factor "0.0" + g_set_weather 0 i)
   ```

# TruckRoadMP v0.3.13 — Sabah Raporu (UI Overhaul, CPU/RAM Optimizasyonu & DX11 Tam Ekran Lobi)

**Tarih:** 22 Kasım 2026  
**Sürüm:** `v0.3.13` (Temel: `v0.3.12` @ `42ed998`, Dal: `master`)  
**Durum:** Tüm testler 100% yeşil, masaüstü kurulum güncel, Windows & Linux musl derlemeleri hazır, GitHub Release yayınlandı.

---

## 1. Özet

`v0.3.13` sürümü ile TruckRoadMP masaüstü başlatıcısı, oyun içi DX11 arayüzü ve sunucu protokolü dört paralel hat halinde tamamen yenilendi ve uçtan uca doğrulandı:

- **HAT 1 (Sunucu & Paylaşılan Protokol — `e4b36c3`):** Mevcut tek UDP portu (`24699`) üzerinde yeni `LiveDirectoryQuery (0x17)` / `LiveDirectoryResponse (0x18)` canlı harita ve sunucu durum protokolü eklendi (ek HTTP portu açılmadı).
- **HAT 2 (Masaüstü Launcher UI & CPU/RAM Optimizasyonu — `bfbffa4`):** Eski başlatıcıdaki 9 CPU/RAM kök nedeni tespit edilip giderildi; başlatıcı özgün **koyu karbon + amber-turuncu** TruckRoadMP kimliğiyle sıfırdan tasarlandı ve boşta **%0,026** sistem CPU tüketimine indirildi.
- **HAT 3 (Oyun İçi DX11 ImGui Tam Ekran Lobi — `51ae05f`):** ETS 2 başlangıcında açılan tam ekran **Karşılama** ve **Bir Sunucu Seç** ekranları (`stb_image.h` arka plan yükleyici + Türkçe Segoe UI TTF fontlar + `%100` `UiOwnsMouse()` fare kilidi) eklendi.
- **HAT 4 (Doğrulama, Ölçüm, Paketleme & Yayın):** `227/227` Rust testi, `18/18` C++ test paketi, `tools/sync_test.py` uçtan uca senkron testi, canlı idle CPU/RAM ölçümü, Windows + Linux statik musl (`arm64` / `x64`) derlemeleri, ZIP paket doğrulamaları ve GitHub Release (`TruckRoadMP-Updates` + `TruckRoadMP`) tamamlandı.

---

## 2. HAT 1 — Tek UDP Portu (`24699`) Canlı Harita & Sunucu Durumu (`0x17` / `0x18`)

- **Protokol Sözleşmesi (`shared/src/packet.rs`):**
  - `PacketType::LiveDirectoryQuery = 0x17` (`17 bayt`, derleme zamanı boyut doğrulaması `== 17`): `[MAGIC LE (0x504D5254)][0x17][sequence: u32][timestamp_ms: u64]`.
  - `PacketType::LiveDirectoryResponse = 0x18`: 5 bayt TRMP başlığı + kompakt UTF-8 JSON (`<= 12.000 bayt` UDP üst sınırı; çok oyunculu durumda `players` dizisi geçerli JSON korunarak zarif biçimde kırpılır, `players_online` gerçek toplamı korur).
  - JSON alanları: `name`, `version ("v0.3.13")`, `players_online`, `max_players (128)`, `ai_traffic`, `speed_limit_kph (130)`, `game_time_minutes`, `weather` (`clear`/`cloudy`/`rain`/`storm`), `weather_id`, `rain`, `players[]` (`id`, `name`, `x`, `z`, `yaw`, `speed`, `ncz`) ve `events[]` (`id`, `kind`, `x`, `z`, `ttl`).
- **Güvenlik & Rate-Limit (`server/src/main.rs`, `server/src/rate_limiter.rs`):**
  - `allow_unauthenticated_packet` yalnızca tam 17 baytlık `0x17` paketini kabul eder; kısa/bozuk paketler reddedilir.
  - UDP amplifikasyon saldırılarına karşı IP başına saniyede `4` istek (`check_directory_query`) hız sınırı uygulanır.
- **Korunan Sistemler:** TOFU hesap doğrulama, Ed25519 oturum bileti, `WorldStateQuery (0x0F)`, `Ping (0x03)`, `roads.bin` gerçek yol AI trafiği, `/fix`, `/roadevent`, `/storm` ve `130 km/s` hız sınırı eksiksiz korundu.

---

## 3. HAT 2 — Modern Masaüstü Launcher & 9 CPU/RAM Kök Nedeni + Düzeltmeleri

### 3.1 Tespit Edilen 9 Kök Neden ve Kalıcı Çözümleri

| # | Kök Neden | Dosya(lar) | Uygulanan Kalıcı Düzeltme |
|---|-----------|-----------|---------------------------|
| 1 | Dakikada ~40–60 kez `tasklist.exe` alt süreci başlatılması | `launcher-rust/src/game.rs`, `launcher.rs` | Native Win32 `CreateToolhelp32Snapshot` + `Process32FirstW`/`Process32NextW` FFI (`find_any_process_with_pid`) ve `OpenProcess(SYNCHRONIZE)` / `WaitForSingleObject(0)` çekirdek tanıtıcı takibi (**sıfır alt süreç**). |
| 2 | `netstat.exe -ano` alt süreç çağrısı | `launcher-rust/src/server.rs` | `truckroad-server.exe` kontrolü doğrudan native Win32 süreç anlık görüntüsüne taşındı. |
| 3 | Varsayılan açık tam ekran 60 FPS kar parçacığı Canvas döngüsü | `src/js/seasonal.js` | Sürekli `requestAnimationFrame` kar döngüsü kaldırıldı (sıfır yüklü stub). |
| 4 | 11 adet tam yüzey `backdrop-filter: blur(8-14px)` + 3 sonsuz `@keyframes` animasyonu | `src/styles/main.css`, `components.css` | Tüm ağır blur katmanları ve sonsuz boşta animasyonlar temizlendi; `html.trmp-suspended *` animasyon/geçiş kesicisi eklendi. |
| 5 | Pencere gizliyken bile koşan sınırsız `setInterval(updateServerPings, 4000)` | `src/js/servers.js` | Sorgulama tek bir Rust `LiveDirectoryQuery` iş parçacığına taşındı ve `should_poll_live_directory(visible, minimized, game_running)` durum makinesine bağlandı. |
| 6 | Oyun açıkken (`hideForGame`) / simge durumundayken durmayan arka plan yükü | `launcher-rust/src/launcher.rs`, `src/js/app.js` | **Sıfır-Yük (Zero-Load) Modu:** `WINDOW_VISIBLE`/`WINDOW_MINIMIZED`/`GAME_SUSPENDED_MODE` bayrakları, `window.__trmp_setSuspended(true)` (tüm zamanlayıcı, rAF, WebAudio ve Canvas 2D harita durdurma) + Win32 `SetPriorityClass(BELOW_NORMAL_CLASS)`; oyun içi SharedMem `TRMP_FLAG_REFRESH_REQUESTED` yalnızca oyun çalışırken `400ms` aralıkla denetlenir. |
| 7 | 4 saniyede bir disk `load_config()` + 10 pipe taraması + gereksiz `SET_ACTIVITY` | `launcher-rust/src/discord_rpc.rs` | Discord yokken 10–30 sn geri çekilme (backoff) ve değişiklik-tabanlı güncelleme (en fazla 60 sn kalp atışı). |
| 8 | Boşta istatistik disk I/O + başlangıçta `AudioContext` oluşturma | `launcher-rust/src/launcher.rs`, `src/js/audio.js` | Boşta/gizliyken disk okuması ve WebView eval atlanır; `AudioContext` ilk tıklamada tembel başlatılır ve Zero-Load modunda askıya alınır. |
| 9 | `tao` olay döngüsü ve gizliyken çerçeve yenileme | `launcher-rust/src/launcher.rs` | Kesin `ControlFlow::Wait`; gizli/küçültülmüş durumda gereksiz `strip_window_frame` çağrıları atlanır. |

### 3.2 Canlı Idle CPU & RAM Smoke Ölçümü (`TruckRoadLauncher.exe` Release)

Ölçüm yöntemi: Taze derlenen `D:\TruckRoadMP\TruckRoadLauncher.exe` başlatıldı, açılış/splash sonrası **6 saniye** bekleme ile kararlı hale getirildi, ardından **10,005 saniye** boyunca hem `TruckRoadLauncher.exe` hem de oluşturduğu **6 adet `msedgewebview2.exe`** alt süreci birlikte ölçüldü (`6` mantıksal çekirdek):

| Süreç Grubu | Başlangıç CPU (sn) | Bitiş CPU (sn) | Delta CPU (sn) | Sistem CPU (%) | 1-Çekirdek Eşdeğeri (%) | RAM (Working Set) |
|-------------|--------------------|----------------|----------------|----------------|-------------------------|-------------------|
| `TruckRoadLauncher.exe` (Rust) | `0.1250` | `0.1406` | `0.0156` | **`0.026%`** | `0.156%` | `28.05 MB` |
| `msedgewebview2.exe` (×6 alt süreç) | `2.6094` | `2.6094` | `0.0000` | **`0.000%`** | `0.000%` | `394.77 MB` |
| **TOPLAM (Birleşik)** | **`2.7344`** | **`2.7500`** | **`0.0156`** | **`0.026%`** | **`0.156%`** | **`422.83 MB`** |

- **Sonuç:** Birleşik boşta CPU **`0.026%`** — `< %1.0` hedefinin yaklaşık 38 kat altında! WebView2 boşta **`0.000%`** CPU tüketti.
- **`hideForGame` Sıfır-Yük Doğrulaması:** `tests::test_should_poll_live_directory_state_machine` (gizli, küçültülmüş veya oyun çalışırken Rust poller'ın kesin `false` döndürdüğünü doğrular) ve `game::tests::test_native_is_process_running_zero_tasklist_spawn` (sıfır `tasklist.exe` süreci) birim testleri geçti.

### 3.3 Modern Launcher Görünümleri

- **Özgün Tasarım Sistemi:** Koyu karbon (`#0B0D11` / `#12161E` / `#1A202C`), sıcak amber-turuncu (`#F59E0B → #EA580C`), özgün TruckRoadMP SVG amblemi, varsayılan **Türkçe (`TR`)** + canlı **`TR`/`EN`** dil değiştirici, %100 çevrimdışı paketli UI (`src/` ve `launcher-gui/src/` senkron).
- **6 Görünüm:** Açılış (Splash) ekranı, Ana Çerçeve + alt *Yenilikler* bandı, 2 aşamalı Oyunlar seçicisi/vitrini (ETS 2 & ATS), Haberler, Dirty-Flag Canvas 2D Canlı Harita (`src/js/live_map.js`), Ayarlar & Destek. Tüm TOFU/Steam/Vault/Auto-Updater pencereleri eksiksiz korundu.

---

## 4. HAT 3 — Oyun İçi DX11 ImGui Tam Ekran Karşılama & Sunucu Seçim Lobisi

- **Görsel & Font Altyapısı (`client/third_party/stb_image.h`, `client/src/lobby_ui.cpp`, `client/src/gui.cpp`):**
  - Kamu malı `stb_image.h` (v2.34) ile `assets/backgrounds/` (`ets2_sunset.jpg`, `ets2_convoy_night.jpg`, `ats_highway_dusk.jpg`) DX11 `ID3D11ShaderResourceView` dokularına yüklenir; dosya bulunamazsa 3 prosedürel koyu-amber tema devreye girer.
  - 4 katmanlı Segoe UI Regular + Bold TTF fontları (`0x0020..0x017F` tam Türkçe `ğ, ş, ı, İ, ö, ü, ç` desteği).
- **Tam Ekran Ekranlar:**
  - **Karşılama Ekranı:** TruckRoadMP amblemi, sürücü selamlama, Steam hesap kartı, seçili sunucu kartı, **ETS 2'ye Geç** / **Sunucu Seç**, **Arka Planı Değiştir** (`%APPDATA%\truckroad-launcher\lobby_prefs.json` kalıcı kayıt) ve **Oyundan Çık** onay penceresi (`WM_CLOSE`).
  - **Bir Sunucu Seç Ekranı:** Canlı `0x17/0x18` sorgulu `TruckRoad Europe 1`, pasif `Konvoy & Etkinlik` kartı ve `TRMP_DEV_MODE=1` / `TRMP_LOCAL_SERVER=1` ile açılan `Yerel Test` kartı.
- **Girdi & Güvenlik Kuralları (`client/src/hook.cpp`):**
  - `UiOwnsMouse()` lobi açıkken (`!in_game`) fareyi %100 kilitler, `Dismissed` anında eksiksiz serbest bırakır.
  - Sürüş başladığında (`in_game == true`) lobi otomatik kapanır, arka plan UDP sorgusu durur (0 CPU/UDP). Ana menüde sol üst `Lobi / Sunucu Değiştir [F9]` düğmesi (`Ctrl+F9` teleport kısayolunu bozmadan) lobiyi yeniden açar.

---

## 5. HAT 4 — Tam Test Matrisi, Derlemeler ve Paket Doğrulaması

### 5.1 Test Matrisi (%100 Yeşil)

| Test Paketi | Sonuç | Detay |
|-------------|-------|-------|
| **Rust Workspace (`cargo test --workspace`)** | **227 / 227 GEÇTİ (0 hata)** | `truckroad-core`: 62, `truckroad-server`: 110, `truckroad-shared` birim: 23, `ticket_crypto`: 16, `packet_type_dispatch`: 9, `adversarial_md5`: 5, `adversarial_chat_spoof`: 2 |
| **C++ Yeni Lobi Testi (`tools/test_lobby_ui.cpp`)** | **6 / 6 paket GEÇTİ** | Durum makinesi, `UiOwnsMouse`, arka plan kalıcılığı, `0x17/0x18` JSON ayrıştırıcı, Türkçe glif kapsama, sunucu kartı tıklanabilirliği |
| **C++ Mevcut 17 Test Paketi (`tools/test_*.cpp`)** | **17 / 17 paket GEÇTİ (0 hata)** | `test_actor_probe` (97), `test_camera_probe` (88), `test_cheat_bridge` (49), `test_cheat_invoke` (64), `test_dlc_fallback` (70), `test_engine_patterns` (6/6 RVA), `test_env_sync` (283), `test_interp_ghost` (28), `test_interpolation_and_payload_guard`, `test_map_projection`, `test_native_ai` (202), `test_ncz_ghost_ux` (56), `test_session_auth` (37), `test_sii_sanitize` (23), `test_vehicle_appearance` (155), `test_vehicle_render` (16), `test_world_events` (971) |
| **Uçtan Uca Senkron (`python tools\sync_test.py`)** | **BAŞARILI** | V4 el sıkışma, zorunlu oturum tokeni, 130 km/s hız kırpma, `0x12` `krone-bdouble` byte-for-byte truck (2113 B) + B-double trailer (1662 B), ışık/silecek/direksiyon senkronu, `0x0D` Real-Road AI (`112.492` yol segmenti, `max_road_dist=3.50m`) |

### 5.2 Üretilen Release Derlemeleri ve Paketler

| Dosya | Platform / Tür | Boyut | Doğrulama / SHA256 |
|-------|----------------|-------|--------------------|
| `TruckRoadLauncher.exe` | Windows x64 (Rust Release) | `5.265.920 B` (5,02 MB) | Boşta `0.026%` CPU doğrulandı |
| `bin/truckroad.dll` (+ `dinput8.dll`) | Windows x64 (C++ DX11 Release) | `6.025.942 B` (5,75 MB) | 0 hata, 0 uyarı |
| `bin/truckroad-auth.exe` | Windows x64 (Rust Release) | `500.224 B` | `v0.3.13` doğrulandı |
| `bin/truckroad-server.exe` | Windows x64 (Rust Release) | `903.168 B` | `sync_test.py` yeşil |
| `bin/gamehelper.exe` | Windows x64 (Statik C++) | `2.947.478 B` | Bağımlılıksız statik |
| `server-deploy-vds/truckroad-server-arm64` | Linux ARM64 statik musl ELF (`0xB7`) | `883.128 B` (0,84 MB) | `E7843ECE0AE1106D48C99B687598FF5002B75B52E250B9E2804CCDF3AFBC134A` |
| `server-deploy-vds/truckroad-server-x64` (+ `truckroad-server-linux`) | Linux x86_64 statik musl ELF (`0x3E`) | `1.056.128 B` (1,01 MB) | `E71934EED23704F96752A6F28B85E3E086B657ACE3FF821C2C7FF7019DE9C8E9` |
| `TruckRoadMP-Client-v0.3.13.zip` | Tam İstemci Paketi (90 dosya) | `27.740.653 B` (26,46 MB) | `DA90A7BDBFDD699519AB9271D06B3707AE30AA9C412CD80227379B3D7A071083` |
| `TruckRoadMP-Patch-v0.3.13.zip` | Otomatik Güncelleyici Yaması (81 dosya) | `26.711.512 B` (25,47 MB) | `39DFABCAFCAFB7E4B3FA83BFEFF0938719051AF255CC2B2B0DD454C53FB3AB4F` |

- Her iki ZIP paketi ve `C:\Users\demir\Desktop\TruckRoadMP` kurulumu `tools/verify_zips.ps1` ile doğrulandı: `assets/backgrounds/{ets2_sunset,ets2_convoy_night,ats_highway_dusk}.jpg`, `src/js/live_map.js`, `src/index.html`, `src/styles/*.css`, `TruckRoadLauncher.exe`, `bin/truckroad.dll` eksiksiz mevcut; sıfır `UI_Refs` veya gizli anahtar dosyası.

### 5.3 GitHub Release Bağlantıları

- **Güncelleme Deposu (`TruckRoadMP-Updates`):** https://github.com/YagoRias/TruckRoadMP-Updates/releases/tag/v0.3.13
- **Ana Depo (`TruckRoadMP`):** https://github.com/YagoRias/TruckRoadMP/releases/tag/v0.3.13

---

## 6. VDS Sunucu Güncelleme Talimatı (İsteğe Bağlı Manuel Yükleme)

VDS güvenliği gereği bu oturumda otomatik SFTP yapılmadı. Statik Linux musl ELF dosyaları ve veri dosyaları (`ncz_zones.txt`: `81.698 B`, `roads.bin`: `1.799.884 B`) `server-deploy-vds/` altında hazırdır.

Sunucu mimarisine göre (`uname -m`: `aarch64` için `truckroad-server-arm64`, `x86_64` için `truckroad-server-x64`) VDS'ye yüklemek için:

```bash
# Örnek (x86_64 VDS için; ARM64 VDS'de truckroad-server-arm64 kullanın):
scp D:\TruckRoadMP\server-deploy-vds\truckroad-server-x64 <USER>@<VDS_HOST>:/opt/truckroad/truckroad-server.new
ssh <USER>@<VDS_HOST> "
  chmod +x /opt/truckroad/truckroad-server.new &&
  sudo systemctl stop truckroad-server &&
  mv /opt/truckroad/truckroad-server.new /opt/truckroad/truckroad-server &&
  sudo systemctl start truckroad-server &&
  sudo systemctl status truckroad-server --no-pager
"
```

> **Not:** `ncz_zones.txt` ve `roads.bin` sunucuda mevcut değilse `server-deploy-vds/ncz_zones.txt` ve `server-deploy-vds/roads.bin` dosyalarını da aynı klasöre kopyalayın. Başlattıktan sonra UDP `24699` üzerinden `0x17 LiveDirectoryQuery` yanıtı (`"version":"v0.3.13"`) hem masaüstü başlatıcıda hem oyun içi lobide otomatik görünür.

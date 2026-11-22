# TruckRoadMP v0.3.14 — Lobi Tabanlı Çoklu Sunucu Onayı, Dinamik Bilet Aracısı & Bağımsız Sunucu İzolasyonu Raporu

**Tarih:** 2026-11-22  
**Sürüm:** `v0.3.14` (baseline `v0.3.13` @ `e039348`)  
**Dal / Etiket:** `master` / `v0.3.14`

---

## 1. Özet Mimari Değişiklik (`v0.3.14`)

Launcher'ın tek bir sabit sunucuya (`olivia.hidencloud.com`) ön-bilet bağımlılığı kökten kaldırıldı. Artık hiçbir oyun sunucusu ayakta olmasa bile `TruckRoadLauncher.exe` ETS 2 / ATS'yi anında başlatır; TOFU kayıt (`TRMP-REG-V1-...`), Ed25519 bilet imzalama (`0x13 TicketRequest`) ve yasaklama (ban) kontrolü oyuncunun oyun içi tam ekran **"Bir Sunucu Seç"** lobisinde tıkladığı sunucuya özel olarak anlık yürütülür.

- **Sıfır Ek Sunucu Maliyeti:** Harici bir merkezi auth sunucusu gerekmez; her `truckroad-server` örneği kendi `--data-dir` klasöründe bağımsız `trump_server.key`, `accounts.json` ve `bans_and_roles.json` dosyalarını yönetir.
- **Sıfır Sır Sızıntısı:** `auth_secret` kesinlikle ETS 2 sürecine (`truckroad.dll`), `gamehelper.exe`'ye veya SharedMem'e yazılmaz — yalnızca `TruckRoadLauncher.exe` kasasında tutulur.

---

## 2. Tamamlanan Görev Hatları

### HAT 1 — Sunucu: Bağımsız Veri Dizini (`--data-dir`) & AI Aç/Kapa (`--no-ai`) (`bc842fc`)
- `server/src/config.rs`, `roads.rs`, `world.rs`, `zones.rs`, `main.rs`:
  - `--data-dir <klasör>` / `-d <klasör>` / `TRMP_DATA_DIR` desteği (yoksa otomatik oluşturur; `accounts.json`, `bans_and_roles.json`, `trump_server.key`, `server_status.json` bu dizinde tutulur; salt-okunur `roads.bin` ve `ncz_zones.txt` önce `data_dir`, sonra çalışma/exe dizininden yüklenir).
  - `--no-ai` / `--ai` / `TRMP_AI_TRAFFIC=0|1` kontrolü: kapalıyken `0x0D AiTrafficSync` yayını durur ve `0x0C WorldStateSync` ile `0x18 LiveDirectoryResponse` JSON'unda `"ai_traffic": false` bildirilir.
  - Banlı oyunculara `0x13 TicketRequest` (`TRMP-REG-V1` + `TRMP-REQ-V1`) üzerinde net JSON (`{"success":false,"error":"BANNED","reason":"...","remaining_secs":...,"permanent":...}`) ve `0x01 HandshakeRequest` üzerinde `HandshakeStatus::Banned` + `ServerNoticePacket` döndürülür.
  - İki bağımsız sunucu entegrasyon testi (`two_independent_servers_simultaneous_data_dir_ai_and_ban_isolation`): Server 1 (`--data-dir s1 --no-ai`) banlı oyuncuya `BANNED` ve `"ai_traffic":false`, Server 2 (`--data-dir s2`) aynı oyuncuya TOFU + Ed25519 `HandshakeAccepted` ve `"ai_traffic":true` döner.

### HAT 2 — Launcher: Sunucusuz Başlatma & Dinamik SharedMem v3 Bilet Aracısı (`081dabd`, `e2631f3`)
- `client/include/session_shared.hpp`: **556 B** `#pragma pack(push, 1)` SharedMem v3 sözleşmesi (`v2` 246 B önek + `language[8]`, `requested_host[128]`, `requested_port`, `request_seq`, `response_seq`, `ticket_status`, `status_detail[160]`) + `Local\TruckRoadMP_TicketReqEvent`.
- `launcher-rust/src/game.rs`:
  - `launch_game` ön-bilet kilidi kaldırıldı (varsayılan sunucu kapalıyken `TICKET_UNAVAILABLE` hatası olmadan ETS 2'yi başlatır; `session_ticket=""`, `ticket_status=IDLE`).
  - `WaitForSingleObject(Local\TruckRoadMP_TicketReqEvent, 400)` ile sıfır meşgul-bekleme (`<1 ms` uyanma) dinamik bilet aracısı: `request_seq != response_seq` olunca yalnızca `requested_host:requested_port` hedefine TOFU + `0x13` bilet ister; `OK / BANNED / SERVER_UNREACHABLE / AUTH_FAILED` + Türkçe/İngilizce `status_detail` yazar ve `response_seq = request_seq` olarak yayımlar.
  - 45 sn'lik bilet yenileme döngüsü her zaman en son onaylanan `requested_host:requested_port` hedefine çalışır (`active_target == None` iken sıfır arka plan ağı).
- `gamehelper/main.cpp`: 556 B SharedMem v3 için güncellendi ve `bin/gamehelper.exe` yeniden derlendi.
- `launcher-rust/src/launcher.rs`, `server.rs`, `src/`, `launcher-gui/src/`: Canlı Harita sekmesine `Europe 1`, otomatik yerel `127.0.0.1:24699` ve özel `IP:Port` desteği eklendi; `%APPDATA%\truckroad-launcher\truckroad_config.json` temiz varsayılana (`olivia.hidencloud.com:24699`) döndürüldü.

### HAT 3 — Oyun İçi Lobi: Çoklu Sunucu Seçimi, Anlık Onay, Ban İzolasyonu & Özel IP:Port (`30b31ed`)
- `client/src/hook.cpp`, `net_client.cpp`, `lobby_ui.cpp`, `client/include/lobby_ui.hpp`:
  - Başlangıçtaki otomatik kör `Handshake` kaldırıldı; oyun açılınca doğrudan tam ekran **TruckRoadMP Lobisi** açılır.
  - 4 sunucu kartı: **Server 1 — Avrupa (AI'sız / Serbest)**, **Server 2 — Trafik (`olivia.hidencloud.com:24699`, `roads.bin` AI)**, **Server 3 — Konvoy & Etkinlik**, ve hiçbir ortam değişkeni gerektirmeden `0x17` yanıtı verince otomatik çevrimiçi görünen **Yerel Test (`127.0.0.1:24699`)** + altında kalıcı **Özel Sunucu (`IP:Port`)** giriş satırı (`lobby_prefs.json`).
  - Tıklama anında non-blocking `"Sunucudan onay alınıyor..."` akışı (`request_seq++` + `TicketReqEvent`, 6 sn zaman aşımı); `OK` → `NetClient::connect` → `HandshakeAccepted` → lobi kapanır.
  - **Ban / Hata İzolasyonu:** `BANNED` veya `SERVER_UNREACHABLE` durumunda oyun kapanmaz ve lobi kilitlenmez; yalnızca o sunucu için üstte net Türkçe uyarı şeridi çıkar, oyuncu anında diğer sunuculara geçebilir.
  - `[F9]` veya üst HUD `Lobi / Sunucu Değiştir` ile mevcut oturum temiz kapanır ve yeni sunucu için taze bilet alınır.

---

## 3. Doğrulama & Test Matrisi (`v0.3.14`)

| Paket / Kontrol | Sonuç | Detay |
|---|---|---|
| `cargo test --workspace` | **231 / 231 PASS** | `truckroad-core`: 63, `truckroad-server`: 113, `truckroad-shared` birim: 23, entegrasyon: 32 |
| `tools/test_*.cpp` (C++17) | **18 / 18 PASS** | 16 mevcut paket + `test_session_auth` (**66/66** 556 B SHM v3) + `test_lobby_ui` (**8/8** Ban izolasyonu, `127.0.0.1` oto-algılama, `ParseHostPort`, `[F9]` geçiş) |
| `python tools\sync_test.py` | **PASS** | `SENKRON TESTI BASARILI` (V4 handshake, zorunlu token, 130 km/s, `0x12` `krone-bdouble` 2113B+1662B, `0x0D` `roads.bin` AI 112.492 segment) |
| `tools/verify_zips.ps1 -Version v0.3.14` | **PASS** | `TruckRoadMP-Client-v0.3.14.zip` (`26.49 MB`, 90 dosya) + `TruckRoadMP-Patch-v0.3.14.zip` (`25.50 MB`, 81 dosya); 0 `UI_Refs`, 0 gizli dosya |

---

## 4. Launcher Boşta CPU & RAM Smoke Ölçümü (`v0.3.14`)

- **Ölçüm Ortamı:** Release `TruckRoadLauncher.exe`, 6 mantıksal çekirdek, 6 sn açılış yerleşmesi sonrası **11.182 sn** boşta örnekleme (`TruckRoadLauncher.exe` + 6 adet `msedgewebview2.exe` alt süreci):
  - **Rust Launcher:** `0.1563s → 0.1719s` (`Δ 0.0156s`) | Sistem CPU **`0.023%`** | RAM **`25.17 MB`**
  - **WebView2 (×6):** `2.5625s → 2.5625s` (`Δ 0.0000s`) | Sistem CPU **`0.000%`** | RAM **`387.50 MB`**
  - **Toplam:** Sistem CPU **`0.023%`** (tek çekirdek `0.140%`, `<1%` hedefi geçti) | Toplam RAM **`412.67 MB`**
- **`hideForGame` Sıfır-Yük Doğrulaması:** `tests::test_should_poll_live_directory_state_machine` + `game::tests::test_native_is_process_running_zero_tasklist_spawn` + `WaitForSingleObject(TicketReqEvent, 400)` yeşil.

---

## 5. Derlenen İkililer & Linux Statik musl ELF (VDS Hazır)

- **Windows Release (`D:\TruckRoadMP` & `C:\Users\demir\Desktop\TruckRoadMP`):**
  - `TruckRoadLauncher.exe`: `5,269,504 B`
  - `bin/truckroad.dll` & `bin/dinput8.dll`: `6,059,810 B`
  - `bin/gamehelper.exe`: `2,947,655 B`
  - `bin/truckroad-server.exe`: `912,384 B`
  - `bin/truckroad-auth.exe`: `500,224 B` (`TruckRoadMP Rust Security Core v0.3.14`)
- **Linux Statik musl ELF (`server-deploy-vds/`):**
  - `truckroad-server-arm64`: `888,296 B` (`e_machine=0xB7`, SHA256 `317E67F131346E0C5C5F5083BE2B6C04787EBBE7A8CB240E7FE244217A275522`)
  - `truckroad-server-x64` (`truckroad-server-linux`): `1,065,472 B` (`e_machine=0x3E`, SHA256 `AF575F53BFCF54FCA51E29A72E4AE89D70A1367105A204907A3123C511040F98`)
  - `ncz_zones.txt` (`81,698 B`) ve `roads.bin` (`1,799,884 B`) doğrulandı.

---

## 6. Tek Makinede Çoklu Bağımsız Sunucu Açma Örnekleri (`--data-dir` & `--no-ai`)

Aynı `truckroad-server` ikilisiyle birbirinden tamamen izole ban listeleri, ayrı Ed25519 anahtarları ve farklı AI trafik kurallarıyla iki sunucuyu aynı anda başlatabilirsiniz:

### Windows (PowerShell — `D:\TruckRoadMP\bin` içinden)
```powershell
# Server 1 — Avrupa (AI Kapalı / Serbest, ayrı ban & hesap klasörü: s1, UDP 24699)
.\truckroad-server.exe --no-ai --data-dir s1 --bind 0.0.0.0:24699 --name "TruckRoad Avrupa 1 (Serbest)"

# Server 2 — Trafik (roads.bin AI Açık, ayrı ban & hesap klasörü: s2, UDP 24700)
.\truckroad-server.exe --data-dir s2 --bind 0.0.0.0:24700 --name "TruckRoad Trafik 2 (AI)"
```

### Linux VDS (Statik musl ELF — `arm64` veya `x64`)
```bash
# Server 1 — AI Kapalı (s1)
./truckroad-server-arm64 --no-ai --data-dir ./s1 --bind 0.0.0.0:24699 --name "TruckRoad Avrupa 1 (Serbest)"

# Server 2 — AI Açık (s2)
./truckroad-server-arm64 --data-dir ./s2 --bind 0.0.0.0:24700 --name "TruckRoad Trafik 2 (AI)"
```
*(Oyun içi lobide **Yerel Test (`127.0.0.1:24699`)** kartı otomatik görünür; `24700` portundaki ikinci sunucuya alttaki **Özel Sunucu** kutusuna `127.0.0.1:24700` yazıp tek tıkla bağlanabilirsiniz.)*

---

## 7. Yayın Bağlantıları (`v0.3.14`)

- https://github.com/YagoRias/TruckRoadMP-Updates/releases/tag/v0.3.14
- https://github.com/YagoRias/TruckRoadMP/releases/tag/v0.3.14

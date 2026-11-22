# TruckRoadMP v0.3.14 — Lobby-Driven Auth, Dynamic Ticket Broker & Multi-Server Isolation Progress

**Repo:** `D:\TruckRoadMP` (branch `master`, baseline `v0.3.13` @ `e039348`)  
**Hedef:** Launcher'ın tek sunucu (HidenCloud) ön onay kilidini kaldırmak; TOFU kayıt, Ed25519 bilet ve ban onayını oyun içi tam ekran "Bir Sunucu Seç" lobisine taşıyarak sıfır ek sunucu maliyetiyle her sunucunun kendi ban listesini ve AI kuralını bağımsız yönetmesini sağlamak (`v0.3.14`).

## Görev Hatları Durumu

- [DONE] **HAT 1 — Sunucu: Bağımsız Veri Dizini (`--data-dir`) & AI Aç/Kapa (`--no-ai`)** (`server/src`) — *Commit `bc842fc`, 113/113 `truckroad-server` testi yeşil*
  - `--data-dir <klasör>` / `TRMP_DATA_DIR` izolasyonu (`accounts.json`, `bans_and_roles.json`, `trump_server.key`, `server_status.json` + otomatik dizin oluşturma; salt-okunur `roads.bin`/`ncz_zones.txt` akıllı fallback)
  - `--no-ai` / `TRMP_AI_TRAFFIC=0|1` kontrolü + `0x0C WorldStateSync` ve `0x18 LiveDirectoryResponse` JSON'unda doğru `"ai_traffic": false|true`
  - Banlı oyuncu için `0x13 TicketRequest` (`TRMP-REG-V1` + `TRMP-REQ-V1`) üzerinde net JSON (`{"success":false,"error":"BANNED","reason":"...","remaining_secs":...,"permanent":...}`) ve `0x01 HandshakeRequest` üzerinde `HandshakeStatus::Banned` + `ServerNoticePacket`
  - 2 bağımsız sunucu entegrasyon testi (`two_independent_servers_simultaneous_data_dir_ai_and_ban_isolation`: 4/4 paralel koşum yeşil)

- [DONE] **HAT 2 — Launcher: Ön Bilet Kilidini Kaldır & Dinamik SharedMem v3 Bilet Aracısı** (`launcher-rust/`, `gamehelper/`, `src/`, `launcher-gui/src/`) — *Commit `e2631f3`, 63/63 `truckroad-core` testi yeşil, `bin/gamehelper.exe` derlendi*
  - Sunucusuz oyun başlatma: hiçbir sunucu ayakta olmasa bile `TICKET_UNAVAILABLE` vermeden ETS 2 + oyun içi lobiyi doğrudan başlatır (`ticket` boş, `ticket_status = IDLE`)
  - SharedMem v3 (`556 B`, `Local\TruckRoadMP_Session_SharedMem`) + Win32 named event (`Local\TruckRoadMP_TicketReqEvent`) ile dinamik hedefli (`requested_host:requested_port`) TOFU + `0x13` bilet aracısı (`auth_secret` kesinlikle sadece Launcher kasasında kalır)
  - 45 sn'lik bilet yenileme döngüsü en son başarılı `requested_host:requested_port` hedefine göre çalışır; `hideForGame` Sıfır-Yük modu & `<0.5%` CPU korunur
  - `gamehelper/main.cpp` 556 B SharedMem v3 ile yeniden derlendi (`bin/gamehelper.exe`); `%APPDATA%\truckroad-launcher\truckroad_config.json` temiz varsayılana (`olivia.hidencloud.com:24699`) döndürüldü; Canlı Harita yerel `127.0.0.1:24699` + özel sunucu desteği kazandı
  - Rust birim + dinamik `Sunucu A (BANNED) -> Sunucu B (OK) -> Sunucu C (UNREACHABLE)` bilet geçiş entegrasyon testleri yeşil (63/63)

- [DONE] **HAT 3 — Oyun İçi Lobi: Çoklu Sunucu Seçimi, Anlık Onay, Ban İzolasyonu & Özel IP:Port** (`client/`, `tools/test_lobby_ui.cpp`, `tools/test_session_auth.cpp`) — *Commit `30b31ed`, `truckroad.dll` temiz derlendi, 8/8 lobi + 66/66 session_auth testi yeşil*
  - Otomatik kör `Handshake` kaldırıldı; ETS 2 açılınca doğrudan tam ekran **TruckRoadMP Lobisi** açılır
  - Sunucu kartları: Server 1 Avrupa (AI'sız/Serbest), Server 2 Trafik (`olivia.hidencloud.com:24699`, `roads.bin` AI), Server 3 Konvoy & Etkinlik, otomatik algılanan Yerel Test (`127.0.0.1:24699`, env gerektirmez) + Özel Sunucu (`IP:Port`) satırı (`lobby_prefs.json` kalıcı)
  - Tıklama anında SharedMem v3 `request_seq++` + `Local\TruckRoadMP_TicketReqEvent` → `OK` ise `NetClient` bağlantısı → `HandshakeAccepted` ile lobi kapanır
  - `BANNED` veya `SERVER_UNREACHABLE` durumunda oyun kapanmaz / lobi kilitlenmez; yalnızca o sunucu için üstte net Türkçe uyarı şeridi çıkar ve diğer sunucular anında seçilebilir
  - `[F9]` / üst HUD `Lobi / Sunucu Değiştir` ile temiz oturum kapatma + yeni sunucuya taze bilet akışı

- [DONE] **HAT 4 — Doğrulama, CPU Ölçümü, Paketleme & `v0.3.14` Yayını**
  - `cargo test --workspace` (**231/231**), tüm C++ test paketleri (**18/18**; `test_lobby_ui` **8/8**, `test_session_auth` **66/66**) ve `python tools\sync_test.py` (**PASS**) %100 yeşil
  - Release `TruckRoadLauncher.exe` boşta CPU smoke ölçümü: **`0.023%` sistem CPU** (`0.140%` tek çekirdek; WebView2 ×6 alt süreç `0.000%`), RAM `412.67 MB` (`<1%` hedefi geçti)
  - `v0.3.14` sürüm damgaları, Windows + Linux musl (`arm64` 888 KB, `x64` 1.06 MB) derlemeleri, yerel + `Desktop\TruckRoadMP` kurulum güncellemesi
  - `TruckRoadMP-Client-v0.3.14.zip` (`26.49 MB`, 90 dosya) + `TruckRoadMP-Patch-v0.3.14.zip` (`25.50 MB`, 81 dosya) (`verify_zips.ps1` PASS), tag `v0.3.14`, GitHub Release (`YagoRias/TruckRoadMP-Updates` & `YagoRias/TruckRoadMP`)

## Ortak Sözleşmeler

### 1. SharedMem v3 (`client/include/session_shared.hpp` — `556 B`, `#pragma pack(push, 1)`)
- **Named Mapping:** `Local\TruckRoadMP_Session_SharedMem`
- **Named Event:** `Local\TruckRoadMP_TicketReqEvent`
- `0..246`: v2 uyumlu önek (`magic=0x54524D50`, `version=3`, `steam_id`, `username[32]`, `session_ticket[128]`, `server_host[64]`, `server_port`, `flags`)
- `246..254`: `language[8]` (`"tr"` / `"en"`)
- `254..382`: `requested_host[128]`
- `382..384`: `requested_port` (`u16 LE`)
- `384..388`: `request_seq` (`u32 LE`)
- `388..392`: `response_seq` (`u32 LE`)
- `392..396`: `ticket_status` (`u32 LE`: `0=IDLE`, `1=PENDING`, `2=OK`, `3=SERVER_UNREACHABLE`, `4=AUTH_FAILED`, `5=BANNED`)
- `396..556`: `status_detail[160]` (UTF-8 kısa hata veya ban sebebi/kalan süresi)

### 2. Sunucu `0x13 TicketRequest` Ban Yanıt JSON Sözleşmesi
```json
{"success":false,"error":"BANNED","reason":"<sebep>","remaining_secs":3600,"permanent":false}
```
(`permanent: true` iken `remaining_secs: 0`.)

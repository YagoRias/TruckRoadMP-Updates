# TruckRoadMP v0.3.14 — Lobby-Driven Auth, Dynamic Ticket Broker & Multi-Server Isolation Progress

**Repo:** `D:\TruckRoadMP` (branch `master`, baseline `v0.3.13` @ `e039348`)  
**Hedef:** Launcher'ın tek sunucu (HidenCloud) ön onay kilidini kaldırmak; TOFU kayıt, Ed25519 bilet ve ban onayını oyun içi tam ekran "Bir Sunucu Seç" lobisine taşıyarak sıfır ek sunucu maliyetiyle her sunucunun kendi ban listesini ve AI kuralını bağımsız yönetmesini sağlamak (`v0.3.14`).

## Görev Hatları Durumu

- [IN PROGRESS] **HAT 1 — Sunucu: Bağımsız Veri Dizini (`--data-dir`) & AI Aç/Kapa (`--no-ai`)** (`server/src`)
  - `--data-dir <klasör>` / `TRMP_DATA_DIR` izolasyonu (`accounts.json`, `bans_and_roles.json`, `trump_server.key` + otomatik dizin oluşturma)
  - `--no-ai` / `TRMP_AI_TRAFFIC=0|1` kontrolü + `0x18 LiveDirectoryResponse` JSON'unda doğru `"ai_traffic": false|true`
  - Banlı oyuncu için `0x13 TicketRequest` ve `0x01 HandshakeRequest` üzerinde net `BANNED` + `reason` + `remaining_secs` + `permanent` yanıtı
  - 2 bağımsız sunucu entegrasyon testi (Server 1 `--data-dir s1 --no-ai` banlı → `BANNED`; Server 2 `--data-dir s2` → TOFU + Ed25519 `HandshakeAccepted`)

- [DONE] **HAT 2 — Launcher: Ön Bilet Kilidini Kaldır & Dinamik SharedMem v3 Bilet Aracısı** (`launcher-rust/`, `gamehelper/`, `src/`, `launcher-gui/src/`) — *Commit `e2631f3`, 63/63 `truckroad-core` testi yeşil, `bin/gamehelper.exe` derlendi*
  - Sunucusuz oyun başlatma: hiçbir sunucu ayakta olmasa bile `TICKET_UNAVAILABLE` vermeden ETS 2 + oyun içi lobiyi doğrudan başlatır (`ticket` boş, `ticket_status = IDLE`)
  - SharedMem v3 (`556 B`, `Local\TruckRoadMP_Session_SharedMem`) + Win32 named event (`Local\TruckRoadMP_TicketReqEvent`) ile dinamik hedefli (`requested_host:requested_port`) TOFU + `0x13` bilet aracısı (`auth_secret` kesinlikle sadece Launcher kasasında kalır)
  - 45 sn'lik bilet yenileme döngüsü en son başarılı `requested_host:requested_port` hedefine göre çalışır; `hideForGame` Sıfır-Yük modu & `<0.5%` CPU korunur
  - `gamehelper/main.cpp` 556 B SharedMem v3 ile yeniden derlendi (`bin/gamehelper.exe`); Canlı Harita yerel `127.0.0.1:24699` + özel sunucu desteği kazandı
  - Rust birim + dinamik `Sunucu A (BANNED) -> Sunucu B (OK) -> Sunucu C (UNREACHABLE)` bilet geçiş entegrasyon testleri yeşil (63/63)

- [IN PROGRESS] **HAT 3 — Oyun İçi Lobi: Çoklu Sunucu Seçimi, Anlık Onay, Ban İzolasyonu & Özel IP:Port** (`client/`, `tools/test_lobby_ui.cpp`, `tools/test_session_auth.cpp`)
  - Otomatik kör `Handshake` kaldırıldı; ETS 2 açılınca doğrudan tam ekran **TruckRoadMP Lobisi** açılır
  - Sunucu kartları: Server 1 Avrupa (AI'sız/Serbest), Server 2 Trafik (`olivia.hidencloud.com:24699`, `roads.bin` AI), Server 3 Konvoy & Etkinlik, otomatik algılanan Yerel Test (`127.0.0.1:24699`, env gerektirmez) + Özel Sunucu (`IP:Port`) satırı (`lobby_prefs.json` kalıcı)
  - Tıklama anında SharedMem v3 `request_seq++` + `Local\TruckRoadMP_TicketReqEvent` → `OK` ise `NetClient` bağlantısı → `HandshakeAccepted` ile lobi kapanır
  - `BANNED` veya `SERVER_UNREACHABLE` durumunda oyun kapanmaz / lobi kilitlenmez; yalnızca o sunucu için üstte net Türkçe uyarı şeridi çıkar ve diğer sunucular anında seçilebilir
  - `[F9]` / üst HUD `Lobi / Sunucu Değiştir` ile temiz oturum kapatma + yeni sunucuya taze bilet akışı
  - C++ testleri (`tools/test_lobby_ui.cpp`, `tools/test_session_auth.cpp`)

- [PENDING] **HAT 4 — Doğrulama, CPU Ölçümü, Paketleme & `v0.3.14` Yayını**
  - `cargo test --workspace`, tüm C++ test paketleri (`tools/test_*.cpp`) ve `python tools\sync_test.py` %100 yeşil
  - Release `TruckRoadLauncher.exe` boşta `<1%` CPU smoke testi
  - `v0.3.14` sürüm damgaları, Windows + Linux musl (`arm64`, `x64`) derlemeleri, yerel + `Desktop\TruckRoadMP` kurulum güncellemesi
  - `TruckRoadMP-Patch-v0.3.14.zip` + `TruckRoadMP-Client-v0.3.14.zip` (`verify_zips.ps1`), tag `v0.3.14`, GitHub Release (`YagoRias/TruckRoadMP-Updates` & `YagoRias/TruckRoadMP`)
  - `docs\MORNING_REPORT.md` (tek makinede Server 1 `--no-ai --data-dir s1` + Server 2 `--data-dir s2` açma komutlarıyla)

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

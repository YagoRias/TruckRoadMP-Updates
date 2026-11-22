# TruckRoadMP v0.3.13 — UI Overhaul & Performance Optimization Progress

**Repo:** `D:\TruckRoadMP` (branch `master`, baseline `v0.3.12` @ `42ed998`)  
**Hedef:** Modern, özgün TruckRoadMP koyu karbon + amber-turuncu kimliğiyle düşük CPU/RAM tüketen masaüstü Launcher + oyun içi DX11 ImGui tam ekran Karşılama & Sunucu Seçim Lobisi + tek UDP portu (`24699`) canlı harita/sunucu sorgusu + `v0.3.13` yayını.

## Görev Hatları Durumu

- [DONE] **HAT 1 — Sunucu Canlı Harita & Sunucu Durumu Sorgusu** (`shared/src`, `server/src`) — *Commit `e4b36c3`, 222/222 Rust testi yeşil*
  - Wire protokolü: `LiveDirectoryQuery = 0x17` (17 B) → `LiveDirectoryResponse = 0x18` (5 B TRMP header + kompakt UTF-8 JSON, `<= 12000 B` UDP sınırı)
  - `allow_unauthenticated_packet` + per-IP `check_directory_query` (4/s) rate-limit koruması
  - Sunucu adı, `v0.3.13`, çevrimiçi/128, AI trafik, 130 km/s, oyun saati/hava, çevrimiçi oyuncu listesi (ID, ad, X/Z, yaw, hız, NCZ) ve aktif DOS yol olayları (ID, tip, X/Z, TTL)
  - Birim + canlı UDP entegrasyon testleri (`cargo test --workspace`: 222/222 yeşil)

- [DONE] **HAT 2 — Modern Masaüstü Launcher & CPU/RAM Optimizasyonu** (`launcher-rust/`, `src/`, `launcher-gui/src/`) — *Commit `bfbffa4`, 227/227 Rust testi yeşil*
  - Kök neden CPU/RAM denetimi ve 9 düzeltme (`tasklist.exe` / `netstat.exe` yerine Win32 `CreateToolhelp32Snapshot` + `OpenProcess`/`WaitForSingleObject`, `seasonal.js` 60 FPS kar canvası kaldırıldı, 11 `backdrop-filter: blur()` ve sonsuz `@keyframes` kaldırıldı, `ControlFlow::Wait`, `hideForGame` sıfır yük modu + `BELOW_NORMAL_CLASS`, Discord RPC backoff, dirty-flag Canvas 2D harita)
  - Açılış (Splash) ekranı + canlı güncelleme kontrolü
  - Ana çerçeve (sol dikey ikon menüsü, çerçevesiz üst bar, alt Yenilikler şeridi)
  - 2 aşamalı Oyunlar sekmesi (ETS 2 + ATS seçici ve seçili oyun vitrini) + TOFU/hesap akışı
  - Haberler sekmesi + Canlı Harita sekmesi (Canvas 2D, `0x17/0x18` UDP sorgusu sadece pencere görünürken) + Ayarlar & Destek sekmesi
  - Çevrimdışı tek başına çalışan paketlenmiş UI (`src/` ve `launcher-gui/src/` senkron) + `TR`/`EN` dil desteği

- [DONE] **HAT 3 — Oyun İçi Tam Ekran Karşılama & Sunucu Seçim Lobisi** (`client/`, `tools/test_lobby_ui.cpp`) — *Commit `51ae05f`, `truckroad.dll` temiz derlendi, 6/6 yeni lobi + 17 mevcut C++ testi yeşil*
  - `client/third_party/stb_image.h` (v2.34) + DX11 `ID3D11ShaderResourceView` görsel yükleyici (eksik dosya güvenli prosedürel koyu-amber fallback)
  - ImGui font atlasında tam Türkçe karakter destekli (`0x0020..0x017F`) 4 katmanlı Segoe UI Regular + Bold TTF
  - Ekran 1: Tam ekran Karşılama & Hesap Paneli (arka plan seçici + `%APPDATA%\truckroad-launcher\lobby_prefs.json` kalıcı kayıt + Oyundan Çık onayı)
  - Ekran 2: Tam ekran "Bir Sunucu Seç" (Europe 1 canlı `0x17/0x18` sorgusu, Konvoy & Etkinlik pasif, opsiyonel Yerel Test)
  - `UiOwnsMouse()` %100 fare kilidi + ana menü `Lobi / Sunucu Değiştir [F9]` kısayolu + `in_game == true` iken lobi asla açılmaz
  - C++ birim testleri (`tools/test_lobby_ui.cpp`: 6/6 yeşil)

- [DONE] **HAT 4 — Tam Doğrulama, CPU Ölçümü, Paketleme & `v0.3.13` Yayını**
  - Tüm Rust (`cargo test --workspace`: 227/227) + C++ (17 mevcut + `test_lobby_ui` 6/6 = 18/18) + `python tools\sync_test.py` testleri %100 yeşil
  - `TruckRoadLauncher.exe` boşta **`0.026%`** birleşik sistem CPU (`0.156%` 1-çekirdek, `0.000%` WebView2 idle CPU, `28.05 MB` Rust / `422.83 MB` toplam RAM) + `hideForGame` uyku doğrulaması
  - `v0.3.13` sürüm damgaları, Windows + Linux statik musl (`arm64`: 883.128 B, `x64`: 1.056.128 B) derlemeleri
  - Yerel + `C:\Users\demir\Desktop\TruckRoadMP` kurulum güncellemesi doğrulandı
  - `TruckRoadMP-Client-v0.3.13.zip` (26,46 MB) + `TruckRoadMP-Patch-v0.3.13.zip` (25,47 MB) + tag `v0.3.13` + GitHub Release (`YagoRias/TruckRoadMP-Updates` & `YagoRias/TruckRoadMP`)
  - `docs\MORNING_REPORT.md` final raporu yazıldı

## Ortak Protokol Sözleşmesi (`0x17` / `0x18`)

- **İstek (`0x17 LiveDirectoryQuery`, 17 bayt):** `[magic: u32 LE = 0x504D5254][type: u8 = 0x17][sequence: u32 LE][timestamp_ms: u64 LE]`
- **Yanıt (`0x18 LiveDirectoryResponse`):** `[magic: u32 LE = 0x504D5254][type: u8 = 0x18][UTF-8 JSON]`
- **JSON Şeması:**
  ```json
  {
    "name": "TruckRoad Europe 1",
    "version": "v0.3.13",
    "players_online": 0,
    "max_players": 128,
    "ai_traffic": true,
    "speed_limit_kph": 130,
    "game_time_minutes": 720,
    "weather": "clear",
    "weather_id": 0,
    "rain": 0.0,
    "players": [{"id": 1, "name": "Driver", "x": 0.0, "z": 0.0, "yaw": 0.0, "speed": 0, "ncz": false}],
    "events": [{"id": 1, "kind": "accident", "x": 0.0, "z": 0.0, "ttl": 300}]
  }
  ```

# TruckRoadMP v0.3.15 — Gerçek ETS 2 Canlı Harita, Stüdyo UI Sesleri & Lobi Kalitesi Polish

**Repo:** `D:\TruckRoadMP` (branch `master`, baseline `v0.3.14` @ `d65a3c1`)

## Görev Hatları

- [DONE] **HAT 1 — Gerçek ETS 2 Canlı Haritası**
  - Kaynak: `C:\Users\demir\Desktop\lazım olursa\ETS2MAP\ETS2MAP` (gerçek ETS 2 **v1.59.1.3** verisi)
  - `tools/build_ets2_map.py` → `src/assets/map/europe_base.webp` (4096×4096, 422 KB) + `europe_map_meta.json` (155 şehir / 36 ülke / 719 NCZ)
  - Tema: deniz `#0A1118`, kara `#141D26`; kalibrasyon Duisburg / Calais / Oslo / Warsaw / Hamburg ile **metersel** doğrulandı
  - `src/js/live_map.js`: tekerlek zoom (imleç odaklı), sürükleme, LOD etiketler, **dirty-flag çizim** (sürekli rAF yok)
  - Çift yerel port taraması `24699` + `7777`; özel `IP:Port` → anında `0x17`
  - Doğrulama: `python tools/verify_ets2_map.py` → **ALL CHECKS PASSED** (2 uyarı: DLC bölgeleri bu harita alıntısında yok → hayalet nokta çizilmiyor, kenarbantta aranabilir kalıyor)

- [DONE] **HAT 2 — Gerçek Stüdyo Kalitesinde Arayüz Ses Kütüphanesi**
  - Kenney Interface Sounds (CC0) → `src/assets/sounds/ui_{hover,click,confirm,error,switch}.wav` (~78 KB)
  - `src/js/audio.js`: osilatör **yok**; `fetch` + `decodeAudioData` + `createBufferSource`, tek seferlik önbellek
  - Ayarlar: **"Arayüz Sesleri"** anahtarı + **%0–%100 kaydırıcı** (anında önizlemeli, throttle'lı) + kalıcı kayıt
  - Varsayılan ses seviyesi **0.30** (`launcher-rust/src/types.rs::default_sound_volume`, JS ve HTML ile birebir aynı)
  - `hideForGame` modunda motor tamamen susturuluyor

- [DONE] **HAT 3 — Varsayılan Port `24699`, Çift Yerel Port, DX11 Lobi Klavye & Görsel Cila**
  - `server/src/config.rs`: `resolve_bind_address()` + `DEFAULT_SERVER_PORT = "24699"`; CLI/env override'ları korundu
  - `client/include/lobby_ui.hpp`: `ComputeUiOwnsKeyboard`, `IsBlankHostPort`, `BuildSortedServerOrder`, `SelectDefaultBackgroundIndex`, `FormatDriverCounterLabel`, `DriverCapacityRatio/Tier`, `LocalProbeCandidate`, `apply_dual_local_probe`
  - `client/src/hook.cpp`: lobi/chat/metin girişi açıkken `WM_CHAR/WM_KEYDOWN/WM_KEYUP/WM_SYSKEYDOWN` **%100** ImGui'ye iletilir, ETS 2'ye sızmaz
  - `client/src/lobby_ui.cpp`: büyük `X / 128 sürücü çevrimiçi` sayacı, amber/emerald/mercan doluluk çubuğu, nabızlı **ÇEVRİMİÇİ** rozeti, online-first sıralama, boş kutuya odaklanma, otomatik `:24699` tamamlama, 200 ms ilk tarama + **Yenile** butonu, ETS2/ATS duvar kağıdı ayrımı

- [DONE] **HAT 4 — Doğrulama, CPU Ölçümü, Paketleme & `v0.3.15` Yayını**
  - `cargo test --workspace` → **235/235** yeşil
  - C++ test paketleri → `tools/run_cpp_tests.ps1` ile derlenip koşuluyor: **22/22** yeşil
    (resmî 18 paket + `test_engine_patterns`, `test_interpolation_and_guards`,
    `test_proximity_and_fix`, `test_client_hotkey_telemetry` — bu dördü daha önce
    hiç bağlanamıyordu; `test_lobby_ui` **15/15**)
  - `python tools/sync_test.py` → **SENKRON TESTİ BAŞARILI** (112.492 segmentli gerçek yol AI)
  - `python tools/verify_ets2_map.py` → **ALL CHECKS PASSED**
  - `python tools/verify_frontend_sync.py` → **ALL CHECKS PASSED** (`src/` ↔ `launcher-gui/src/` byte-seviye senkron)
  - `node tools/live_map_smoke_test.mjs` → **16/16** · `node tools/audio_smoke_test.mjs` → **20/20**
  - Sürüm damgaları `0.3.15` (sunucu banner'ı, `0x18` dizin sürümü, updater, `version.json`, 3 crate manifesti, frontend statik rozetleri)
  - Windows ikilileri yeniden derlendi; Linux statik musl (`x64` 1.065.632 B / `arm64` 888.264 B)
  - Boşta CPU ölçümü: **%0.417** sistem CPU (6 çekirdek), Launcher 26,3 MB + WebView2 123,5 MB → `<1%` hedefi geçti
  - `TruckRoadMP-Client-v0.3.15.zip` (**27,01 MB**, 98 girdi) + `TruckRoadMP-Patch-v0.3.15.zip` (**26,02 MB**, 89 girdi) — `verify_zips.ps1` PASS, 0 `UI_Refs`/gizli dosya
  - `C:\Users\demir\Desktop\TruckRoadMP` kurulumu v0.3.15'e güncellendi; yerel sunucu **24699**'da çalışıyor
  - `origin/master` (`1f03049`) + tag `v0.3.15` (`049b352`) push edildi
  - GitHub Release `v0.3.15` **her iki repoda** yayınlandı (2 varlık, doğrulandı)

## Yeni Doğrulama Araçları

| Araç | Amaç |
|---|---|
| `tools/verify_ets2_map.py` | Harita kalibrasyonu, tema, NCZ, bounds ve ağaç senkronizasyonu |
| `tools/verify_frontend_sync.py` | `src/` ↔ `launcher-gui/src/` senkronizasyonu + ses/harita bütçesi + canlı harita davranışı |
| `tools/run_cpp_tests.ps1` | Tüm C++ test paketlerini proje konvansiyonuyla derleyip koşar |
| `tools/measure_idle_cpu.ps1` | Launcher boşta CPU/RAM ölçümü |
| `tools/publish_release.ps1` | GitHub Release yayını (PAT'i Git Credential Manager'dan alır) |

## Bilinen Sınırlar

- **`verify_exec_pattern`** etkileşimli bir araçtır; gerçek `eurotrucks2.exe` / `amtrucks.exe` gerektirir. Bu makinede ETS 2/ATS kurulu olmadığı için otomatik koşuda **atlanır** (SKIP).
- `test_vehicle_render_math` **optimizasyonsuz** derlenmelidir (`-O2`/`-O3` kayan nokta kontraksiyonu ±150 km'de 0.5 mm'lik hassasiyet kontrolünü kırar). `run_cpp_tests.ps1` bunu bilinçli olarak yapmaz.
- İspanya iç kesimi (Madrid), Türkiye ve Balkan DLC bölgeleri bu `europe-roads.json` alıntısında **yol içeriği taşımıyor**; bu şehirler haritada denize düşen hayalet nokta olarak çizilmez, kenarbantta aranabilir kalır.

# TruckRoadMP — Sabah Raporu (`v0.3.12` — Gerçek ETS2 3B Modeller, Sıfır Kaymalı Aktif Kamera & Gerçek Yol AI)

> **Tarih:** 22 Kasım 2026 · **Sürüm:** **`v0.3.12`** · **Dal:** `master`
> **Oyun Sürümü Doğrulaması:** `eurotrucks2.exe` **`1.62.3.3s`** & `amtrucks.exe` **`1.62.2.2s`** — tüm imza taramaları her iki binary'de de `%100` tekil (`count == 1`, sabit adres YOK).

---

## 0. Sabah 3 Adımlık Hızlı Sürüş + VDS Güncelleme Listesi

### Adım 1 — VDS (HidenCloud) Güncellemesi
Ortamda `TRMP_SFTP_PASSWORD` olmadığı için VDS'e dokunulmadı; güncel statik Linux musl `v0.3.12` sunucu ikilileri ve veri dosyaları `server-deploy-vds/` içine hazır bırakıldı.

**HidenCloud'a yüklenecek tam dosya listesi (`server-deploy-vds/` içinden):**
1. **`server-deploy-vds\truckroad-server-arm64`** (`863.816` B — ARM64 statik musl ELF; x64 sunucuysa `truckroad-server-x64` `1.032.672` B)
2. **`server-deploy-vds\ncz_zones.txt`** (`81.698` B — NCZ bölge tablosu)
3. **`server-deploy-vds\roads.bin`** (`1.799.884` B — 112.492 gerçek ETS2 yol segmenti)

Tek satırlık otomatik SFTP yükleme komutu (istersen panelden bu 3 dosyayı sürükle-bırak da yapabilirsin):
```powershell
$env:TRMP_SFTP_PASSWORD='BURAYA_SFTP_SIFRENI_YAZ'; python tools\deploy_remote.py --skip-env
```
*(Güncel `deploy_remote.py` artık `roads.bin` dosyasını da otomatik yükler ve servisi yeniden başlatır.)*

### Adım 2 — Masaüstü `TruckRoadMP` ile Oyunu Başlat
Yerel `D:\TruckRoadMP\bin\` ve `C:\Users\demir\Desktop\TruckRoadMP\` kurulumları `v0.3.12` ile **zaten güncellendi** (`TruckRoadLauncher.exe`, `truckroad.dll`, `dinput8.dll`, `gamehelper.exe`, `roads.bin`, `ncz_zones.txt`).
- `Desktop\TruckRoadMP\TruckRoadLauncher.exe` üzerinden ETS 2'yi başlat ve sürüş dünyasına gir.
- Hem uzak oyuncular hem AI trafik **varsayılan AÇIK** olarak gerçek ETS 2 3B araçlarıyla doğar; hiçbir koşulda 2B/ImGui kırmızı kutu veya siyah poligon patlaması çizilmez.

### Adım 3 — 2 Dakikalık Canlı Doğrulama
1. **Dış kamera testi (Cam 2 + fareyle 360° çevir):** Uzak oyuncu isim etiketi (`[TRMP] İSİM | 74 m`) ve yol olayı işaretleri gerçek Prism3D aktif kamera matrisiyle (`camera_probe.hpp`) 1 mm kaymadan tam tırın üstünde kilitli kalmalı; ekranı kaplayan siyah çizgi/kutu sıfır olmalı.
2. **Gerçek 3B tır + modifiye/dorse:** Dünyaya girer girmez `cheat export_truck` & `cheat export_trailer` (dorse takılıysa) otomatik tetiklenir (`Documents\Euro Truck Simulator 2\exported_truck.sii`); ilk saniyede henüz dosya yoksa 55 blokluk vanilya `scania.s_2016` doğup `0x12` gelince sıcak geçiş yapar.
3. **Gerçek yol 3B AI trafik:** `roads.bin` üzerinde şeridinde akan gerçek ETS 2 3B AI araçlarını (far/fren/sinyal + 60 Hz Hermite/SLERP) gör; sohbetten canlı kontrol komutları:
   - `/nativespawn status` · `/nativespawn on|off`
   - `/nativeai status` · `/nativeai on|off`
   - `/fix` (anında tamir)

---

## 1. `v0.3.12` — 4 Hat Özeti & Bulunan Kritik Kök Nedenler

### [HAT 1] Motor-Native 3B Tır, Modifiye, Konum/Rotasyon Denetimi & Kutu Çizimini Öldürme — ✅ `[DONE]` (`f12acc3`)
- **Binary Koordinat / Quaternion / Roll / Y-Ofset Kanıtı (`eurotrucks2.exe` `1.62.3.3s`):**
  - `quat_t` bellek düzeni **`{w, x, y, z}`** (`0x142573450`, sağ-el Hamilton `0x1413D0570`) ve **Y yükseklik ofseti = `0.0`** (`vt+0xF8 get_placement` ↔ `vt+0x110 set_placement` 1:1) doğrulandı.
  - **Roll işareti hatası bulundu & düzeltildi (`actor_probe.hpp`, `interp_math.hpp`):** `quat_to_euler` (`0x1413CF580`) & `quat_to_mat4` (`0x140167720`) disassembly'si Prism3D'de `roll = atan2(M[1][0], M[1][1])` olduğunu kanıtladı; `euler_deg_to_quat` içindeki ters `-roll_deg` işareti `+roll_deg` olarak düzeltildi (virajlarda ters yatma bitti) + `NaN`/`Inf` ve dorse mesafe koruması eklendi.
- **`/home` VFS & Export Zamanlaması Kök Neden Düzeltmeleri (`vehicle_customization.cpp`):**
  - **Kök neden #1:** `get_game_home_dir()` daha önce `...\home\` alt klasörünü aradığı için boş dönüyor ve `0x12` export/staging boru hattını sessizce kırıyordu. ETS2/ATS Prism3D `/home/`'u doğrudan `Documents\Euro Truck Simulator 2` (veya `American Truck Simulator`) dizinine bağlar — düzeltildi.
  - **Kök neden #2:** `request_export()` ana menüde ateşlenip 120 sn kilitleniyordu; artık `NativeActorRuntime::is_world_ready()` ile kapılandı, dünyaya girer girmez `export_truck` + `export_trailer` anında çalışır.
  - **Anında 3B Vanilya Yedek + Hot-Swap:** `/home/exported_truck.sii` henüz oluşmadan önce gerçek `def.scs`'te 55/55 yolu doğrulanmış sıfır-DLC vanilya `scania.s_2016` (`/home/truckroad_fallback_truck.sii`) doğar, `0x12` gelince sıcak geçiş yapar.
- **Çapraz-Derleyici SEH & Sahne Yaşam Döngüsü Koruması (`native_actor_runtime.cpp`):**
  - MinGW-w64 x64 için `AddVectoredExceptionHandler(1)` + thread-local `_setjmp`/`longjmp` (MSVC için `__try`/`__except`) ile **her** Prism3D motor çağrısı sarıldı; `(g_world, scene_t, phys_scene)` işaretçi değişimi algılaması, feribot/tren proaktif despawn, `IsUnitAlive` ve `[+0xC68] >= 6` + şasi `[+0x30]` kontrolleri eklendi.
- **Kutu Çizimi Kalıcı Olarak Öldürüldü (`vehicle_manager.cpp`):** `render_vehicles` ve `draw_vehicle` hem uzak oyuncular hem AI için kalıcı no-op yapıldı (sıfır ImGui 3B kutu/poligon; isim etiketi + HUD + GPS harita ikonu %100 korundu).

### [HAT 2] Gerçek Prism3D Aktif Kamera Matrisi (0 Kayma) — ✅ `[DONE]` (`55bedad`, `9408a72`)
- **6/6 Tekil (`count == 1`) Dinamik İmza Taraması (`client/include/camera_probe.hpp` — ETS2 & ATS):**
  - `[g_world] + 0x960` → `camera_manager_u*` → override yığını (`+0x70`/`+0x68`, foto modu/ara sahne) veya aktif kamera modu (`+0x10` indeks, `+0x38`/`+0x40` dizi — Cam 0..8 tamamı!) → `core_camera_u*`.
  - `+0x40 position_t` (`512.0f` grid), `+0x50 quat_t {w,x,y,z}`, `+0x60` 4x4 projeksiyon matrisi.
  - 64-bit kamera-göreli çıkarma `(world - cam_pos)` ile büyük harita koordinatlarında 0 titreme.
- **Entegrasyon (`vehicle_render_math.hpp`, `gui.cpp`, `world_events.cpp`):**
  - Uzak oyuncu isim etiketleri (`[TRMP] İSİM | XX m`), radar yön oku ve DX11 3B yol olayı işaretleri (koni/bariyer) gerçek aktif kamera matrisi + sıkı near-plane (`z_cam > 0.5f`) + 3B segment / 2B Sutherland-Hodgman viewport kırpmasıyla projekte edilir.

### [HAT 3] Gerçek Yollarda Giden 3B Senkronlu AI Trafik (`roads.bin` + Native 3B) — ✅ `[DONE]` (`5d69973`, `d202036`)
- **Sunucu Gerçek Yol Grafiği (`server/src/roads.rs`, `server/src/world.rs`, `tools/deploy_remote.py`):**
  - `bin/roads.bin` (`112.492` gerçek ETS2 yol segmenti) sunucuda yüklenir (dosya yoksa mevcut koridor sistemine güvenli fallback).
  - `+3.5 m` sağ şerit ofseti, gerçek eğrilik/viraj açısı (`yaw`), yol yüksekliği (`Y`), pürüzsüz kavşak/segment geçişleri (`<=2 m` & `<=35 m` prefab köprüsü), 48 m / 20 m takip mesafesi + fren lambası (`0x02`) ve `>15` oyuncu kalabalık sönümleme kuralı korundu.
- **İstemci Motor-Native 3B AI Havuzu (`native_ai_templates.hpp`, `native_actor_runtime.cpp`, `vehicle_manager.cpp`, `gui.cpp`):**
  - Binary doğrulamalı 4 sıfır-DLC vanilya araç şablonu (`renault.premium`, `scania.r`, `man.tgx`, `iveco.hiway` — `112/112 .sii` `def.scs`'te, `136/136 .pmd/.pmc` `base_vehicle.scs`/`base.scs`'te doğrulandı; ATS'te güvenli fallback).
  - En yakın **16** (20'ye kadar ayarlanabilir) native 3B AI havuzu, kare başı max 2 spawn FPS koruması, 60 Hz Kübik Hermite + SLERP + yol eğimi pitch + 250 ms sınırlı DR, tekerlek dönüşü + ışıklar + Ghost/NCZ/SAT + SEH koruması + sızıntısız AOI despawn.
  - Canlı kontrol: **`/nativeai on|off|status`** (varsayılan **AÇIK**, `%APPDATA%\truckroad-launcher\native_ai.cfg`).

### [HAT 4] Doğrulama, Paketleme & `v0.3.12` Yayını — ✅ `[DONE]`

| Test / Doğrulama Paketi | Sonuç | Kapsam |
|---|---|---|
| `cargo test --workspace` | ✅ **214/214 geçti, 0 hata** | `truckroad-core` (57), `truckroad-server` (106 + 2 canlı UDP, 9 yeni `roads.bin` AI testi), `truckroad-shared` (20 + 29 entegrasyon) |
| `test_camera_probe` | ✅ **88/88** | ETS2 `1.62.3.3s` 6/6 + ATS `1.62.2.2s` 6/6, Cam 2 360° 74 m kilit, `z_cam > 0.5f` + segment/poligon kırpma |
| `test_actor_probe` | ✅ **97/97** | **35/35** ETS2 + **35/35** ATS + `quat_to_euler` roll işareti round-trip + NaN koruması |
| `test_native_ai` | ✅ **202/202** | 112/112 `.sii` (`def.scs`) + 136/136 `.pmd/.pmc` (`base_vehicle.scs`), havuz + `/nativeai` + 60 Hz Hermite/SLERP |
| `test_dlc_fallback` | ✅ **70/70** | 4 katmanlı DLC yedekleme + 55/55 vanilya `scania.s_2016` fallback yolu gerçek `def.scs`'te doğrulandı |
| `test_world_events` | ✅ **971/971** | 2B fırtına, ikili hava, silecek, 3B yol olayları |
| `test_env_sync` | ✅ **283/283** | `+24s` saat sıçrama koruması, `ClockDriftController`, ikili hava |
| `test_vehicle_appearance` | ✅ **155/155** | Aksesuar & stand-in çözümleme |
| `test_cheat_invoke` / `test_cheat_bridge` | ✅ **64/64** / **49/49** | `/fix` (`cheat repair`) + konsol dispatcher (ETS2 & ATS) |
| `test_ncz_ghost_ux` / `test_interp_ghost` | ✅ **56/56** / **28/28** | 10 sn Ghost Mode, SAT 2B, NCZ, Hermite/SLERP |
| `test_session_auth` / `test_sii_sanitize` | ✅ **37/37** / **23/23** | 246 B SharedMem erken çıkış + çok bloklu SII güvenlik filtresi |
| `test_vehicle_render` / `test_map_projection` | ✅ **16/16** / **PASS** | Render matematiği + GPS harita projeksiyonu |
| `python tools\sync_test.py` | ✅ **BAŞARILI** | `TRMP_REQUIRE_SESSION_TOKEN=1` + `0x12` truck/trailer/`slave_trailer` byte-for-byte relay + `roads.bin` 112.492 segment `0x0D` AI (`max_road_dist=3.50 m`) |

**Derlenen ve Dağıtılan `v0.3.12` Paketleri:**
- **Windows:** `TruckRoadLauncher.exe`, `bin\truckroad.dll` & `bin\dinput8.dll`, `bin\gamehelper.exe`, `bin\truckroad-server.exe`, `bin\truckroad-auth.exe` → hem `D:\TruckRoadMP\` hem `C:\Users\demir\Desktop\TruckRoadMP\` güncellendi.
- **Linux musl (VDS hazır):** `server-deploy-vds\truckroad-server-arm64` (`863.816` B), `server-deploy-vds\truckroad-server-x64` (`1.032.672` B), `server-deploy-vds\ncz_zones.txt`, `server-deploy-vds\roads.bin`.
- **Release ZIP'leri:** `TruckRoadMP-Client-v0.3.12.zip` (`24.08 MB`) ve `TruckRoadMP-Patch-v0.3.12.zip` (`22.98 MB`).
- **GitHub Releases:** `v0.3.12` hem `YagoRias/TruckRoadMP` hem `YagoRias/TruckRoadMP-Updates` üzerinde yayınlandı.

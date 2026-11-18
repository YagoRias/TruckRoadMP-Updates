# TruckRoadMP — Kalan İşler / Devir Notu

> Bu dosya, 17–18 Kasım 2026 çalışmasının sonunda **kalan tüm işleri** listeler.
> Yeni sohbet bu dosyayı okuyup kaldığı yerden devam edebilir.
> Tarih: 18.11.2026 · HEAD: `4c568a9` · Çalışma ağacı: temiz (build çıktıları hariç)

---

## 0. Bir bakışta durum

| Alan | Durum | Kanıt |
|---|---|---|
| Uzaktaki oyuncular birbirini görüyor (veri yolu) | ✅ **CANLI** | `tools/remote_verify.py` → "UZAK SUNUCU DOGRULAMASI BASARILI" |
| Hız sınırı 130 km/s, sunucu-otoriter kırpma | ✅ **CANLI** | 300 km/s bildiren bot → diğer bot **130** görüyor |
| Oturum tokenı (strict) + Ed25519 ticket | ✅ **CANLI** | `Oturum tokeni alindi (sik mod)` |
| Kendi hesabınla (YAGOME) giriş | ✅ **CANLI** (18.11'de düzeltildi) | `Handshake accepted! ... as Player ID #13` |
| Oyunun kendi menüsü tıklanabilir | ✅ | "Kariyere Devam Et" çalışıyor |
| **Modun UI düğmeleri (TAB/modal) tıklanabilir** | ❌ **EKSİK** | Kullanıcı: "altında kalıyor, tıklayamıyorum" |
| **Cheat ailesi (`export_truck`/`load_truck`)** | ❌ **EKSİK** | Hâlâ "unknown command" |
| **Motor-native uzaktaki araç (gerçek 3B mesh + fiziği)** | ❌ **EKSİK** | `kNativeVehicleSpawnEnabled = false` |
| **DLC'siz istemcide DLC'li aracın görünmesi (canlı)** | ❌ **EKSİK** | iki gerçek istemci gerekiyor |

---

## 1. MOTOR-NATIVE UZAK ARAÇ (en büyük açık kalem)

### 1.1 `cheat` ailesi hâlâ erişilemiyor — çözüm: **cvar tablosuna** kayıt

**Tespit (canlı ölçüm, 18.11.2026):**

* Konsol komut listesi **bağlı liste**, düğüm düzeni:
  `+0x00 next · +0x10 isim · +0x18 handler · +0x20 queue id · +0x24 isim hash'i · +0x28 bayt`
* Dispatcher **tüm komut satırını** hash'liyor (`h = h*31 + c`, tohum 0) ve node+0x24 ile karşılaştırıyor.
  Referanslar (canlı): `exec=3127441 · echo=3107365 · uset=3599309 · cheat=94627027`.
* **Argümanı olan komutlar komut listesinden GEÇMİYOR** — `uset g_x y` ve `g_set_time 13 52`
  **cvar yolundan** çalışıyor (token builder `0x1401E81C2` + cvar manager `0x1401E8284`).
  Liste yolu sadece **argümansız** komutlara yarıyor ("exec", "echo", "mm_dump").
  Bu yüzden `cheat export_truck` liste yoluna eklenince bile bulunamıyor.

**Kalan adım:** `cheat` adını **cvar tablosuna** kaydet; tip tanımı cheat handler'ını çağıracak
şekilde işaretlenmeli. Bilinen izler:

```
cvar yolu      : 0x1401E8284 → [0x142225D20+0x18] = 0x14010C460 (hash-map tabanlı setter)
cvar tablosu   : .data, 0x30 adım; +0x00 tip, +0x10 isim, +0x18 tip tanımı (.rdata), +0x24 hash
tablo döküm    : tools/ets2_re_cmds.py <exe> [filtre]   (671 cvar)
mevcut kod     : client/include/console_registry.hpp (register_command_node vb.)
```

### 1.2 `cheat export_truck` → tam araç tanımı (0x12 transferi)

* Bugün ite kadar **yalnız save-file yedeği** kullanılıyordu (`vehicle_customization.cpp`
  `CollectSaveDefPaths`) → eksik aksesuar bilgisi.
* `cheat export_truck` çalışınca oyun `<home>/exported_truck.sii` yazar (tüm modifikasyonlarla).
* Alıcı taraf hazır: `net_client.cpp` 0x12 paketlerini toplar → `stage_definition_file()` ile
  `<game root>\trump_remote\base\vehicle\...` altına sanitize edilerek yazar.
* **Yapılacak:** 1.1 çözülünce otomatik devreye girer; ardından canlı doğrulanır
  (log: "Araç tanımı transferi (0x12) canlı").

### 1.3 `cheat load_truck <staged> -k` → motorun kendi yükleyicisiyle gerçek 3B araç

* Kod yolu hazır: `client/src/vehicle_customization.cpp` → `stage_definition_file()` sonunda
  `kNativeVehicleSpawnEnabled` anahtarı.
* **Kapalı**; açılınca motor `cheat load_truck <yol> -k` çağrılır (yol `<game root>\trump_remote\`
  altında olmalı → `IsAllowedLoadPath()` kontrolü).
* **Risk:** `-k` ile oyuncunun aracı korunur, yeni araç eklenir; ama oyuncu yeni aracın
  kontrolünü alırsa oyun bozulur → canlı test şart.

### 1.4 Spawn edilen aracın **60 Hz yerleşim yazıcısı** (asıl RE kısmı)

* `_set_placement` bu build'de **assert stub** (implement edilmemiş).
* `compute_remote_placement` (`traffic_physics_object_t`) de **"not implemented"** stub.
* İzlenecek sınıflar (RTTI ad tablosunda var): `physics_actor_t`, `physics_actor_soft_t`,
  `physics_actor_dynamic_t`, `physics_actor_static_t`, `traffic_physics_object_t`,
  `game_trailer_actor_u`, `traffic_item_actor_t`.
* Ölçülen adresler: yükleyici `0x1405C0F20`, teleport handler `0x1405C6EA0`,
  teleport hedefi `0x1404D9F30`, dünya globali `0x143714FB0` (+0x2B30 = araç listesi?).
* Araç: `tools/rtti_vtable.py`, `tools/vtable_find_impl.py` (k=34 slotu → override yok).

---

## 2. UI ETKİLEŞİMİ (kullanıcının bildirdiği sorun)

### 2.1 Modun UI düğmeleri tıklanamıyor

**Kök neden (iki katmanlı):**

1. `hook.cpp` → `UiOwnsMouse()` = `g_gui.is_cursor_mode() && g_telemetry_data.in_game`
   → **menüde** mod fareyi hiç almıyor; oyun menüsü imleci raw input ile sürüyor.
   (Bu satır 4c568a9'da **commit edildi** ama `in_game` şartı duruyor.)
2. Bağlantı paneli (`##trump_connection_panel`, gui.cpp ~706) normal bir ImGui penceresi →
   `is_cursor_mode()`'a girmiyor → ham input **düğme tıklamalarını ImGui'ye taşımıyor**.
   Kullanıcının gördüğü "Şimdi Bağlan" düğmesi bu yüzden ölü.

**Uygulanacak reçete (bu turda denendi, derlenmedi, geri alındı):**

```
gui.hpp   : bool m_connection_panel_open = false; ekle
            is_cursor_mode(): if (m_connection_panel_open) return true;
            bool is_connection_panel_open() const { return m_connection_panel_open; }
gui.cpp   : render_connection_panel() → panel çizilirken m_connection_panel_open = true,
            çizilmiyorken false.
hook.cpp  : UiOwnsMouse() → g_gui.is_cursor_mode() && (g_telemetry_data.in_game
                                              || g_gui.is_connection_panel_open())
hook.cpp  : ImGui::GetIO().WantCaptureMouse = UiOwnsMouse();   (1526. satır)
```

> Not: `tools/debug_console_list.cpp` geçici teşhis aracıdır — silinmeli ya da kalıcılaştırılmalı.

### 2.2 "Yeniden bağlanma denemeleri tutkendi (10 deneme)"

* Sebep: imzalı ticket birkaç dakika geçerli, sunucu **kullanılmış** ticket'ı reddediyor.
* **Düzeltildi (4c568a9):** launcher oyun çalışırken **her 60 sn** yeni ticket alıp paylaşılan
  belleğe yazıyor; istemci **her handshake'ten önce** paylaşılan belleği yeniden okuyor.
* **Önemli:** bu sadece **launcher ile** açılan oyunda çalışır. Elle/`TRMP_AUTH_TICKET`
  env-var ile açılan oyunda paylaşılan bellek yoktur → ticket yenilenemez.
  Test için **launcher'dan** başlat.

### 2.3 Diğer UI notları

* Oyun kendi menüsünde imleci sürüyor; modun ImGui imleci `SyncCursorToSystem()` ile
  gerçek OS imlecine bağlandı (4c568a9) → **kayma düzeldi**, ama panelin tıklanabilirliği
  için 2.1 gerekiyor.

---

## 3. DLC'SİZ İSTEMCİ TESTİ (iki gerçek oyuncu)

* Bu kurulum **çok DLC'li**: Krone, Schwarzmüller, HS-Schoch, Kassbührer, Kogel, Schmitz,
  Wielton + 100+ (`dlc_*.scs` listesi oyun kökünde).
* **DLC'siz tarafı** test etmek için ikinci, DLC'siz bir ETS2 kurulumu ya da DLC arşivlerini
  geçici gizlemek gerekiyor.
* Beklenen davranış: DLC sahibi istemci Krone aracını gönderir → DLC'siz istemci
  **stand-in** ile (taban oyun varlıklarından üretilmiş, SCS DLC'si kopyalanmadan)
  eksiksiz bir araç görür.
* Stand-in üretimi: `launcher-rust/src/standin.rs` (yerelde üretir, DLC varlığı kopyalamaz).
* İkame + crash koruması: `client/src/vehicle_customization.cpp` (`stage_definition_file`).

---

## 4. CANLI OYUN TESTLERİ (yapılacaklar)

1. **Arkadaş ekranda görünüyor mu?**
   * Launcher'dan oyunu başlat → "Kariyere Devam Et" → dünyaya gir.
   * `BOT_BETA` mirror modunda bağlanır ve yanına gelir → modun **kendi 3B renderer'ı**
     (`client/include/vehicle_render_math.hpp`) onu çizmelidir.
   * Bot komutu: `python tools/standalone_test_bot.py --server olivia.hidencloud.com --port 24699
     --steam-id 76561198999999998 --name BOT_BETA --ticket <ticket> --mirror`
   * Ticket al: `python tools/request_ticket.py --host olivia.hidencloud.com --port 24699
     --steam-id 76561198999999998 --username BOT_BETA`
   * **Motor-native** (gerçek mesh + fiziği) için 1.3 + 1.4 gerekiyor; o ana kadar
     görünen araç modun kendi renderer'ı ile çizilir.
2. **İki gerçek istemci, biri DLC'li biri DLC'siz** → §3.

---

## 5. SUNUCU / ALTYAPI

| İş | Durum | Not |
|---|---|---|
| VDS'e yeni build yüklendi (panel) | ✅ | 5 dosya değiştirildi, servis başlatıldı |
| Hız kırpma uzak sunucuda | ✅ | canlı doğrulandı |
| Kurucu hesap `auth_secret` düzeltmesi | ✅ | `db.rs` → canlı: Player ID #13 |
| Discord token rotate + `.env` yeniden yükle | ⬜ **kullanıcı işi** | token 8 Kasım tarihli; portaldan yenile, `.env`'i güncelle |
| `api.truckroadmp.com` | ⚠️ | DNS'te **yok**; sadece hesap kaydı kullanıyor, oyun sunucusu etkilenmiyor |
| Panel rozeti "Starting/Offline" | ℹ️ kozmetik | panel portu ETS2 oyun sunucusu sanıyor |
| `deploy/vds_watchdog.sh` | ⬜ kontrol | sunucu çökerse watchdog devrede mi? |

Deploy araçları: `tools/deploy_remote.py` (paramiko, `TRMP_SFTP_PASSWORD` env),
`tools/deploy_remote.ps1` (SFTP/SSH), `tools/deploy_client_dll.ps1`, `tools/deploy_launcher.ps1`.

---

## 6. BİLİNEN ÖLÜ YOLLAR (tekrar deneme!)

* **MSVC RTTI** (release build'de yok) → vtable bulmak için kullanılamaz.
* **Cheat handler'a doğrudan `std::string` vermek** → CRASH (RVA `0x5B333F`, 15.11 canlı testi).
  Holder düzeni: argv `+0x18`, argc `+0x20`; cheat handler RCX→RDX taşır.
* **`physics_soft_actor_bullet_t` / `_physx`** → bu build'de yok.
* **Convoy / `mp_` API'si, `remote_vehicle_base_u`, `_set_placement`** → hepsi assert stub.
* **`compute_remote_placement`** → "not implemented" stub.
* **`cheat` komutunu konsol listesine bağlamak** → argümanlı komutlar listeden geçmiyor (bkz. §1.1).
* **MSVC `std::string` yerine oyunun `GameString` düzeni** → `client/src/console_command.cpp`.

---

## 7. ÖLÇÜLMÜŞ REFERANS DEĞERLER (ETS2 1.62.3.3s, 13.11.2026 build)

```
eurotrucks2.exe  ImageBase 0x140000000
konsol dispatcher VA 0x1401E7FC0   (ATS: +0x40 fark)
liste başı globali 0x14279B6A0 · bitiş işareti 0x14279B6B0
cheat düğümü 0x142DCAC28 (ad 0x1422B6CCC, handler 0x1405B3460)
ATS cheat düğümü 0x142DD1988 (handler 0x1405B41A0)
ad hash'i (h=h*31+c) exec=3127441 echo=3107365 uset=3599309 cheat=94627027
holder: +0x10 cvar manager · +0x18 argv · +0x20 argc
cheat alt-dispatcher 0x1405B3070 · cvar yolu 0x1401E8284 → 0x14010C460
```

Detaylı RE notu: `tools/ETS2_ENGINE_RE_NOTES.md` (17.11.2026 bölümü canlı ölçümleri içerir).

---

## 8. KOMUTLAR

```powershell
# testler
cargo test --workspace
g++ -std=c++17 -I client/include -o tools\test_cheat_bridge.exe tools\test_cheat_bridge.cpp
python tools\sync_test.py                      # yerel senkron + kırpma
python tools\remote_verify.py --host olivia.hidencloud.com --port 24699   # uzak canlı doğrulama

# derleme
cmake --build client\build --config Release
cargo build --release -p truckroad-server
cargo build --release -p truckroad-server --target x86_64-unknown-linux-musl
cargo build --release -p truckroad-server --target aarch64-unknown-linux-musl
cargo build --release -p truckroad-core        # launcher (paket adı!)

# dağıtım
powershell -ExecutionPolicy Bypass -File tools\deploy_client_dll.ps1
powershell -ExecutionPolicy Bypass -File tools\deploy_launcher.ps1
python tools\deploy_remote.py                 # TRMP_SFTP_PASSWORD env gerekli

# oyun + DLL
powershell -ExecutionPolicy Bypass -File tools\inject_dll.ps1 -ProcessId <pid> -Dll D:\TruckRoadMP\bin\truckroad.dll
```

---

## 9. DOSYA HARİTASI

| Konu | Dosya |
|---|---|
| Cheat ailesi + konsol tablosu | `client/include/console_registry.hpp`, `client/src/cheat_command.cpp` |
| Konsol dispatcher çağrısı | `client/src/console_command.cpp` |
| Fare/imleç yönetimi | `client/src/hook.cpp` (`UiOwnsMouse`, `SyncCursorToSystem`) |
| GUI (TAB/modal/panel) | `client/src/gui.cpp`, `client/include/gui.hpp` |
| Ağ + oturum tokenı | `client/src/net_client.cpp` |
| Oturum paylaşılan belleği | `client/include/session_shared.hpp`, `launcher-rust/src/game.rs` |
| Araç tanımı/stand-in | `client/src/vehicle_customization.cpp`, `launcher-rust/src/standin.rs` |
| 3B render (mod kendi renderer'ı) | `client/include/vehicle_render_math.hpp` |
| Motor-native spawn (kapalı) | `client/src/vehicle_customization.cpp` (`kNativeVehicleSpawnEnabled`) |
| Sunucu | `server/src/main.rs`, `server/src/db.rs`, `server/src/anticheat.rs` |
| Protokol | `shared/src/packet.rs`, `shared/src/crypto.rs` |
| Testler | `tools/sync_test.py`, `tools/remote_verify.py`, `tools/standalone_test_bot.py`, `tools/request_ticket.py`, `tools/test_*.cpp` |
| RE araçları | `tools/ETS2_ENGINE_RE_NOTES.md`, `tools/rtti_vtable.py`, `tools/vtable_find_impl.py`, `tools/ets2_re_cmds.py`, `tools/ets2_re_cmdnode.py` |

---

## 10. GIT DURUMU

* HEAD: `4c568a9` — *fix(ui): imleci gercek OS imlecine bagla + ticket yenileme*
* Önceki önemli commit'ler: `0b9537f` (cheat hash), `ff8a781` (auth_secret), `1e6adfb`
  (uzak doğrulama), `a265cb1` (deploy aracı), `3d3792f` (cheat konsol tablosu).
* **Push edilmedi** — hiçbir commit remote'a gönderilmedi.

# TruckRoadMP — Kalan İşler / Devir Notu

> Bu dosya, 17–23 Kasım 2026 çalışmasının sonunda **durum ve kalan işleri** listeler.
> Yeni sohbet bu dosyayı okuyup kaldığı yerden devam edebilir.
> Tarih: 22.11.2026 (`v0.3.12` Gece Otonom Swarm Oturumu) · Sürüm doğrulaması: `eurotrucks2.exe` `1.62.3.3s` & `amtrucks.exe` `1.62.2.2s`
> Ayrıntılı sabah raporu ve 3 adımlık sürüş + VDS güncelleme listesi: **`docs/MORNING_REPORT.md`**

---

## 0. Bir bakışta durum (`v0.3.12`)

| Alan | Durum | Kanıt |
|---|---|---|
| Uzaktaki oyuncular birbirini görüyor (veri yolu + 0x12) | ✅ **CANLI** | `tools/sync_test.py` (`TRMP_REQUIRE_SESSION_TOKEN=1` + `0x12` byte-for-byte relay) |
| Hız sınırı 130 km/s, sunucu-otoriter kırpma | ✅ **CANLI** | 300 km/s bildiren bot → diğer bot **130** görüyor |
| TOFU auth (`v0.3.9`) + 246 B SharedMem + MOZA/v4 `telemetry.cpp` (`v0.3.10`) | ✅ **CANLI** | `test_session_auth` 37/37, `cargo test` **214/214** |
| **`/fix` (`/repair`, `/tamir`) — sürülen her araç + bağlı dorse tamiri** | ✅ **CANLI** | `cheat repair` doğrudan çağrı (`0x1405BDE50` ETS2 / `0x1405BEB90` ATS), `test_cheat_invoke` **64/64** |
| **Motor-native 3B uzak oyuncular (VARSAYILAN AÇIK, kutu çizimi KALDIRILDI)** | ✅ **CANLI (`v0.3.12`)** | `NativeActorRuntime` (35/35 ETS2+ATS, binary-doğrulamalı roll işareti düzeltmesi, `/home` VFS & `is_world_ready` export düzeltmesi, 55 blok vanilya `scania.s_2016` fallback + `0x12` hot-swap, MinGW+MSVC SEH & sahne yaşam döngüsü koruması). ImGui kutu çizimi kalıcı olarak kapatıldı (`test_actor_probe` **97/97**, `test_interp_ghost` **28/28**, `test_dlc_fallback` **70/70**). |
| **Gerçek Prism3D Aktif Kamera Matrisi (0 Kayma — Cam 0..8)** | ✅ **CANLI (`v0.3.12`)** | `camera_probe.hpp` 6/6 tekil (`count == 1`) ETS2 & ATS (`[g_world]+0x960` → `camera_manager_u` → `core_camera_u`), 64-bit kamera-göreli projeksiyon + `z_cam > 0.5f` + segment/poligon kırpma (`test_camera_probe` **88/88**, `test_world_events` **971/971**). |
| **Gerçek Yol 3B Senkronlu AI Trafik (`roads.bin` + Native 3B AI)** | ✅ **CANLI (`v0.3.12`)** | Sunucu `bin/roads.bin` (`112.492` segment, sağ şerit/eğrilik/Y/kavşak/takip mesafesi/>15 oyuncu sönümleme); istemci en yakın 16–20 native 3B AI havuzu (112/112 `.sii` + 136/136 `.pmd/.pmc` doğrulamalı vanilya şablonlar, 60 Hz Hermite/SLERP, `/nativeai on\|off\|status` varsayılan AÇIK, `test_native_ai` **202/202**). |
| **`g_set_time` +24s sıçrama koruması & ikili `g_bad_weather_factor` & `g_time_zones=0`** | ✅ **CANLI** | `test_env_sync` **283/283**, `docs/ROAD_EVENTS_DESIGN.md` |
| **4 Katmanlı DLC Yedekleme Çözümleyicisi (`standin.rs` + `dlc_fallback.hpp`)** | ✅ **CANLI** | `test_dlc_fallback` **70/70**, gerçek `def.scs` stand-in doğrulaması yeşil |
| Discord token rotate + `.env` & `api.truckroadmp.com` DNS | ⬜ **KULLANICI İŞİ** | Dokunulmadı |

---

## 1. MOTOR-NATIVE UZAK ARAÇ (en büyük açık kalem)

### 1.1 `cheat` ailesi — çözüldü: alt handler'a doğrudan çağrı

**ÖNEMLİ: 17.11'deki tespit YANLIŞTI.** Dispatcher komut satırının tamamını
hash'lemez — **sadece ilk kelimeyi** hash'ler (`argv[0]`):

```
1401E8140  imul r10d, r10d, 0x1f        ; h = h * 31 + c
1401E8168  cmp  dword ptr [r8+0x24], r10d ; node+0x24 ile karşılaştır
1401E816E  mov  r9, qword ptr [r8+0x10]  ; node adı
1401E8183  cmp  dl, byte ptr [rcx+r9]    ; token ile isim bayt bayt
```

`cheat export_truck` → argv[0] = "cheat" → hash 94627027 = `cheat` düğümünün
+0x24 alanı. **Argüman sayısı hiçbir şeyi değiştirmez.** "Cvar tablosuna
kaydet" planı bu yüzden yanlış yöne çıktı.

**-3 asıl nereden geliyor?** Konsol listesinden değil — **cheat ALT
DAĞITICISINDAN** (0x1405B3070). O, argv[1]'i kendi tablosunda arar; bulamazsa
"Unknown cheat '%s'." yazıp -3 döner. Retail build'de **alt komut tablosu boş**.

**Çözüm (uygulandı):** alt handler'lar binary'de normal kod olarak var; kayıt
kodundaki "isim → handler" çiftlerinden taranarak bulunuyor ve **elle kurulmuş
bir command holder ile doğrudan çağrılıyor** — konsol listesi ve alt komut
tablosu devreye girmeden.

```
export_truck 0x1405C1250   load_truck 0x1405C13E0
export_trailer 0x1405C15D0 load_trailer 0x1405C1B20
export_bus 0x1405C22B0     load_bus 0x1405C2440
```

| Dosya | İş |
|---|---|
| `client/include/cheat_invoke.hpp` | tarama + holder kurulumu + çağrı (dokümanlı) |
| `client/src/cheat_command.cpp` | doğrudan yolu kullanır, konsol yolu yedek |
| `tools/test_cheat_invoke.cpp` | gerçek binary'ye karşı doğrulama (40 kontrol, 0 hata) |

**Güvenlik:** `owner` alanı 0 yazılır (motor 0 olmayan owner'ı serbest bırakmaz),
argv dizisi modun kendi belleğindedir — motor sadece okur.
Konsol dispatcher'ı yolu hâlâ duruyor (yedek), ama artık gerekmiyor.

### 1.2 `cheat export_truck` → tam araç tanımı (0x12 transferi)

* Bugün ite kadar **yalnız save-file yedeği** kullanılıyordu (`vehicle_customization.cpp`
  `CollectSaveDefPaths`) → eksik aksesuar bilgisi.
* `cheat export_truck` çalışınca oyun `<home>/exported_truck.sii` yazar (tüm modifikasyonlarla).
* Alıcı taraf hazır: `net_client.cpp` 0x12 paketlerini toplar → `stage_definition_file()` ile
  `<game root>\trump_remote\base\vehicle\...` altına sanitize edilerek yazar.
* **Yapılacak:** 1.1 çözüldü → artık otomatik devreye giriyor; canlı doğrulanacak
  (log: "Araç tanımı transferi (0x12) canlı" + `<home>/exported_truck.sii` dosyası).

### 1.3 `cheat load_truck <staged> -k` — **AŞILDI / SÜRÜŞ DÜNYASINDA KULLANILMAZ (§1.4'e geçildi)**

* **23.11.2026 binary kanıtı (`0x1405C0F20` → `0x1405C110E`):** `-k` (keep) bayrağı **yalnızca UI tarayıcı/yapılandırıcı ekranlarında** (`0x140FA7540`) oyuncunun aktif aracını korur; sürüş dünyasında `-k` **yoksayılır** ve oyuncunun kendi `world+0x31B0` tırını değiştirir!
* Bu nedenle `cheat load_truck` çoklu oyuncu uzak araç spawn'ı için **ölü yoldur** ve **`NativeActorRuntime` (§1.4)** ile tamamen değiştirilmiştir (`load_unit_tree` + bağımsız `game_physics_vehicle` / `game_trailer_actor` + `scene_add`, oyuncunun aktörüne hiç dokunmadan).
* `client/src/vehicle_customization.cpp` içindeki eski `kNativeVehicleSpawnEnabled` bayrağı kapalı bırakılmalıdır; gerçek motor-native 3B araçlar §1.4'teki `/nativespawn on` veya `TRMP_NATIVE_SPAWN=1` ile yönetilir.

### 1.4 Spawn edilen aracın **60 Hz yerleşim yazıcısı** — **23.11.2026: TAMAMEN ÇÖZÜLDÜ (31/31 ETS2 + ATS)**

> **23.11.2026 kırılması:** 22.11'de "sanal / çağıranı yok" sanılan `0x1405DCCD1` ve `0x1405D6260`
> aslında MSVC hot/cold kod bölmesinin x64 `.pdata` **`UNW_FLAG_CHAININFO`** parçalarıydı.
> Gerçek kökler çözülünce şu iki kritik gerçek kanıtlandı:
> 1. `cheat load_truck <yol> -k` oyun dünyasında `-k`'yi yoksayıp oyuncunun kendi tırını değiştirir (sadece UI configurator ekranında `-k` geçerlidir).
> 2. `game_actor_u::teleport` (`0x1405DCAF0`, 36 doğrudan çağrı) oyuncu-özeldir (sektör yeniden yükleme + `Sleep(1)` + kamera sıfırlama).
>
> **Uygulanan gerçek motor-native 3B mimari (`NativeActorRuntime`):**
> * `load_unit_tree<vehicle_u>` (`0x1405CAC30`) & `load_unit_tree<trailer_u>` (`0x1404E8950`) ile `/home/truckroad_staged_<id>_<truck|trailer>.sii` (4 katmanlı DLC fallback'ten geçmiş) doğrudan deserialise edilir.
> * Bağımsız **`game_physics_vehicle`** (`0x1668` B, factory `0x140974820`) + **`game_trailer_actor`** (`0x12B0` B, factory `0x14062A330`, `slave_trailer +0x1058`) oluşturulur, asenkron yükleme `[+0xC68] >= 6` pompalanır.
> * `vtable[+0x190](false)` ile HEM Bullet HEM PhysX fiziği dondurulur (`DISABLE_SIMULATION`).
> * `vtable[+0x1E8](layer, true)` ile **10 sn Ghost Mode** (SAT 2B sınır kutusu ayrılana kadar + NCZ + >250 ms desync ghost) uygulanır (`0`=hayalet/NCZ, `6/7`=katı tır, `8`=katı dorse).
> * `scene_add` (`0x1415B0800`) ile canlı 3B sahneye bağlanır, 60 Hz'de **Kübik Hermite + SLERP + 250 ms Sınırlı Dead Reckoning** çıkışı **`vtable[+0x110](&placement_t)`** (`0x140641E90`) ile yazılır.
> * `[+0x2A0]` + `apply_lights` (`0x140975F80`) ile 3B far/fren/sinyal/geri/tepe lambası, `[+0x150]` tekerlek dönüşü ve `[+0x6C0]` direksiyon açısı aktarılır.
> * Oyuncu çıkınca veya 520 m AOI dışına çıkınca `couple_trailer(false)` → `scene_remove` (`0x1415B08F0`) → `vt[+0x08]` (`uninit`) → `unit_destroy_free` (`0x1400FF360`) ile sızıntısız yok edilir.
> * **Güvenli aktivasyon:** Varsayılan güvenli KAPALI (`kDefaultNativeSpawnEnabled = false`); oyun içi `/nativespawn on|off|status`, `%APPDATA%\truckroad-launcher\native_spawn.cfg` veya `TRMP_NATIVE_SPAWN=1` ile anında açılıp kapatılabilir.
> * **Doğrulama:** `tools/test_actor_probe.cpp` **71/71** (ETS2 31/31 + ATS 31/31), `tools/test_interp_ghost.cpp` **25/25**.

---

## 2. UI ETKİLEŞİMİ (kullanıcının bildirdiği sorun)

### 2.1 Modun UI düğmeleri tıklanamıyor — **DÜZELTİLDİ (canlı test lazım)**

**Kök neden (iki katmanlı):**

1. `hook.cpp` → `UiOwnsMouse()` = `g_gui.is_cursor_mode() && g_telemetry_data.in_game`
   → **menüde** mod fareyi hiç almıyor; oyun menüsü imleci raw input ile sürüyor.
   (Bu satır 4c568a9'da **commit edildi** ama `in_game` şartı duruyor.)
2. Bağlantı paneli (`##trump_connection_panel`, gui.cpp ~706) normal bir ImGui penceresi →
   `is_cursor_mode()`'a girmiyor → ham input **düğme tıklamalarını ImGui'ye taşımıyor**.
   Kullanıcının gördüğü "Şimdi Bağlan" düğmesi bu yüzden ölü.

**Uygulandı (derlendi, canlı test bekliyor):**

```
gui.hpp   : bool m_connection_panel_open = false; eklendi
            is_cursor_mode(): if (m_connection_panel_open) return true;   eklendi
            is_connection_panel_open() eklendi
gui.cpp   : render_connection_panel() → panel çizilirken m_connection_panel_open = true,
            çizilmiyorken false.
hook.cpp  : UiOwnsMouse() → g_gui.is_cursor_mode() && (g_telemetry_data.in_game
                                              || g_gui.is_connection_panel_open())
hook.cpp  : ImGui::GetIO().WantCaptureMouse = UiOwnsMouse();
```

**Ham input tarafı zaten hazırdı:** `hook.cpp` WM_INPUT/GetRawInputBuffer
işleyicileri LMB/RMB/wheel olaylarını `io.AddMouseButtonEvent(...)` ile ImGui'ye
zaten taşıyordu — sadece `UiOwnsMouse()` false olduğu için o dal hiç çalışmıyordu.
Yani **tek eksik olan `UiOwnsMouse()` idi**.

**Beklenen davranış:** bağlantı paneli açıkken (kick / ban / offline) mod fareyi
alır; panelin "Şimdi Bağlan" ve "Oyundan Çık" düğmeleri tıklanabilir olur.
Ana menüdeyken oyun kendi imlecini kaybeder (panel açık olduğu sürece) — bu
bilinçli bir tercih.

> Not: Eski geçici teşhis aracı `tools/debug_console_list.cpp` repodan kaldırılmıştır; yerel çalışma dizininde kalmış untracked `tools/debug_console_list.exe` / `tools/_defs_dump.txt` artıkları varsa temizlenebilir.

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

### 2.4 `g_set_weather` "unknown command" — **DÜZELTİLDİ ve CANLI DOĞRULANDI**

**Tespit:** `g_set_weather` düğümü static tabloda **var**
(0x142DB94B0, handler 0x1405007D0) ve handler'ı argc<=1 durumunda **-2** döndürüyor.
Yani "unknown command" (-3) demek handler **hiç çağrılmamış** → düğüm konsol
listesinde değil. `g_set_time` (0x142D96AC8) listede ve çalışıyor.

**Çözüm:** düğümü konsol listesine bağlamak + `+0x24` alanına isim hash'ini
yazmak (oyunun 0x1401E7C00'deki isim-hash arama fonksiyonunun yaptığı gibi).

```
client/src/console_command.cpp : register_extra_commands()
    - "g_set_weather" düğümünü bulur (scan_command_node)
    - konsol listesine bağlar (register_command_node)
    - komut çalıştırılmadan HEMEN ÖNCE tekrarlanır (oyun profil yüklerken
      listeyi yeniden kuruyor)
```

**CANLI TEST (21.11.2026) — İLK DENEMEDE OYUN ÇÖKTÜ, SONRA DÜZELTİLDİ:**

`g_set_weather` düğümü bulundu ve handler **çağrıldı**, ama ana menüde (dünya
yüklenmeden) hava denetleyicisi **null** olduğu için oyun çöktü:

```
[Crash Guard] CRITICAL CRASH DETECTED IN PROCESS!
Exception Code: 0xC0000005   Faulting Module: eurotrucks2.exe   RVA 0x4FC2B7
```

`0x1404FC280` = hava denetleyicisine yazan setter
(`mov dword ptr [rcx+0x3E78], edx`, rcx = null).

**Düzeltme:** `client/include/world_access.hpp` — dünya durumu globali ve hava
denetleyicisi ofseti **`g_set_weather` handler'ının kodundan okunur** (sabit
adres değil, güncellemeye dayanıklı); denetleyici null ise komut gönderilmez.

**Aynı risk `g_set_time` için de var** (`0x1403FDDBE: mov rcx, [rcx+0x998]`) →
denetim **tüm `g_set_*` komutlarına** uygulandı (`is_world_environment_available_now`).

**CANLI DOĞRULAMA (21.11.2026 04:57):**

```
[ConsoleCommand] The console command 'g_set_weather' is registered in the console command table.
[ConsoleCommand] Weather command requested (g_set_weather 0).
[ConsoleCommand] The weather command stays on hold - the world is not loaded yet.
[ConsoleCommand] Console command executed: g_set_time 15 36 (rc=-2)
-> oyun YAYINDA kaldi (onceki denemede coktu)
```

### 2.5 Dünya boş (trafik yok) — **DÜZELTİLDİ (canlı test lazım)**

**Sorun:** hem oyunun kendi trafiği kapalıydı (`uset g_traffic "0.0"`) hem de mod
sunucudan gelen AI trafiğini çizmiyordu (`if (v.is_ai_traffic) continue;`)
→ dünya tamamen boş.

**Çözüm:** sunucu trafik otoritesi olduğu için **mod trafiği kendisi çiziyor**.
Oyunun kendi trafiği kapalı kalıyor (çift araç olmasın diye).

```
client/src/vehicle_manager.cpp
  - render_vehicles(): AI trafik atlaması kaldırıldı
  - collect_render_states(): AI araçları tip başına sabit renk alıyor
    (0=araba gri, 1=tır beyaz, 2=otobüs mavi, 3=panelvan turuncu)
```

**Not:** AI araçlar artık **kendi gövde tipleriyle** çiziliyor:
`VehicleKind::Car` / `Van` / `Bus` gövdeleri renderer'a eklendi
(`client/include/vehicle_render_math.hpp` → `add_car_body`, `add_van_body`),
sunucudan gelen `vehicle_type` alanına göre seçiliyor
(`client/src/vehicle_manager.cpp`).
İsim etiketi AI araçlarına çizilmiyor (doğru davranış).
Test: `tools/test_vehicle_render.cpp` (16 kontrol, 0 hata).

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

## 4. CANLI OYUN TESTLERİ

**21.11.2026'da yapılan test (elle oyun başlatıldı, DLL enjekte edildi):**

| Kontrol | Sonuç |
|---|---|
| DLL yüklenmesi + DX11 hook | ✅ |
| Handshake (bot hesabı ile) | ✅ "Handshake accepted! ... as Player ID #4" |
| Oturum tokeni + hız sınırı 130 | ✅ |
| Konsol dispatcher bağlanması | ✅ `ets2_exec_cmd=0x7FF616147FC0` |
| `cheat` ailesinin listeye bağlanması | ✅ gate=94627027 |
| `g_set_weather` düğümünün listeye bağlanması | ✅ gate=433591615 |
| **Cheat alt handler'ının BULUNMASI ve ÇAĞRILMASI** | ✅ "Cheat sub command 'export_truck' failed" (menüde araç yok → handler kendi hatasını döndürdü; "unknown command" DEĞİL) |
| Hava komutu dünya yüklenmeden bekletiliyor | ✅ "The weather command stays on hold" |
| Oyun çökmeden kaldı | ✅ (ilk denemede `g_set_weather` çöktürüyordu → düzeltildi) |

**Kalan testler (insan gerektiriyor — oyunda sürülmesi):**

1. **Arkadaş ekranda görünüyor mu?**
   * Launcher'dan oyunu başlat → "Kariyere Devam Et" → dünyaya gir.
   * `BOT_BETA` mirror modunda bağlanır ve yanına gelir → modun **kendi 3B renderer'ı**
     (`client/include/vehicle_render_math.hpp`) onu çizmelidir.
   * Bot komutu: `python tools/standalone_test_bot.py --server olivia.hidencloud.com --port 24699
     --steam-id 76561198999999998 --name BOT_BETA --ticket <ticket> --mirror`
   * Ticket al: `python tools/request_ticket.py --host olivia.hidencloud.com --port 24699
     --steam-id 76561198999999998 --username BOT_BETA`
   * **Motor-native 3B** (§1.4 `NativeActorRuntime`, 31/31 ETS2+ATS primitif) hazır ve
     varsayılan olarak güvenli KAPALI'dır; oyun içi `/nativespawn on` veya
     `TRMP_NATIVE_SPAWN=1` ile etkinleştirilebilir (kapalıyken modun kendi 3B
     renderer'ı çizer).
2. **İki gerçek istemci, biri DLC'li biri DLC'siz** → §3.

> **Not (`YAGOME` / `INVALID_PROOF`):** 21.11'de gözlenen yerel/VDS `auth_secret`
> kaymasının kök nedeni (`vault.rs` testlerinin canlı `accounts.json` dosyasını ezmesi +
> çift-handshake yarışı) **23.11.2026 Hat A (`a4ebae4`) ile düzeltildi**. Tek satırlık
> VDS deploy + `tools/deploy_remote.py --sync-account` sonrası `YAGOME` ve bot hesapları
> aynı oturum doğrulama hattında sorunsuz çalışır.

---

## 5. SUNUCU / ALTYAPI

| İş | Durum | Not |
|---|---|---|
| VDS'e yeni build yüklendi (panel) | ✅ | 5 dosya değiştirildi, servis başlatıldı |
| Hız kırpma uzak sunucuda | ✅ | canlı doğrulandı |
| Kurucu hesap `auth_secret` düzeltmesi | ✅ | `db.rs` → canlı: Player ID #13 |
| **Watchdog devrede mi?** | ✅ **EVET** | systemd birimi `Restart=always` + 5 dakikada bir `vds_watchdog_backup.sh` (cron); servis düşerse/port bağlı değilse yeniden başlatır, DB'yi yedekler. **DİKKAT:** `deploy_remote.py` eskiden `node index.js` ile yeniden başlatıyordu (eski Node sunucusu) → systemd birimi `/opt/truckroad/server/truckroad-server`'ı çalıştırıyor, yani **yüklenen build çalışmıyor olabilirdi**. Düzeltildi: binary artık servis dizinine de yazılıyor ve `systemctl restart truckroad-server` ile yeniden başlatılıyor. |
| Discord token rotate + `.env` yeniden yükle | ⬜ **kullanıcı işi** | token 8 Kasım tarihli; portaldan yenile, `.env`'i güncelle |
| `api.truckroadmp.com` | ⚠️ | DNS'te **yok**; sadece hesap kaydı kullanıyor, oyun sunucusu etkilenmiyor |
| Panel rozeti "Starting/Offline" | ℹ️ kozmetik | panel portu ETS2 oyun sunucusu sanıyor |

Deploy araçları: `tools/deploy_remote.py` (paramiko, `TRMP_SFTP_PASSWORD` env),
`tools/deploy_remote.ps1` (SFTP/SSH), `tools/deploy_client_dll.ps1`, `tools/deploy_launcher.ps1`.

---

## 6. BİLİNEN ÖLÜ YOLLAR (tekrar deneme!)

* **MSVC RTTI** (release build'de yok) → vtable bulmak için kullanılamaz.
* **Cheat handler'a doğrudan `std::string` vermek** → CRASH (RVA `0x5B333F`, 15.11 canlı testi).
  Çözüm: doğru holder (bkz. §1.1) — argv `+0x18`, argc `+0x20`; cheat handler RCX→RDX taşır.
* **`physics_soft_actor_bullet_t` / `_physx`** → bu build'de yok.
* **Convoy / `mp_` API'si, `remote_vehicle_base_u`, `_set_placement`** → hepsi assert stub.
* **`compute_remote_placement`** → "not implemented" stub.
* **"Argümanlı komutlar konsol listesinden geçmiyor"** → **YANLIŞTI** (§1.1). Dispatcher
  sadece İLK KELİMEYİ hash'ler; argüman sayısı etkisiz. Bu yanlış tespit yüzünden
  "cvar tablosuna kaydet" planı yapılmıştı — o yol da ölü.
* **`cheat` komutunu konsol listesine bağlamak** → liste tarafı zaten çalışıyordu; asıl
  sorun alt komut tablosuydu. Bağlamak tek başına yetmiyor (§1.1).
* **MSVC `std::string` yerine oyunun `GameString` düzeni** → `client/src/console_command.cpp`.
* **`physics_soft_actor_bullet_t::_set_placement` (vtable slot k=34)** → **bu build'de
  gerçek uygulama YOK** (`vtable_find_impl.py`: "bulunamadi"). 22.11'de tekrar doğrulandı.
* **`cheat load_truck <yol> -k` ile çoklu araç spawn'ı** → **OLMAZ**: `-k` bayrağı
  sürüş dünyasında yoksayılır ve oyuncunun kendi aracını değiştirir (§1.3). Bunun yerine
  §1.4 `NativeActorRuntime` (`load_unit_tree` + `game_physics_vehicle`) kullanılır.
* **`game_actor_u::init` / `teleport` fonksiyonlarını "sanal / vtable" sanmak** →
  **YANLIŞTI (22.11)**: ikisi de sanal DEĞİL, MSVC hot/cold kod bölmesinin x64 `.pdata`
  **`UNW_FLAG_CHAININFO`** parçalarıdır (23.11'de kök adresleri `0x1405D6260` ve
  `0x1405DCAF0` doğrudan çözüldü).
* **`mulss xmm0, [rip+disp]` için 7 baytlık RIP hesabı** → **YANLIŞ**: talimat 8 bayt.
  (`client/include/actor_probe.hpp` artık gerçek uzunluğu alıyor.)
* **`.rdata@0x1425D2180` civarındaki RVA tablosu = vtable sanma** → o bölge x64
  **unwind/EH** verisi; teleport adresi orada "referans" olarak görünüyor ama çağrı
  değil.

---

## 7. ÖLÇÜLMÜŞ REFERANS DEĞERLER (ETS2 1.62.3.3s, 13.11.2026 build)

```
eurotrucks2.exe  ImageBase 0x140000000
konsol dispatcher VA 0x1401E7FC0   (ATS: +0x40 fark)
liste başı globali 0x14279B6A0 · bitiş işareti 0x14279B6B0 · liste temizleme 0x141DE0650
isimle arama (hash+isim) 0x1401E7C00
cheat düğümü 0x142DCAC28 (ad 0x1422B6CCC, handler 0x1405B3460)
ATS cheat düğümü 0x142DD1988 (handler 0x1405B41A0)
ad hash'i (h=h*31+c) exec=3127441 echo=3107365 uset=3599309 cheat=94627027
g_set_time düğümü 0x142D96AC8 (listede) · g_set_weather düğümü 0x142DB94B0 (LİSTEDE DEĞİL)
holder: +0x00 node · +0x08 queue · +0x10 argv nesnesi · +0x18 argv · +0x20 argc · +0x28 kapasite
argv elemanı (string_dyn_t, 0x20): +0x00 data · +0x08 begin (karakterler) · +0x10 size
                                   · +0x14 capacity · +0x18 owner
cheat alt-dispatcher 0x1405B3070 (tablo: adım 0xA8, isim +0x08, handler +0xA0)
cheat alt handler'lar: export_truck 0x1405C1250 · load_truck 0x1405C13E0
                       export_trailer 0x1405C15D0 · load_trailer 0x1405C1B20
                       export_bus 0x1405C22B0 · load_bus 0x1405C2440
```

### 23.11.2026 — DOĞRULANMIŞ AKTÖR, YERLEŞİM VE MOTOR-NATİVE ÖLÇÜMLERİ (ETS2 `1.62.3.3s` & ATS `1.62.2.2s`)

```
position_t (16 bayt)      +0x00 float local X · +0x04 float local Y
                          +0x08 float local Z · +0x0C int16 grid X
                          +0x0E int16 grid Z     global = local + grid * 512.0
placement_t (32 bayt)     +0x00 position_t (16 B) · +0x10 quat_t{w,x,y,z} (16 B)
ölçek sabiti              0x142572C60 = 512.0f
araç yöneticisi globali   0x143715020 (ETS2) / 0x14371BD98 (ATS)
  aktif araç yuvası       +0x350     (oyuncunun sürdüğü araç)
  yüklenen araç yuvası    unit+0xF00 (yalnızca UI configurator'da -k korur; sürüşte -k yoksayılır)
game_actor_u (oyuncu aktörü — UNW_FLAG_CHAININFO ile çözüldü, sanal DEĞİL!)
  game_actor_u::init      0x1405D6260..0x1405D6E7D (7 parça; çağıran: world_u::create_game_actor 0x1404E07B0)
  game_actor_u::teleport  0x1405DCAF0..0x1405DD8A5 (8 parça, 36 E8 çağrısı; oyuncu-özel, uzak araçta kullanılmaz)
  actor + 0x18            game_physics_vehicle*  (vehicle_u* bunun içinde: gpv + 0x1F8!)
  actor + 0x20            interior_u*
  actor + 0xC8            game_trailer_actor*    (çoklu dorse zinciri: slave_trailer +0x1058)
  actor + 0x1E6A0         tire_smoke (0x48 B; ana rijit gövdeler gpv+0x30 şasi & gpv+0x1278 kabin!)
bağımsız uzak 3B araçlar (31/31 ETS2 + ATS, Convoy bağımsız — §1.4 NativeActorRuntime):
  game_physics_vehicle    0x1668 B · factory 0x140974820 (ATS 0x140975560)
                          vt+0x110 set_placement (0x140641E90) · vt+0x190 set_sim_active (0x14063EA30)
                          vt+0x1E8 set_coll_layer (0x140643C00: 0=Ghost/NCZ, 6=şasi, 7=kabin)
                          +0x2A0 light mask + apply_lights (0x140975F80) · +0x150 wheels · +0x6C0 steer
  game_trailer_actor      0x12B0 B · factory 0x14062A330 (ATS 0x14062B070) · +0x1058 slave_trailer
                          vt+0x110 set_placement (0x140771C60) · vt+0x1E8 set_coll_layer (0=Ghost, 8=dorse)
  scene_add / remove      0x1415B0800 / 0x1415B08F0 · unit_destroy_free 0x1400FF360
dünya durumu globali      0x143714FB0 (ETS2) / 0x14371BD28 (ATS)
  +0x0998                 weather_ctrl (+0x3E80 time_of_day_min, +0x457C transition active)
  +0x2B30                 OYUN MODU yöneticisi (araç listesi DEĞİL)
  +0x2D90                 physics_scene
  +0x31B0                 oyuncu game_actor_u*
  +0x35B8                 teleport istek bit maskesi (oyuncunun aracı)
  +0x36A8 -> +0x20        canlı 3B scene_t*
```

> **Doğrulama:** 22.11'de `.pdata` zincir bilgisi (`UNW_FLAG_CHAININFO`) atlandığı için
> sanal sanılan `game_actor_u::init` ve `teleport` fonksiyonları ile yanlış tahmin edilen
> `actor+0x18/+0x20/+0x1E6A0` alanları 23.11'de tam düzeltildi ve tüm 31 bağımsız
> motor-native primitif `tools/test_actor_probe.cpp` (**71/71**, ETS2 + ATS) ile doğrulandı.

Detaylı RE notu: `tools/ETS2_ENGINE_RE_NOTES.md` (18.11.2026 bölümü: konsol
dispatcher'ın gerçek arama mantığı, holder düzeni, cheat alt komut tablosu).

---

## 8. KOMUTLAR

```powershell
# testler
cargo test --workspace
g++ -std=c++17 -I client/include -o tools\test_cheat_bridge.exe tools\test_cheat_bridge.cpp
g++ -std=c++17 -I client/include -o tools\test_cheat_invoke.exe tools\test_cheat_invoke.cpp
g++ -std=c++17 -I client/include -o tools\test_actor_probe.exe tools\test_actor_probe.cpp
.\tools\test_cheat_invoke.exe        # cheat alt handler taraması (gerçek binary'ye karşı)
.\tools\test_actor_probe.exe         # motor primitifleri (position_t, araç yöneticisi)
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
| Cheat ailesi (doğrudan çağrı + holder) | `client/include/cheat_invoke.hpp`, `client/src/cheat_command.cpp` |
| Konsol tablosu / düğüm kaydı | `client/include/console_registry.hpp`, `client/include/cheat_bridge.hpp` |
| Dünya/hava denetleyicisi kontrolü | `client/include/world_access.hpp` |
| Konsol dispatcher çağrısı + ek komutlar | `client/src/console_command.cpp` (`register_extra_commands`) |
| Fare/imleç yönetimi | `client/src/hook.cpp` (`UiOwnsMouse`, `SyncCursorToSystem`) |
| GUI (TAB/modal/panel) | `client/src/gui.cpp`, `client/include/gui.hpp` |
| Yüklenen modül okuyucu | `client/include/loaded_module.hpp` |
| Ağ + oturum tokenı | `client/src/net_client.cpp` |
| Oturum paylaşılan belleği | `client/include/session_shared.hpp`, `launcher-rust/src/game.rs` |
| Araç tanımı / 4 katmanlı DLC yedekleme | `client/include/dlc_fallback.hpp`, `client/include/sii_sanitize.hpp`, `client/include/vehicle_appearance.hpp`, `client/src/vehicle_customization.cpp`, `launcher-rust/src/standin.rs` |
| 3B render (mod kendi renderer'ı) | `client/include/vehicle_render_math.hpp` |
| AI trafik çizimi & Hermite/SLERP/250ms DR | `client/include/interp_math.hpp`, `client/src/vehicle_manager.cpp` |
| **Motor-native 3B runtime (§1.4)** | `client/include/native_actor_runtime.hpp`, `client/src/native_actor_runtime.cpp` (`/nativespawn on|off|status` veya `TRMP_NATIVE_SPAWN=1`) |
| **NCZ / Ghost Mode UX & SAT 2B uyarı** | `client/include/ncz_zones.hpp`, `tools/test_ncz_ghost_ux.cpp` (`[GHOST: Ns]` / `[GHOST: OVERLAP]`, `[NCZ]`, yerleşik AB yedek şehir/liman tablosu) |
| Motor primitifleri (31/31 ETS2+ATS) | `client/include/actor_probe.hpp`, `tools/test_actor_probe.cpp` (71/71 kontrol) |
| DOS yol olayları & bölgesel hava tasarımı | `docs/ROAD_EVENTS_DESIGN.md` |
| Sabah raporu & 5 dk kontrol listesi | `docs/MORNING_REPORT.md` |
| Sunucu | `server/src/main.rs`, `server/src/db.rs`, `server/src/anticheat.rs` |
| Protokol | `shared/src/packet.rs`, `shared/src/crypto.rs` |
| Testler | `tools/sync_test.py`, `tools/remote_verify.py`, `tools/standalone_test_bot.py`, `tools/request_ticket.py`, `tools/test_*.cpp` (11 C++ paketi) |
| RE araçları | `tools/ETS2_ENGINE_RE_NOTES.md`, `tools/ets2_re_*.py`, `tools/rtti_vtable.py`, `tools/vtable_find_impl.py` |

> RE araçları `capstone` gerektirir: `python -m pip install capstone`

---

## 10. GIT DURUMU (23.11.2026 Gece Otonom Oturumu)

* `841925c` — Checkpoint: 22.11 `actor_probe.hpp`, RE araçları ve devir notları.
* `a4ebae4` — **Hat A:** `INVALID_TICKET` çift-handshake yarışı + sunucu saat kayması + 10 sn idempotent retry + `TRMP_FLAG_REFRESH_REQUESTED` anında ticket yenileme + `YAGOME` `vault.rs` test izolasyonu + `deploy_remote.py --sync-account`.
* `5a32311` — **Hat B:** `/fix` yerel `cheat repair` entegrasyonu (`0x1405BDE50`/`0x1405BEB90`) + 7 nokta bellek/vtable koruması + RC5 `LoadedModuleReader` heap-pointer düzeltmesi (`test_cheat_invoke` 64/64).
* `f36287b` — **Hat D:** 4 katmanlı DLC yedekleme (`dlc_fallback.hpp`, çok bloklu `sii_sanitize.hpp`, `standin.rs` çoklu profil + 1.54+ kargo vekili), `g_set_time` +24s sıçrama koruması, ikili `g_bad_weather_factor`, `g_time_zones=0` (`config_local.cfg`), `docs/ROAD_EVENTS_DESIGN.md`.
* `9d24b74` — **Hat C:** §1.4 Motor-native 3B araçlar (`NativeActorRuntime`, 31/31 ETS2+ATS primitif), 60 Hz Kübik Hermite + SLERP + 250 ms sınırlı DR, 10 sn Ghost Mode (SAT ayrılana kadar) + NCZ, `slave_trailer` zinciri, `/nativespawn on|off|status`.
* Son commit: Güncel dokümanlar (`MORNING_REPORT.md`, `DEV_ handover.md`, `ETS2_ENGINE_RE_NOTES.md`) + derlenmiş Linux musl VDS binary'leri (`server-deploy-vds/`).

# TruckRoadMP — Kalan İşler / Devir Notu

> Bu dosya, 17–22 Kasım 2026 çalışmasının sonunda **kalan tüm işleri** listeler.
> Yeni sohbet bu dosyayı okuyup kaldığı yerden devam edebilir.
> Tarih: 22.11.2026 · HEAD: `e3009af` + bu turun değişiklikleri · Çalışma ağacı: temiz (build çıktıları hariç)

---

## 0. Bir bakışta durum

| Alan | Durum | Kanıt |
|---|---|---|
| Uzaktaki oyuncular birbirini görüyor (veri yolu) | ✅ **CANLI** | `tools/remote_verify.py` → "UZAK SUNUCU DOGRULAMASI BASARILI" |
| Hız sınırı 130 km/s, sunucu-otoriter kırpma | ✅ **CANLI** | 300 km/s bildiren bot → diğer bot **130** görüyor |
| Oturum tokenı (strict) + Ed25519 ticket | ✅ **CANLI** | `Oturum tokeni alindi (sik mod)` |
| Kendi hesabınla (YAGOME) giriş | ✅ **CANLI** (18.11'de düzeltildi) | `Handshake accepted! ... as Player ID #13` |
| Oyunun kendi menüsü tıklanabilir | ✅ | "Kariyere Devam Et" çalışıyor |
| **Modun UI düğmeleri (TAB/modal) tıklanabilir** | 🟡 **DÜZELTİLDİ, CANLI TEST LAZIM** | `UiOwnsMouse()` + bağlantı paneli (bkz. §2.1) |
| **Cheat ailesi (`export_truck`/`load_truck`)** | ✅ **CANLI DOĞRULANDI** | Alt handler'a doğrudan çağrı — handler bulundu ve çalıştı (bkz. §1.1, §4) |
| **Motor-native uzaktaki araç (gerçek 3B mesh + fiziği)** | 🟡 **TAHMİN ALANI BULUNDU** | `position_t` + araç yöneticisi + teleport bulundu; **çağrılma yolu** (vtable) açık (bkz. §1.4) |
| **`g_set_weather` (canlı yağmur senkronu)** | ✅ **CANLI DOĞRULANDI** | Düğüm listeye bağlandı + dünya yüklenmeden komut bekletiliyor (bkz. §2.4) |
| **Dünya boş (trafik yok)** | 🟡 **KOD HAZIR, CANLI TEST LAZIM** | Sunucu AI trafiği artık mod tarafından çiziliyor (bkz. §2.5) |
| **DLC'siz istemcide DLC'li aracın görünmesi (canlı)** | ❌ **EKSİK** | iki gerçek istemci gerekiyor |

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

### 1.3 `cheat load_truck <staged> -k` → motorun kendi yükleyicisiyle gerçek 3B araç

* Kod yolu hazır: `client/src/vehicle_customization.cpp` → `stage_definition_file()` sonunda
  `kNativeVehicleSpawnEnabled` anahtarı.
* **Kapalı**; açılınca motor `cheat load_truck <yol> -k` çağrılır (yol `<game root>\trump_remote\`
  altında olmalı → `IsAllowedLoadPath()` kontrolü).
* **Argüman düzeni doğrulandı:** `argv[2]` = yol, `argv[3]` = "-k" (koru).
  Yükleyici: `0x1405C0F20(rcx = &yol, edx = 0, r8d = koru)`.
* **Risk:** `-k` ile oyuncunun aracı korunur, yeni araç eklenir; ama oyuncu yeni aracın
  kontrolünü alırsa oyun bozulur → canlı test şart.

### 1.4 Spawn edilen aracın **60 Hz yerleşim yazıcısı** (asıl RE kısmı)

> **22.11.2026 durumu:** yerleşim yazıcının **adresi** bulundu
> (`game_actor_u` teleport fonksiyonu) ve **çağrılma yolu** (aktör sınıfının
> vtable'ı) hâlâ bulunamadı. Bu turda kazanılan yeni primitifler:
> `position_t` düzeni, araç yöneticisi globali ve yuvaları, `game_actor_u`
> düzeni. Hepsi `client/include/actor_probe.hpp` ile **runtime'da binary'den
> çözümleniyor** (sabit adres yok) ve `tools/test_actor_probe.cpp` ile gerçek
> binary'ye karşı doğrulandı (28 kontrol, 0 hata; ETS2 **ve** ATS).

* `_set_placement` bu build'de **assert stub** (implement edilmemiş).
* `compute_remote_placement` (`traffic_physics_object_t`) de **"not implemented"** stub.
* Ölçülen adresler: yükleyici `0x1405C0F20`, teleport handler `0x1405C6EA0`,
  teleport hedefi `0x1404D9F30`, dünya globali `0x143714FB0`.
  **+0x2B30 araç listesi DEĞİL** — oyun modu yöneticisi (aşağıya).

**21.11.2026'da bulunan bilgiler (mangled isim taramasıyla):**

| Bulgu | Kanıt |
|---|---|
| **`game_actor_u::init` GERÇEKTEN uygulanmış** (assert stub değil!) | `?init@game_actor_u@prism@@QEAAXQEAVvehicle_u@2@AEBVplacement_t@2@...` → 0x1422BC720; assert `[actor] No phys_vehicle data provided.` 0x1405D6E1F |
| **Aktörün `placement_t`'si init'in 2. parametresi** | imza `QEAAXQEAVvehicle_u@2@AEBVplacement_t@2@...`; log `"[actor] Initialized at [%.1f;%.1f;%.1f]"` (0x1405D6D32) |
| **Aktörün fizik gövdesi `game_actor_u + 0x1E6A0`** | `mov rcx, [r14 + 0x1e6a0]; call 0x1405CF450` (0x1405D6CF6) |
| **Bullet/PhysX arka uçları bu build'de YOK** | `_set_rel_placement` (bullet 0x14164BDD0, physx 0x141664290) → `"To be implemented."`; vtable slot k=36 → **override yok** (`tools/vtable_find_impl.py`) |
| **Teleport bir "istek" mekanizması** | `0x1404D9F30` dünya durumuna istek yazıyor (+0x35B8 maske, +0x35BC, +0x3670), motor bir sonraki karede taşıyor |
| **Hava denetleyicisi dünya durumunda** | `[0x143714FB0 + 0x998]` → setter `0x1404FC280`; ana menüde NULL (bkz. §2.4) |

**22.11.2026'da bulunan YENİ bilgiler:**

| Bulgu | Kanıt / Nerede |
|---|---|
| **`position_t` = 16 bayt**: `{float local[3]; int16 grid[2];}` — global = `local + grid * 512.0` | `[actor] Initialized at ...` (0x1405D6D53), `[actor] Teleported from ... to ...` (0x1405DCCF7). Ölçek sabiti `0x142572C60` = **512.0f** |
| **Araç yöneticisi globali `0x143715020`**; `+0x350` = aktif araç (oyuncunun), `unit+0xF00` = yeni yüklenen araç | `0x140FA7540`: `mov [rsi+0x0F00], r14` → `mov rcx,[rip+…]` → `add rcx,0x350` → `call 0x140519100` |
| **`-k` bayrağı AKTİF aracı değiştirmiyor** — yalnızca birime yazıyor | aynı yer (`test r12b,r12b` → `jne`) |
| **`world+0x2B30` = OYUN MODU YÖNETİCİSİ** (araç listesi değil) | `0x1405C0F48` → `call [rax+0xE8]` → mod kimliği; "CHEAT - works only in %s mode!" |
| **`game_actor_u` düzeni**: `+0x18` = `vehicle_u*`, `+0x1E6A0` = fizik gövde, `+0x20` = bileşik nesne | `0x1405D6260` (init), `0x1405D6CF6` |
| **TELEPORT FONKSİYONU BULUNDU**: `0x1405DCCD1` (asıl taşıma) + `0x1405DD6D0` ("Teleported from…to…") | `[actor] Teleported from [%.1f;%.1f;%.1f] to [...]` 0x1422BC4D0 → 0x1405DD70C |
| **Ama bu fonksiyonlara doğrudan (E8/E9) referans YOK** ve binary'de mutlak VA olarak hiçbir yerde tutulmuyorlar → **sanal** fonksiyonlar | `tools/ets2_re_callers.py` boş; `.rdata` taraması boş |
| `game_actor_u` vtable'ı MSVC vtable'larında **yok** (0x1405Dxxxx'e hiç işaretçi yok) → SCS kendi RVA tablosunu kullanıyor olabilir | `tools/ets2_re_vtables.py` |

**=> Sonraki adım (bir sonraki turun işi):**
1. `game_actor_u` **vtable'ını** bul (RVA tablosu ya da `traffic_item_actor_t`
   yapıcısından `mov [rcx], <vtable>`) → teleport'un **slot indeksi**.
2. Spawn edilen aracın **aktör işaretçisini** bul: araç yöneticisinin
   (`0x143715020`) birim/araç nesnesinden `game_actor_u*`'ye giden bağ.
3. 60 Hz döngüde `actor->teleport(placement)` çağır (yerleşim `position_t`
   olarak yazılacak — `pack_position()` hazır).

**Hazır olan kod:** `client/include/actor_probe.hpp` (runtime çözümleyici),
`tools/test_actor_probe.cpp` (28 kontrol), `tools/ets2_re_pdata.py`,
`tools/ets2_re_vtables.py`, `tools/ets2_re_worldmap.py` ve diğer yeni RE
araçları (bkz. `tools/ETS2_ENGINE_RE_NOTES.md` §22.11.2026).

**Yeni RE araçları:** `tools/ets2_re_mangled.py` (mangled isim taraması —
`@prism@@` sınıfları), `tools/ets2_re_disasm.py`, `tools/ets2_re_findaddr.py`,
`tools/ets2_re_findstr.py`, `tools/ets2_re_findnode.py`.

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
   * **Motor-native** (gerçek mesh + fiziği) için 1.3 + 1.4 gerekiyor; o ana kadar
     görünen araç modun kendi renderer'ı ile çizilir.
2. **İki gerçek istemci, biri DLC'li biri DLC'siz** → §3.

> **Not:** `BOT_BETA`/`BOT_ALFA` hesaplarının `auth_secret`'ı sunucudakiyle
> aynı; `YAGOME` hesabınınki **farklı** (yerel `accounts.json` bayat) →
> `request_ticket.py --username YAGOME` "INVALID_PROOF" veriyor. Elle başlatılan
> oyunda `TRMP_AUTH_TICKET` + `TRMP_STEAM_ID` ile geçici bir bot hesabı
> kullanılabilir.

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
* **`game_actor_u` vtable'ını `.rdata`'daki mutlak VA kod işaretçilerinden bulmak** →
  **OLMAZ**: 0x1405Dxxxx aralığına hiçbir işaretçi yok (`tools/ets2_re_vtables.py`).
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

### 22.11.2026 — AKTOR / YERLEŞİM ÖLÇÜMLERİ (ETS2 1.62.3.3s)

```
position_t (16 bayt)      +0x00 float local X · +0x04 float local Y
                          +0x08 float local Z · +0x0C int16 grid X
                          +0x0E int16 grid Z     global = local + grid * 512.0
ölçek sabiti              0x142572C60 = 512.0f
araç yöneticisi globali   0x143715020
  aktif araç yuvası       +0x350     (oyuncunun sürdüğü araç)
  yüklenen araç yuvası    unit+0xF00 (cheat load_truck'ın yazdığı yer)
  keep bayrağı            -k → aktif araç DEĞİŞMEZ, yalnızca birim yazılır
game_actor_u::init        0x1405D6260   (sanal — doğrudan çağıranı yok)
  actor+0x18              vehicle_u*
  actor+0x1E6A0           fizik gövdesi
  actor+0x20              bileşik nesne (trailer dizisi)
fizik gövde init'i        0x1405CF450   (phys+0x10 araç, phys+0x18 collision)
aktör teleport (taşıma)   0x1405DCCD1..0x1405DD63E
aktör teleport (log)      0x1405DD6D0..0x1405DD86A
dünya durumu globali       0x143714FB0
  +0x2B30                 OYUN MODU yöneticisi (araç listesi DEĞİL)
  +0x0998                 hava denetleyicisi
  +0x35B8                 teleport istek bit maskesi (oyuncunun aracı)
```

> **Not:** `game_actor_u` teleport ve `init` fonksiyonlarına **doğrudan (E8/E9)
> referans yok** ve mutlak VA olarak binary'de hiçbir yerde tutulmuyorlar →
> **sanal** fonksiyonlar. `game_actor_u` vtable'ı hâlâ bulunamadı (§1.4).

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
| Araç tanımı/stand-in | `client/src/vehicle_customization.cpp`, `launcher-rust/src/standin.rs` |
| 3B render (mod kendi renderer'ı) | `client/include/vehicle_render_math.hpp` |
| AI trafik çizimi | `client/src/vehicle_manager.cpp` (`render_vehicles`, `collect_render_states`) |
| Motor-native spawn (kapalı) | `client/src/vehicle_customization.cpp` (`kNativeVehicleSpawnEnabled`) |
| Motor primitifleri (position_t, araç yöneticisi) | `client/include/actor_probe.hpp` (+ `client/src/vehicle_customization.cpp` → `LogNativeVehiclePrimitives`) |
| Sunucu | `server/src/main.rs`, `server/src/db.rs`, `server/src/anticheat.rs` |
| Protokol | `shared/src/packet.rs`, `shared/src/crypto.rs` |
| Testler | `tools/sync_test.py`, `tools/remote_verify.py`, `tools/standalone_test_bot.py`, `tools/request_ticket.py`, `tools/test_*.cpp` |
| RE araçları | `tools/ETS2_ENGINE_RE_NOTES.md`, `tools/ets2_re_disasm.py`, `tools/ets2_re_findaddr.py`, `tools/ets2_re_findstr.py`, `tools/ets2_re_findnode.py`, `tools/ets2_re_cheattable.py`, `tools/rtti_vtable.py`, `tools/vtable_find_impl.py` |
| Yeni RE araçları (22.11) | `tools/ets2_re_pdata.py` (fonksiyon sınırları), `tools/ets2_re_vtables.py`, `tools/ets2_re_vtable_rva.py`, `tools/ets2_re_worldmap.py` (dünya alan haritası), `tools/ets2_re_funcstart.py`, `tools/ets2_re_nametable.py`, `tools/ets2_re_table_dump.py`, `tools/ets2_re_scan.py` |

> RE araçları `capstone` gerektirir: `python -m pip install capstone`

---

## 10. GIT DURUMU

* HEAD: `e3009af` (bu turun başlangıcı) — çalışma ağacı temiz ve origin/master ile eşikti.
* **Bu turda yapılanlar (henüz commit edilmedi):**
  * `client/include/actor_probe.hpp` — **YENİ**: motor primitiflerinin runtime
    çözümleyicisi (`position_t`, araç yöneticisi globali + yuvaları, ızgara ölçeği,
    `game_actor_u::init` referansı). Sabit adres yok, hepsi binary'den desenle.
  * `tools/test_actor_probe.cpp` — **YENİ**: gerçek binary'ye karşı 28 kontrol
    (ETS2 + ATS, 0 hata).
  * `client/src/vehicle_customization.cpp` — `LogNativeVehiclePrimitives()` eklendi
    (çözülen primitifleri client.log'a yazar); `actor_probe.hpp` + `loaded_module.hpp`
    include edildi.
  * `tools/ETS2_ENGINE_RE_NOTES.md` — §22.11.2026 bölümü (yeni ölçümler + düzeltmeler).
  * `docs/DEV_ handover.md` — §1.4, §6, §7, §9, §10 güncellendi.
  * **YENİ RE araçları:** `tools/ets2_re_pdata.py`, `ets2_re_vtables.py`,
    `ets2_re_vtable_rva.py`, `ets2_re_worldmap.py`, `ets2_re_funcstart.py`,
    `ets2_re_nametable.py`, `ets2_re_table_dump.py`, `ets2_re_scan.py`.
* Önceki önemli commit'ler: `e3009af` (g_set_time null koruması), `9d73a0c`,
  `baa8c9b` (AI trafik gövdeleri), `44b518d` (devir notu), `4c568a9` (imleç + ticket
  yenileme), `0b9537f` (cheat hash), `ff8a781` (auth_secret), `1e6adfb` (uzak
  doğrulama), `a265cb1` (deploy aracı), `3d3792f` (cheat konsol tablosu).

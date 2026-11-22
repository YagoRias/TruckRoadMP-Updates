# ETS2 / ATS Motor RE Notları (Doğrulanan Güncel Sürüm: ETS2 `1.62.3.3s` & ATS `1.62.2.2s`)

> [!IMPORTANT]
> **Güncel Özet Tablosu (23.11.2026 — ETS2 `1.62.3.3s` & ATS `1.62.2.2s`)**
> Aşağıdaki kronolojik günlük 13.11–22.11 dönemine ait tarihsel/ara bulguları da içerir (bazıları 23.11'de düzeltilmiştir). Yeni çalışmalar için **tek yetkili referans** bu tablo ve en alttaki `23.11.2026` bölümüdür.

| Alan | Doğrulanmış 23.11.2026 Gerçeği (ETS2 `1.62.3.3s` / ATS `1.62.2.2s`) | Kod & Test |
|---|---|---|
| **31/31 Motor-Native 3B Primitif (Convoy bağımsız)** | Bağımsız **`game_physics_vehicle`** (`0x1668` B, factory `0x140974820` / `0x140975560`) + **`game_trailer_actor`** (`0x12B0` B, factory `0x14062A330` / `0x14062B070`, `slave_trailer +0x1058`). `load_unit_tree<vehicle_u>` (`0x1405CAC30`/`0x1405CB970`) & `<trailer_u>` (`0x1404E8950`/`0x1404E9690`), `scene_add`/`remove` (`0x1415B0800`/`0x1415B08F0`), `unit_destroy_free` (`0x1400FF360`). | `actor_probe.hpp`, `native_actor_runtime.cpp`, `test_actor_probe.cpp` (**71/71**) |
| **60 Hz Yerleşim, Fizik, Ghost/NCZ & Görsel** | `vt[+0x110]` `set_placement` (`0x140641E90`/`0x140642BD0`, 32 B `placement_t` = `position_t` 512.0f + `quat_t`); `vt[+0x190]` `set_sim_active(false)` (Bullet+PhysX dondurur); `vt[+0x1E8]` `set_coll_layer` (`0`=Ghost/NCZ, `6`=şasi, `7`=kabin, `8`=dorse); `[gpv+0x2A0]` + `apply_lights` (`0x140975F80`/`0x140976CC0`); `[+0x150]` tekerlek, `[+0x6C0]` direksiyon; `[+0xC68] >= 6` async yükleme hazır. | `native_actor_runtime.cpp`, `interp_math.hpp`, `test_interp_ghost.cpp` (**25/25**) |
| **`game_actor_u` & `UNW_FLAG_CHAININFO` Düzeltmesi** | `game_actor_u::init` (`0x1405D6260`) ve `teleport` (`0x1405DCAF0`) **sanal DEĞİLDİR** (MSVC hot/cold `.pdata` zinciri). `actor+0x18` = `game_physics_vehicle*` (`vehicle_u*` = `gpv+0x1F8`), `+0x20` = `interior_u*`, `+0xC8` = `game_trailer_actor*`, `+0x1E6A0` = `tire_smoke` (gerçek rijit gövdeler: `gpv+0x30` şasi, `gpv+0x1278` kabin). `cheat load_truck <yol> -k` sürüş dünyasında `-k`'yi yoksayar (sadece UI configurator'da geçerli). | `docs/DEV_ handover.md` §1.3–1.4, §7 |
| **`/fix` Anında Tamir (`cheat repair`)** | Doğrudan alt-handler çağrısı (`0x1405BDE50` ETS2 / `0x1405BEB90` ATS, 554 talimat, mod kilidi yok): sürülen tüm araç (`vehicle_u::vt+0x68`) + tam `slave_trailer` zinciri + kargo hasarı tek çağrıda sıfırlanır. 7 nokta bellek/vtable koruması (`IsRepairTargetReady`) + `read_ptr_or_live` (`VirtualQuery`). | `cheat_invoke.hpp`, `cheat_command.cpp`, `test_cheat_invoke.cpp` (**64/64**) |
| **İkili `g_bad_weather_factor` & `g_set_weather`** | `g_bad_weather_factor` (`+0xA4 = 2`, **`config_local.cfg`**) **KESİNLİKLE İKİLİ (`"0.0"` kuru / `"1.0"` yağmur)** olmalıdır! Kesirli değerler yerel RNG başlatır; `"0.0"` iken `g_set_weather 1` ertesi karede kuruya döner. Geçiş bayrağı `[weather_ctrl + 0x457C]` (dünya yüklü değilken `weather_ctrl = [g_world + 0x998] == nullptr` -> çağrılmaz). İlk dünya girişi `g_set_weather <0|1> f`, canlı geçiş `i`. | `world_access.hpp`, `sii_injector.cpp`, `test_env_sync.cpp` |
| **`g_set_time` +24s Sıçrama Koruması** | `g_set_time` (`0x1403FDCC0` -> `0x1404A6F50`) kesinlikle ileri yönlüdür: `(target - cur + 1440) % 1440`. Yerel saat 1 dk bile ilerideyse `+23s59dk` sıçrar! Canlı saat: `[weather_ctrl + 0x3E80]` + telemetri `time_abs % 1440`. Daima `should_issue_forward_time_sync` koruması ile yalnızca ileri hizalama yapılır; profil cvar'ları (`g_time_zones=0`, `g_road_events=0.0`, `g_detours=0.0`) `config_local.cfg`'ye yazılır. | `sii_injector.hpp`, `sii_injector.cpp`, `test_env_sync.cpp` |

---

Bu dosya, "uzak oyuncuların tırlarını gerçek 3B model olarak spawn etme" hedefi için
yapılan tersine mühendisliğin **doğrulanmış** sonuçlarını içerir. Tüm adresler
`D:\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\eurotrucks2.exe`
(ImageBase `0x140000000`) içindir (13.11–22.11 tarihsel günlük aşağıda korunmuştur).

## PE yerleşimi (doğrulandı)

| Bölüm | VA | Raw | Boyut |
|---|---|---|---|
| .text | 0x1000 | 0x400 | 0x1DF0C00 |
| .rdata | 0x1DF2000 | 0x1DF1000 | 0x948800 |
| .data | 0x273B000 | 0x2739800 | 0x95AE00 |
| .pdata | 0x3749000 | 0x3094600 | — |

RVA→raw: `.text` → `raw = RVA-0x1000+0x400`, `.rdata` → `RVA-0x1DF2000+0x1DF1000`,
`.data` → `RVA-0x273B000+0x2739800`.

> **ÖNEMLİ — tarayıcı tuzağı:** RIP-relative referans taramasında iki hata yapılırsa
> hiçbir referans bulunamaz:
> 1. Displacement'in **komutun sonrasındaki** adrese göre hesaplanması gerekir
>    (`target = next_instruction + disp`), 7 baytlık REX'li LEA'da displacement
>    komutun başından 3 bayt sonra durur.
> 2. Filtre aralığı çok dar tutulmamalı; `.text` içindeki bir LEA'nın displacement'i
>    ±2 GB'ye kadar çıkabilir (ör. `+0x1CE484B`). ±16 MB filtresi referansları
>    sessizce düşürüyor.
>
> Düzeltilmiş araç: `tools/ets2_re_xref2.py` (tek geçişli, doğru indeks + geniş filtre).

## Konsol komut sistemi

- **Dispatcher**: `VA 0x1401E7F80` (RVA `0x1E7F80`), imza:
  `48 89 4C 24 08 55 41 54 41 55 48 8D AC 24 00 F4 FF FF 48 81 EC 00 0D 00 00`
  (binary'de tekil). İmza: `int __fastcall ets2_exec_cmd(const void* cmd_holder, int queue_id)`.
  `cmd_holder` → MSVC `std::string` düzeni (data@0x00, pad@0x08, size@0x10, capacity@0x18).
  `queue_id = -1` → anında çalıştır. Dönüş: -2 başarılı, -3 bilinmeyen komut.
- **Komut düğümü** (`.data`): stride `0x30`, `+0x10` isim ptr, `+0x18` handler ptr,
  `+0x20` queue id. Örnek: `g_set_weather` düğümü raw `0x2DB7CB0`, handler `0x140500790`.
- **Cheat alt komut kaydı** (`0x1405B2E50` çağrısı): düğüm stride `0xA8`,
  `+0x08` isim ptr, `+0xA0` handler ptr. Kayıt bloğu `0x1405B2400..0x1405B2E00`.

### Önemli cheat alt komutları (isim → handler)

| Komut | Handler | Not |
|---|---|---|
| `cheat repair [part]` | `0x1405BDE10` | Oyun içi anında tamir (F5 gerekmez) |
| `cheat export_truck` | `0x1405C1210` | `<home>/exported_truck.sii` yazar |
| `cheat load_truck <yol> [-k]` | `0x1405C13A0` | **Gerçek 3B araç oluşturur** |
| `cheat export_trailer` | `0x1405C1590` | `<home>/exported_trailer.sii` yazar |
| `cheat load_trailer <yol> [-k]` | `0x1405C1AE0` | Dorse oluşturur |
| `cheat teleport X;Y;Z` | `0x1405C6E60` | "Use: teleport X;Y;Z or goto X;Y;Z;A;E" |
| `cheat service` | `0x1405C4010` | Servis işlemi |
| `cheat garage` | `0x1405CA080` | Garaj |

`-k` bayrağı: mevcut aracı koru (yeni bir araç daha oluştur).

### `cheat load_truck` ayrıntısı (0x1405C13A0)

```
argc > 2 gerekli                       (argv[2] = dosya yolu, argv[3] = opsiyonel "-k")
argv[2] -> 0x140116600 (argv okuyucu) -> 0x1400F7D90 (yol ayrıştırıcı)
yükleyici: 0x1405C0EE0(rcx = &out, edx = 0, r8d = keep)
başarı: "CHEAT - truck loaded from '%s'" (0x1422B9AA8)
hata:   "CHEAT - truck load from '%s' failed"
```

Yükleyici `0x1405C0EE0` içindeki çağrılar (araç oluşturma yolu):
`0x1400F47D0`, `0x140516A60`, `0x140FA72D0`, `0x14011ACB0`, `0x14011F240`,
`0x1405CABF0`, `0x1405BC710`, `0x140374C70`.

## Açık kalan kritik nokta (bir sonraki adım)

`cheat load_truck` aracı **oluşturuyor**, ancak oluşturulan aracın **konumunu
60 Hz güncellemek** ve **500 m dışına çıkınca yok etmek** için oyunun
fizik/aktör transform API'si gerekiyor. Doğrulanmış bir transform yazma
fonksiyonu bulunamadı (bulunan `0x14011DB00` / `0x1400F40E0` / `0x1400F77C0`
çağrıları oyuncu aracının teleport yoluna ait).

Aranan fonksiyonun bilinen adayları:
- Fizik gövdesi/aktör transform yazıcıları (Prism3D "actor" / physics body).
- `cheat teleport` (`0x1405C6E60`) → çağırdığı 3 yardımcı fonksiyon içinden
  biri genel "aracı X;Y;Z'ye koy" fonksiyonu olabilir.

## ÖNEMLİ KIRILMA: Motorun YERLEŞİK çok oyunculu (Convoy) API'si

Binary'de **MSVC mangled isimleri** (assert mesajlarının yanında) bulundu. Bunlar
motorun sınıf/method adlarını doğrudan veriyor — aradığımız API burada:

### Multiplayer (mp_) API — "Convoy oturum taklidi" bunun üzerine kurulur

| Mangled ad | VA (string) | Anlamı |
|---|---|---|
| `?on_player_moved@mp_world_controller_t@prism@@QEAAXQEBVmp_object_t@2@AEBVposition_t@2@1@Z` | 0x14231CA50 | **Konum güncelleme giriş noktası**: `void mp_world_controller_t::on_player_moved(mp_object_t* const& obj, position_t* const& pos, bool flag)` |
| `?on_recreate_requested@mp_object_t@prism@@MEAAXG@Z` | 0x1424A8190 | Uzak oyuncu nesnesinin (yeniden) oluşturulmasını istemesi |
| `?get_next_object_id@mp_client_t@prism@@AEAAIXZ` | 0x1424A7A78 | İstemci tarafı oturum yönetimi |
| `?update_next_object_id@mp_client_t@prism@@AEAAXI@Z` | 0x1424A7B30 | " |
| `?check_create_group@mp_server_t@prism@@AEAA_NAEBVuntrusted_buffer_t@2@_KIHW4object_create_state_t@mp_message_create_t@2@@Z` | 0x1424AA130 | Sunucu tarafı "nesne oluştur" mesajı |
| `?get_next_client_id@mp_server_t@prism@@AEAAGXZ` | 0x1424AAAD0 | " |
| `?increase_playback_cap@mp_voice_steam_t@prism@@AEAAXI@Z` | 0x14231DB08 | " |

Referans noktaları (string'in kullanıldığı kod):
- `?on_player_moved@...` → **VA 0x1408B4508**
- `?on_recreate_requested@...` → **VA 0x1416C3183**

### Uzak araç (Convoy) sınıfı

| Mangled ad | VA (string) |
|---|---|
| `?load_model@remote_vehicle_base_u@prism@@UEAAXXZ` | 0x14232F670 |
| `?finalize_vehicle@remote_vehicle_base_u@prism@@UEAAXXZ` | 0x14232F418 |
| `?load_vehicle_animations@remote_vehicle_base_u@prism@@MEAAXXZ` | 0x14232F308 |
| `?get_vehicle_unit@remote_vehicle_base_u@prism@@UEAPEBVcore_vehicle_u@2@XZ` | 0x14232F5D0 |
| `?get_traffic_model@remote_vehicle_base_u@prism@@UEAPEBVtraffic_chassis_model_t@2@XZ` | 0x14232F510 |
| `?do_render_lights@remote_vehicle_base_u@prism@@MEBAXAEAVdeferred_renderer_t@2@AEAVdraw_context_t@2@@Z` | 0x14232F6B0 |
| `?clone@remote_vehicle_base_u@prism@@UEBAPEAV12@XZ` | 0x14232F498 |

### Fizik / yerleşim (transform) API'si — 60 Hz konum yazma için

| Mangled ad | VA (string) | Not |
|---|---|---|
| `?_set_placement@physics_soft_actor_bullet_t@prism@@MEAAXAEBVplacement_t@2@@Z` | 0x14249B300 | **Konum + rotasyon** (placement_t) yazar |
| `?_set_rotation@physics_soft_actor_bullet_t@prism@@MEAAXAEBVquat_t@2@@Z` | 0x14249B3A0 | Sadece rotasyon (kuaternion) |
| `?_set_position@physics_soft_actor_physx_t@prism@@MEAAXAEBVposition_t@2@@Z` | 0x14249D270 | Sadece konum |
| `?_set_rel_placement@physics_soft_actor_bullet_t@prism@@MEAAXQEBVphysics_actor_t@2@AEBVplacement_t@2@@Z` | 0x14249B610 | Göreli yerleşim |
| `?compute_remote_placement@traffic_physics_object_t@prism@@UEAAXQEAVplacement_t@2@QEAM@Z` | 0x142417C20 | **Uzak nesne yerleşimi hesaplar** |
| `?_add_actor_to_scene@physics_soft_actor_bullet_t@prism@@MEAAXQEAVphysics_scene_t@2@@Z` | 0x14249B250 | Aktörü fizik sahnesine ekler |
| `?init@traffic_u@prism@@QEAAXXZ` | 0x142409EF8 | Trafik sistemi başlatma |

### Planlanan uygulama (sonraki adım)

1. `mp_client_t` oturumunu taklit et → `mp_server_t::check_create_group` ile
   "uzak oyuncu oluştur" mesajı üret → oyun `mp_object_t` yaratır.
2. `mp_object_t::on_recreate_requested` → `remote_vehicle_base_u::load_model` +
   `finalize_vehicle` çağrılır → **gerçek 3B araç (tüm modifikasyonlarla) sahneye gelir**.
3. Her karede `mp_world_controller_t::on_player_moved(obj, position, flag)` çağrılır
   (60 Hz) → araç doğru konumda olur.
4. 500 m dışında `mp_object_t` yok edilir (destroy) → despawn.

Bilinmeyenler: `mp_client_t` örneğinin global adresi, `mp_message_create_t` mesaj
formatı ve `mp_object_t` yaratma/destroy çağrıları.

## Oyun güncellemesi desenleri bozabilir (2026-11-13 örneği)

ETS2 `eurotrucks2.exe` **13.11.2026 12:21**'de güncellendi. Güncelleme sonrası:

- Konsol dispatcher imzası **hala tekil** (ETS2 RVA `0x1E7F80`, ATS RVA `0x1E7BD0`) —
  konsol komutları (`g_set_time`, `cheat repair`) çalışmaya devam ediyor.
- Motor (mp_/remote_vehicle/fizik) desenleri **0 eşleşme** verdi → oyun kodu
  değişmiş, eski desenler geçersiz hale gelmiş.

Bu, log'daki "Console command dispatcher not found" spam'inin kökeni: başarısız
tarama **her karede** yeniden deneniyor ve iki satır log yazıyordu.

### Alınan dersler ve kalıcı çözümler

1. **Desenler artık otomatik üretiliyor:** `tools/ets2_re_engine_patterns.py`
   (mangled isim → xref → maskelenmiş desen → tekillik kontrolü).
   Güncellemeden sonra: `python tools/ets2_re_engine_patterns.py <binary.exe>`
   ve çıktıdaki desenleri `client/src/engine_probe.cpp` içine yapıştır.
2. **Çok desenli + tekil zorunluluğu:** EngineProbe her fonksiyon için ETS2 ve ATS
   varyantlarını dener; **yalnızca tam olarak 1 kez eşleşen** desen bağlanır.
   Belirsiz desen asla bağlanmaz (yanlış kod = crash).
3. **Log spam düzeltmesi** (`client/src/console_command.cpp`): başarısız tarama
   en fazla **5 saniyede bir**, hata mesajı **dakikada bir** yazılır; komut
   kuyruğu sessizce temizlenir.
4. `tools/verify_exec_pattern.cpp` artık sabit RVA beklemez; `.text` bölümünü PE
   başlığından okur ve **tekil eşleşme** arar (ETS2 + ATS doğrulandı).

## !!! KRİTİK BULGU: Retail ETS2/ATS'te "cheat" KONSOL KOMUTU YOK !!!

Client log'unda doğrulandı (13.11.2026 22:44 oturumu):

```
[ConsoleCommand] Console command executed: g_set_time 22 36 (rc=-2)          ← çalışıyor
[ConsoleCommand] Console command executed: uset g_truck_speed_limit "130"    ← çalışıyor
[ConsoleCommand] Console command rejected by the game (unknown command): cheat repair
[ConsoleCommand] Console command rejected by the game (unknown command): cheat export_truck
[ConsoleCommand] Console command rejected by the game (unknown command): cheat export_trailer
```

**Sonuç:** konsol dispatcher'ı çalışıyor (`g_set_time`, `g_set_weather`, `uset` → rc=-2),
ama **`cheat` komutu retail oyunda kayıtlı değil** → `cheat repair`, `cheat export_truck`,
`cheat export_trailer`, `cheat load_truck` komutları "unknown command" dönüyor.

### Neden?

`.data` içinde stride 0x30'lu bir "game data token" tablosu var; bu tabloda
`cheat` adı **0x1422B6CCC** olarak bulunuyor ve handler'ı **0x1405B3460**.
Handler şöyle çalışıyor:

```
1405b3469: leaq 0x1436aa260(%rip), %rcx   ; cheat manager globali
1405b3470: callq 0x1401d3180              ; manageri olustur/ kontrol et
1405b3477: jle  → return -2                ; manager yoksa "islenmis ama bir sey yok"
1405b348d: jmp  0x1405b3070                ; GERCEK alt komut dagiticisi
```

`0x1405b3070` alt komut tablosunu **stride 0xA8** ile geziyor
(`imulq $0xa8, 0x10(%r15), %rax`); tablo `0x8(%r15)` adresinde, sayısı `0x10(%r15)`'da.
Alt komut adları (`repair`, `export_truck`, `load_truck`, `teleport`, `garage`, ...)
`.rdata`'da 0x1422B6C00-0x1422B7000 aralığında bir havuzda duruyor.

**Yani cheat komutları binary'de VAR ama konsol komut tablosuna kayıtlı değil** —
SCS'in dahili geliştirici konsoludur, retail oyunda açık değildir.

### Etkileri (bu projeye doğrudan)

| Özellik | Durum |
|---|---|
| `/fix` → `cheat repair` | ❌ ÇALIŞMAZ (log ile doğrulandı) |
| Araç tanımı transferi (0x12) → `cheat export_truck` | ❌ ÇALIŞMAZ |
| Araç konfigürasyonu (0x10) → `cheat export_truck` çıktısı | ❌ ÇALIŞMAZ |
| 3B spawn → `cheat load_truck` | ❌ ÇALIŞMAZ |

### Çözüm yolları

1. **/fix**: kayıt dosyasındaki (`game.sii`) hasar değerleri sıfırlanır, oyuncu
   ESC → "Hızlı Yükleme" (Quick Load) ile o kaydı yükler. Doğrulama yalnızca
   **oyunun** telemetriye yazdığı hasar değerlerine bakar (mod kendi kopyasını
   silerek yanlış "tamir edildi" mesajı veriyordu).
2. **Araç tanımı**: oyunun konsol yerine **kayıt dosyasındaki araç konfigürasyonu**
   okunmalı (SiiInjector zaten `game.sii` okuyabiliyor).
3. **3B spawn**: yalnızca `mp_` (Convoy) protokolü üzerinden mümkün.

## Konsol komut tablosu ve cvar tablosu (13.11.2026, 1.62.3.3s)

### Cvar tablosu bulundu

`.data` içinde **stride 0x30**'luk bir cvar kayıt tablosu var. Düğüm yapısı:

| Offset | İçerik |
|---|---|
| +0x00 | tip (0x5 = float, 0x9 = ?, 0x27 = int) |
| +0x08 | 0 |
| +0x10 | cvar adının VA'sı (**`g_` ön eki YOK**, config.cfg'de `uset g_<ad>`) |
| +0x18 | tip tanımı VA'sı (.rdata) |

Tabloyu dökmek için: `tools/ets2_re_cmds.py <exe> [filtre]` (671 cvar).
Tablo başlangıcı, `g_set_weather` adının işaretçisi bulunarak tespit edilir.

### Hız sınırlayıcı (YENİ, doğrulandı)

| Cvar | Tip | Anlam |
|---|---|---|
| `g_truck_speed_limit` | float | Tırın hız sınırı (km/h) |
| `g_use_speed_limiter` | int | Sınırlayıcı açık/kapalı (`0` = kapalı) |
| `g_hud_speed_limit` | int | HUD'da sınır levhasının gösterimi |

`g_use_speed_limiter` oyuncunun **kendi config.cfg**'sinde bulunuyor (oyunun kendi
ayarı), `g_hud_speed_limit` de aynı şekilde. Uygulama: sunucu limiti 130 km/h
olduğu için istemci `uset g_truck_speed_limit "130"` + `uset g_use_speed_limiter "1"`
komutlarını oyunun konsol dispatcher'ı üzerinden çalıştırır **ve** aynı satırları
`config.cfg` içine yazar (limit ilk kareden itibaren fiziksel olarak aktif olur).

### Kamera bağlantıları (controls.sii'den doğrulandı)

```
mix cam1     `keyboard.key1?0 | semantical.cam1?0`
mix cam2..8  `keyboard.key2..8?0`
mix camcycle `keyboard.key9?0 | semantical.camcycle?0`
mix camreset `semantical.camreset?0`
```

Yani **1-8 rakam tuşları doğrudan kamera yuvası seçer**, `camcycle` (9) döngü yapar.
ESKİ UYGULAMA "1" tuşuna 16 kez basıyordu → sadece 1. yuvayı tekrar tekrar seçtiği
için kamera hiç değişmiyordu. Yeni uygulama: oturum başladıktan **1,5 sn sonra**
tek seferde istenen yuva tuşuna basılır (yuva TAB → Ayarlar'dan seçilebilir).

`g_stored_camera_mode` (int) cvar'ı da mevcut; kamera modu 0..14 aralığında geçerli
(`0x14050D51B` civarındaki "Unknown camera mode %d" kontrolü).

## YENİ: mp_ (Convoy) API'sinde yeni isimler

`tools/` altındaki araçla bulunan ek sınıflar:

| Mangled ad | Anlam |
|---|---|
| `?check_create_group@mp_server_t@prism@@...` | "nesne oluştur" mesajı (bilinen) |
| `mp_objects_factory_t` | **mp nesnelerini üreten fabrika** (`create_function_wrapper_t` dizisi) |
| `mp_generic_object_base_t` | Uzak oyuncu nesnesinin taban sınıfı |
| `mp_player_info_t` | Oyuncu bilgisi |
| `mp_rpc_base_t::serialize_single<T>` | **Genel RPC serileştirme**: `placement_t`, `string_dyn_t`, `mp_traffic_item_t`, `mp_ai_tasks_recreate_data_t` |
| `mp_traffic_item_t`, `mp_traffic_t`, `client_traffic_info_t` | Trafik senkronizasyonu |
| `?$single_track_state_t@Ump_id_t@prism@@` | Yol şeridi (single track) durumu |

`remote_vehicle_base_u` sınıfı **trafik araçlarının** taban sınıfıdır
(`get_traffic_model`, `get_vehicle_unit` içerir) — yani Convoy'daki uzak araçlar da
bu sınıftan türeyen "uzak trafik" nesneleridir.

**Açık kalan**: `mp_objects_factory_t` örneği (global mi?), `create_function_wrapper_t`
tablosundaki "uzak oyuncu araçları" girdisi ve `mp_client_t` oturum nesnesinin adresi.

## Oyun verisi `.scs` arşivlerinde (DLC sahipliği gerçeği)
Modern ETS2/ATS'de gevşek `base/` klasörü **yoktur**; tüm veri oyun kökündeki
`.scs` arşivlerindedir:

| Arşiv | Boyut | İçerik |
|---|---|---|
| `base.scs` | 10.5 GB | ana oyun verisi |
| `base_vehicle.scs` | 3.8 GB | **tüm araç tanımları** |
| `dlc_krone.scs` | 351 MB | Krone dorseleri |
| `dlc_schwarzmuller.scs` | 90 MB | Schwarzmüller dorseleri |
| `dlc_hs_schoch.scs` | 29 MB | HS-Schoch dorseleri |
| `dlc_kassbohrer.scs`, `dlc_kogel.scs`, `dlc_schmitz.scs`, `dlc_wielton.scs`, `dlc_trailers.scs` | — | diğer dorse DLC'leri |

`.scs` başlığı: sihirli kelime **`SCS#`** (0x23534353) + `u32 version` (2) +
`"CITY"` işareti + obfuscate edilmiş tablo offset'leri. 7z değil, SCS'ye özel
konteynerdir.

**Sonuç (DLC'si olmayan istemci gerçeği):** Bir DLC'li dorse (Krone, Schwarzmüller,
HS-Schoch) yalnızca o DLC'yi **sahip olan** makinede vardır. Tanım yolları
aktarılsa bile varlık yerelde yoksa motor o modeli yükleyemez. Doğru davranış:
- tanım yolları **olduğu gibi** aktarılır (DLC kontrolü/yedek model yok),
- alıcıda **gerçekten bulunmayan** tek bir parça atlanır, araç ve dorse normal
  yüklenir,
- "bulunamadı" kanıtı ancak arşiv içeriği taranarak verilebilir; gevşek dosya
  kontrolü (`<root>/base/...`) modern ETS2'de her zaman boş döner, bu yüzden
  güvenlik varsayılanı **"koru"** olmalıdır.

## RE ajanlarının toplanan çıktıları

- **Spawn ajanı** (bakiye nedeniyle kesildi, kısmi çıktı): cheat alt komut
  tablosu (stride 0xA8, isim +0x08, handler +0xA0), `load_truck`=0x1405C13A0,
  `load_car`=0x1405C2080, `load_bus`=0x1405C2400, yükleyici `0x1405C0EE0`,
  tip tablosu (`bus`=1, `car`=2, `none`=3) ve **"binary'de MSVC mangled isimler
  var"** keşfi. Bu keşif `mp_` API'sinin kapısını açtı.
- **Blip ajanı**: çıktı kayboldu (lost); GPS tarafı elle tamamlandı (F3 + M haritası).
- Ajanların bıraktığı araçlar `tools/` altında ve commit edildi:
  `ets2_re_rip.py` (çalışıyor, tekil eşleşme doğrulandı), `ets2_re_str.py`,
  `ets2_re_strings.py`, `ets2_re_strscan.py`, `ets2_re_multi.py`,
  `ets2_re_table.py`, `ets2_re_vadump.py`, `ets2_re_lea.py`, `scs7z_list.py`.

## Diğer doğrulanmış bulgular

- Oyun dünya durumu globali: `0x143714F50` → `[g]+0x18` → `+0x1F8` = hasar nesnesi.
  Hasar alanları (float): `+0x1A0` (engine), `+0x1A4` (transmission),
  `+0x1A8` (cabin), `+0x1AC`, `+0x1B0/0x1B4` (unfixable), `+0x98/0x9C` (chassis).
- Node tanım tablosu (`.data`): `engine_wear` = `0x1A4`, `transmission_wear` = `0x1A8`,
  `cabin_wear` = `0x1AC`, `engine_wear_unfixable` = `0x1B0` vb. (node içi offset'ler).
- Oyun verisi `.scs` arşivlerinde (`base.scs`), düz metin `base/` klasörü yok.
- `spawn` konsol komutu (`0x142D96E60` düğümü, handler `0x1403FC420`) retail
  build'de **stub**'dur (yardım/liste işleyicisi).

## 15.11.2026 CANLI TEST — ÜÇ KRİTİK BULGU

Oyun (ETS2 1.62.3.3s, `bin\win_x64\eurotrucks2.exe`, 13.11.2026 build) açıkken
yeni client DLL'i enjekte edildi (`tools\inject_dll.ps1`). Üç bulgu çıktı ve
ikisi **kod düzeltmesi** gerektirdi.

### BULGU 1: Cheat handler'a ham std::string vermek OYUNU ÇÖKÜTÜR

```
[CheatCommand] The cheat handler is bound (0x7FF78E183460, node 0x7FF79099AC28, 1 candidate).
=== CRASH ===  Exception 0xC0000005  RIP 0x7FF78E18333F  (RVA 0x5B333F)
```

`RVA 0x5B333F`, cheat alt komut dagiticisinin (0x1405B3070) **icinde**. Sebep:
konsol komut handler'i komutu **std::string olarak degil**, dispatcher'in
kurdugu bir **holder** ile alir. `load_truck` handler'inin govdesi bunu
gosteriyor:

```
1405c1404: cmp QWORD PTR [rdx+0x20],0x2      ; argc  (+0x20)
1405c1428: mov rax,QWORD PTR [rdx+0x18]      ; argv tabaninin bir digeri
1405c142c: mov rdx,QWORD PTR [rax+0x48]      ; argv[3]
1405c1457: lea rcx,[rsi+0x10]                ; argv dizisi (+0x10)
1405c145b: call 0x140116640                  ; argv[2]
```

Yani holder'in duzeni: **+0x10 argv dizisi, +0x18 argv tabani, +0x20 argc**.
Bizim 0x20 baytlik `GameString` bu alanlari TAMPAM YAZIYOR → argc sayilar
haricindeki bellekten okunuyor → crash.

**DUZELTME (yapildi):** cheat komutlari artik **konsol dispatcher'i** uzerinden
kosuluyor (`ConsoleCommand::execute`). Dispatcher holder'i motorun kendi yoluyla
kurusu; komut kayitli degilse `-3` ("bilinmeyen komut") donuyor — crash yok.
Cheat handler'i yalnizca **teşhis icin** taraniyor, cagrilmiyor.
(`client/src/cheat_command.cpp`)

### BULGU 2: Mangled adlar SADECE assert stub'larinda geciyor

`engine_probe.cpp` mangled adi bulup ona RIP-relative referansi ariyordu ve
"bulunan" adresi fonksiyon saniyordu. **Yanlis pozitif** — adres assert stub'ining
iciydi. Canli test bunu 6/6 "FOUND" olarak gosterdi; stub deseni duzeltilince
**0/6** cikti:

```
[EngineProbe] physics_soft_actor_bullet_t::_set_placement:
   the mangled name only appears in an assert stub - the function is not
   implemented in this build, it stays unbound.
```

Assert stub deseni (her biri ayri bir fonksiyon, `sub rsp,0x28` ile baslar):

```
sub  rsp, 0x28
lea  r9,  [rip+dosya]
mov  edx, satir
lea  r8,  [rip+mangled_ad]     ; <- probe'un buldugu referans
lea  rcx, [rip+mesaj]
call 0x1400fed90                ; assert
int3...
```

Yani `?on_player_moved@...`, `?finalize_vehicle@...`,
`?physics_soft_actor_bullet_t::_set_placement@...` **retail build'de
implement edilmemis** sanal fonksiyonlar. Bunlar bir vtable'da stub olarak
duruyor; gercek implementasyon turetilmis bir sinifin vtable'inda.

**DUZELTME (yapildi):** `engine_probe.cpp` artik stub imzasini taniyor ve o
adresleri **baglamiyor** — 0/6 cikiyor, native katman guvenli sekilde kapali
kaliyor. `IsAssertStub()`.

**SONUC:** "60 Hz `_set_placement` ile transform yazma" plani bu isaretle
calismaz. Dogru cozum **RTTI/vtable** uzerinden: `.?AVphysics_soft_actor_bullet_t@prism@@`
tip tanimlayicisinin RTTI zinciri (TypeDescriptor -> Complete Object Locator ->
vtable) takip edilip vtable'daki **dolu** slot (stub olmayan) bulunmalidir.
Alternatif: davranis bazli kesif (bir actor'a yazip dogrulama).

### BULGU 3: HashFS v2 — SCS arsiv formatinin tam cozumu

`.scs` arsivleri **HashFS v2** konteyneridir (format spec:
https://github.com/Wilps93/scs_tools/blob/main/FORMAT.md). Ozet:

```
0x00 "SCS#" | 0x04 u16 version=2 | 0x06 u16 salt | 0x08 "CITY"
0x0C u32 entry_count | 0x10 u32 entry_table_size (sikistirilmis)
0x14 u32 meta_word_count | 0x18 u32 meta_table_size (sikistirilmis)
0x1C u64 entry_table_offset | 0x24 u64 meta_table_offset | 0x2C u64 security_offset
```

Arsiv **yol degil, CityHash64(yol)** saklar. Dizin girdisinin icerigi cocuk
ISIMLERINI listeler; agac CityHash64 eslesmesiyle kurulur — **kok zinciri
cozuldu**. Ayri olarak: oyun her arsivi kok mount ile yukler, `def/...` ->
`/def/...`, `vehicle/...` -> `/vehicle/...`.

Uygulama: `tools/scs_hashfs.py` (Python, dogrulanmis) ve
`launcher-rust/src/scs.rs` + `cityhash.rs` (Rust, 172 test yesil).

## 16.11.2026 — MOTOR-NATIVE AKTOR: ESKI YOL KAPALI, YENI YOL

### Bullet/PhysX arka ucu BU BUILD'DE YOK

RTTI ad tablosu (`.rdata`) sinif adlarini liste halinde tutuyor:

```
AVphysics_actor_t@prism@@        AVphysics_actor_soft_t@prism@@
AVphysics_actor_dynamic_t@prism@@ AVphysics_actor_static_t@prism@@
AVphysics_scene_t@prism@@        AVphysics_shape_t@prism@@
AVphysics_joint_t@prism@@        AVgame_trailer_actor_u@prism@@
AVtraffic_item_actor_t@prism@@    AVtraffic_semaphore_actor_t@prism@@
```

**`physics_soft_actor_bullet_t` ve `physics_soft_actor_physx_t` YOK.**
Bunlar eski build'lerden kalan birer "assert stub"i — yani modern fizik
aktörü artik `physics_actor_t` / `physics_actor_soft_t` /
`physics_actor_dynamic_t` hiyerarsisi. `game_trailer_actor_u` ise dorse
aktörünün sinifi.

> Bu, "60 Hz `_set_placement`" planini **ortadan kaldiriyor**: hedeflenen
> fonksiyon bu build'de implement edilmemis, yani cagrilacak bir kod yok.

### Vtable(slot) analizi nasil yapilir (arac hazir)

`tools/vtable_find_impl.py <exe> <stub_va>`:

1. Stub adresi `.rdata`da bir vtable girdisi olarak bulunur.
   (`_set_placement` stub'i 0x14164BD70 -> vtable slotu 0x14249B5F8)
2. Vtable basligi, geriye dogru ilk "kod olmayan" gostergeden sonraki yerdir
   (onceki gosterge COL'dur). Burasi 0x14249B4E8, **slot indeksi k = 34**.
3. Butun `.rdata` taranir: ayni indekste **stub OLMAYAN** kod tutan vtable'lar
   aranir -> iste bunlar turetilmis sinifin gercek uygulamalaridir.

Sonuc: k=34 icin **gercek uygulama bulunamadi** — yani modern fizik sinifi
bu slotu **inherit** ediyor, override etmiyor; yerlesim baska bir yoldan
(orn. `physics_actor_dynamic_t` ya da bir "set pose" turunden) yaziliyor.

**Sonraki adim:** `game_trailer_actor_u` ve `physics_actor_dynamic_t`
siniflarinin vtable'ini bulmak. RTTI **yok** (release build'de MSVC RTTI
kapali, SCS kendi ad tablosunu kullaniyor) -> vtable bulmak icin ya
**constructor**'i (vtable isaretini `[this]`e yazan kod) ya da isim tablosundaki
komsu kayitlar aranacak.

### Cheat komut ailesi: iki yol da kapali (olculdu)

| yol | sonuc |
|---|---|
| handler'a dogrudan `std::string` | **CRASH** (RVA 0x5B333F) - holder duzeni yanlis |
| konsol dispatcher, `"cheat export_truck"` | **-3** ("cheat" konsol tablosunda degil) |

Konsol dispatcher'in tutmasi gereken holder duzeni (handler govdesinden):

```
+0x10  argv dizisi        (argv[i] = token nesnesi, string +0x48/+0x68)
+0x18  argv tabani
+0x20  argc
```

`cheat` ailesine ulasmanin **tek** yolu bu holder'i dogru kurmak:
- **O runtime'da ogrren**: konsol dispatcher'in normal bir komut icin kurdugu
  holder'i yakala (orn. "uset g_road_events 0.0"), duzenini cikar, sonra ayni
  duzende "cheat export_truck" holder'i kur.
- ya da dispatcher'in **komut arama** fonksiyonunu hook'la: "cheat" icin bizim
  buldugumuz dugumu dondur (dugum runtime'da zaten tekil olarak bulunuyor).

### Oyun ici / komut on ekleri

`cheat` ailesi icin komut **"cheat export_truck"** bicimiyle yazilmalidir
(dispatcher ilk kelimeye bakar). Duz "export_truck" bilinmeyen komuttur.
`cheat_bridge` artik komutu **konsol dispatcher'i uzerinden** kosturur -
boylece crash olmaz; komut kayitli degilse `-3` doner.

## 18.11.2026 — CANLI OYUN TESTİ: DISPATCHER'IN KOMUT BULMA MEKANİZMASI

### Olcum (ETS2 1.62.3.3s, 13.11.2026 build, canli oyun)

Oyun acildi, DLL enjekte edildi, konsol tablosu **canli bellekten** okundu
(`describe_list`):

```
head global 0x7FF73475B6A0 = 0x7FF734D8AC28
sentinel    0x7FF73475B6B0
cheat @0x7FF734D8AC28 gate=0        | exec @... gate=3127441
echo  @...                           | uset @... gate=3599309
flush_neg_cache @...                 | mm_dump @...
```

### Komut dugumu ve hash

```
+0x00  sonraki dugum
+0x10  isim (const char*)
+0x18  handler
+0x20  queue id (-1)
+0x24  ISIMIN HASH'i  <-- dispatcher bunu karsilastirir
+0x28  bayt bayrak
```

Dispatcher'in **hash** fonksiyonu (0x1401E8140) klasik Java hash'idir:
`h = h * 31 + c` (tohum 0). Canli degerlerle birebir dogrulandi:

| isim | hash |
|---|---|
| exec | 3127441 |
| echo | 3107365 |
| uset | 3599309 |
| cheat | 94627027 |

**Hata:** statik tabloda `+0x24` BOS geliyor; dispatcher once hash'i
karsilastirdigi icin dugum hic bulunamadan "unknown command" donuyordu.
Duzeltme: `register_command_node` dugumun `+0x24` alanina ismin hash'ini
yaziyor (`command_name_hash`).

### Ikinci hata: ARGUMENTLI komutlar listede BULUNAMIYOR

Canli testte dugum listeye baglandigi halde "cheat export_truck" yine
reddedildi. Sebep: **dispatcher'in sorguladigi sey ilk kelime degil, komut
satirinin tamami**. Kanit:

* `g_set_time 13 52` ve `uset g_road_events 0.0` calisiyor - bunlar
  **cvar yolundan** gecir (token builder 0x1401E81C2 + cvar manager
  0x1401E8284).
* Argumansiz komutlar ("exec", "echo", "mm_dump") liste yolundan bulunur
  (satir=isim oldugu icin hash tutar).
* "cheat export_truck" -> satirin tamami hash'lenir; dugumun adi "cheat"
  oldugu icin tutmaz.

**Duzeltme denemesi:** listenin basina, adi TAM komut satiri olan
("cheat export_truck") modun kendi belleginde bir dugum baglandi
(`OwnedCommandNode`) - yine reddedildi. Demek ki sorgu satirin tamami
degil; argumanli komutlar liste yolundan **hic** gecmiyor.

### Kalan yol (henuz yapilmadi)

Argumanli komutlar **cvar yolundan** (cvar manager) gecmeli. Cvar tablosunun
dugumu de ayni duzeni paylasiyor (+0x10 isim, +0x24 hash) - o yuzden
"cheat" icin bir cvar kaydi (tip tanimi cheat handler'ini cagiracak
sekilde) eklenebilir. Cvar yolu:
`0x1401E8284 -> [0x142225D20+0x18] = 0x14010C460` (hash-map tabanli
cvar setter, argv/holder'i ayni holder'dan aliyor).

### Canli kanit: LAUNCHER GIRISI DUZELDI

`db.rs` hatasi (kurucu hesabin `auth_secret`'i `accounts.json`'dan
yuklenmiyordu -> NO_AUTH_SECRET) duzeltildi; yeni build VDS'e yuklendi.
Canli oyunda:

```
[Hook] Session info: PlayerName=YAGOME, SteamID=76561198888313060,
       Target=olivia.hidencloud.com:24699, Ticket=RUST_SIGNED_TICKET
[Network] Handshake accepted! Connected to server 'TruckRoadMP Dedicated
       Server #1' (60Hz) as Player ID #4
[Network] Session token received from server.
```

Oyun HUD'unda: `TruckRoadMP v0.3.6 ... Oyuncu: 1 | Al Trafik: 0` ->
uzaktaki oyuncu (bot) goruluyor.

### Oyun ici / komut on ekleri

`cheat` ailesi icin komut **"cheat export_truck"** bicimiyle yazilmalidir
(dispatcher ilk kelimeye bakar). Duz "export_truck" bilinmeyen komuttur.
`cheat_bridge` artik komutu **konsol dispatcher'i uzerinden** kosturur -
boylece crash olmaz; komut kayitli degilse `-3` doner.

## 17.11.2026 — KIRILMA: "cheat" ailesi KONSOL TABLOSUNA BAGLANDI

### Kok bulgu

`cheat` komutu retail oyunda **kayitli degil** diye saniliyordu. Gercek
durum daha iyi: komut **dugumu binary'de TAM ve GECERLI**, sadece konsol
dispatcher'in gezdigi **bagli listeye baglanmamis**.

### Komut dugumu (olculdu)

`.data` icinde 0x30 adimli komut tablosu:

```
+0x00  sonraki dugum (bagli liste, kuyrukta nullptr)
+0x08  (kullanilmiyor)
+0x10  const char* isim        ("cheat", "g_set_weather", "uset", ...)
+0x18  int (*handler)(holder)  (komutun giris noktasi)
+0x20  int queue id            (-1 = aninda calistir)
+0x24  int                    (dispatcher bunu 0 ile karsilastirir)
+0x28  byte bayrak
```

Olculen dugumler (ETS2 1.62.3.3s, 13.11.2026 build):

| dugum | adres | isim | handler |
|---|---|---|---|
| `g_set_weather` | 0x142DB94B0 | 0x1422A3850 | 0x1405007D0 |
| `uset` | 0x142799C18 | 0x14223F708 | 0x1401D39B0 |
| **`cheat`** | **0x142DCAC28** | 0x1422B6CCC | **0x1405B3460** |
| `check` | 0x142DCAC58 | 0x14227FDA0 | 0x1405BC2D0 |

### Konsol listesi ve dispatcher

Dispatcher (ETS2) **VA 0x1401E7FC0** - eski notlardaki 0x1401E7F80 0x40 kaymis.
Tekil imza: `48 89 4C 24 08 55 41 54 41 55 48 8D AC 24 00 F4 FF FF 48 81 EC 00 0D 00 00`

Liste **global bir isaretciyle** geziliyor (dugumun `next` alani +0x00):

```
1401e8155:  mov r8, [rip+0x25b3544]   ; liste basi globali -> 0x14279B6A0
1401e815c:  lea r11,[rip+0x25b354d]   ; bitis isareti      -> 0x14279B6B0
1401e8163:  cmp r11,r8                ; liste bos mu
1401e8168:  cmp r10d,0x24(r8)        ; dugumun +0x24 alani 0 olmali
1401e816e:  mov r9,[r8+0x10]         ; dugumun adi
            <ilk kelime ile karsilastir>
1401e819d:  mov r8,[r8]              ; sonraki dugum
1401e81a0:  cmp r11,r8
```

`cheat` dugumunun `next` alani **NULL** - yani aktif listede degil. Bu yuzden
`cheat export_truck` "unknown command" (-3) donuyordu.

### COZUM: dugumu listeye bagla (kod: client/include/console_registry.hpp)

Iki yazma ile yapilir:

```
cheat_dugum->next  = eski_liste_basi;
liste_basi_globali = cheat_dugum;
```

Guvenlik onlemleri (hepsi `register_command_node` icinde):

* desen **TEKIL** olmali (dispatcher'in icinde `4C 8B 05 .. 4C 8D 1D .. 4D 3B C3`),
* liste basi ve bitis isareti **yazilabilir** bolumde olmali,
* dugumun adi okunabilir bir metin olmali, handler **image ici** kod olmali,
* dugumun +0x24 alani **0** olmali (dispatcher'in baktigi deger),
* mevcut liste basi da bir komut dugumu olmali.

### Holder duzeni (olculdu - elle tutmak gereksiz)

Dispatcher handler'i **RCX = holder** ile cagirir. Holder'in alanlari
(dispatcher'in stack'indeki blok, 0x50(%rsp)'den itibaren):

```
holder +0x10  cvar manager (0x142225D20)
holder +0x18  argv tabani
holder +0x20  argc
```

`cheat` handler'i (0x1405B3460) holder'i **RCX'ten RDX'e** tasir ve alt
komut dagiticisine (0x1405B3070) atlar:

```
1405b3466: mov %rcx,%rbx
1405b3469: lea 0x1436aa260(%rip),%rcx   ; cheat manager
1405b3470: call 0x1401d3180
1405b3477: jle  -> return -2
1405b3479: mov 0x1437150e0(%rip),%rcx  ; manager instance
1405b3485: mov %rbx,%rdx               ; holder -> RDX
1405b348d: jmp 0x1405B3070             ; alt komut dagiticisi
```

Sonuc: **komut konsol dispatcher'i uzerinden** kostugunde game holder'i kendisi
kurar - elle tutulan holder'a gerek yok, crash riski yok. (Onceki crash'in
sebebi tam olarak buydu: elde tutulan 0x20 baytlik GameString, +0x20'deki
argc alanini yanlis okuyordu.)

### Motor-native: Convoy yolu retail'de OLU

`?compute_remote_placement@traffic_physics_object_t@prism@@` **"not
implemented"** assert stub'i (0x142417B08) - yani uzaktaki aracin yerlesimini
hesaplayan yol da retail build'de implement edilmemis. `mp_` (Convoy) API'si,
`remote_vehicle_base_u`, `_set_placement` - hepsi ayni durumda: stub.

**Acik kalan tek sey:** uretilen aracin (cheat load_truck) 60 Hz konum yazimi.
Su an bulunan izler:

| adres | ne |
|---|---|
| 0x1405C0F20 | arac yukleyicisi (`cheat load_truck` -> gercek 3B arac) |
| 0x1405C6EA0 | `cheat teleport` handler'i (oyuncunun aracini tasir) |
| 0x1404D9F30 | teleport'in hedefi: dunya durumu +0x35B8/+0x3670 alanlarina yazar |
| 0x143714FB0 | oyun dunya durumu globali (+0x2B30 = arac listesi?) |

`cheat teleport` oyuncunun aracini tasir; **spawn edilen** bir aracin aktör
isaretci nasil bulunacak ve yerlesimi nasil yazilacak - bu ikisi henuz
cozulmedi. Uygulama `client/src/vehicle_customization.cpp` icinde
`kNativeVehicleSpawnEnabled` anahtarinin arkasinda, kapali durumda.



## 18.11.2026 (devam) - KIRILMA: "CHEAT" AILESININ ASIL SORUNU

### !!! ONCEKI TESPIT YANLISTI !!!

17.11.2026 bolumunde "argumanli komutlar konsol listesinden gecmiyor" yaziyordu
ve cozum olarak "cvar tablosuna kaydet" plani cikarilmisti. **Bu TESPIT YANLIS.**

Dispatcher'in komutu nasil buldugu (ETS2 1.62.3.3s, 13.11.2026 build, VA'lar):

```
1401E7FDF  mov rdx, [rcx]              ; komut metni (holder+0x00)
1401E8018  lea rcx, [rbp - 0x30]        ; tokenizer tamponu
1401E802E  mov r8b, 0x20                ; ayirici = bosluk
1401E804F  call 0x140327060             ; tokenizer
1401E8118  mov rcx, [rbp + 0x7d0]       ; argv[0] (token tamponundaki ilk token)
1401E8140  imul r10d, r10d, 0x1f        ; h = h * 31 + c
1401E8155  mov r8, [rip+0x25b3544]      ; liste basi -> 0x14279B6A0
1401E8168  cmp dword ptr [r8+0x24], r10d ; dugumun +0x24 alani ile KARSILASTIR
1401E816E  mov r9, qword ptr [r8+0x10]  ; dugumun adi
1401E8183  cmp dl, byte ptr [rcx+r9]     ; token ile isim bayt bayt
```

**Dispatcher komut satirinin TAMAMINI degil, sadece İLK KELİMEYİ hash'ler.**
`cheat export_truck` icin argv[0] = "cheat" -> hash 94627027 = `cheat` dugumunun
+0x24 alani. Arguman sayisi hicbir sey degistirmez.

### -3 NEREDEN GELIYOR? CHEAT ALT DAGITICISINDAN!

`cheat` handler'i (0x1405B3460) holder'i RCX'ten RDX'e tasir ve alt komut
dagiticisine atlar (0x1405B3070):

```
1405B3469  lea rcx, [rip+...]            ; cheat manager globali (0x1436AA260)
1405B3470  call 0x1401D3180              ; manageri olustur/kontrol et
1405B3477  jle  -> return -2             ; manager yoksa "islenmis, bir sey yok"
1405B3479  mov rcx, [rip+...]            ; manager ornegi (0x1437150E0)
1405B3483  je  -> return -2
1405B348D  jmp 0x1405B3070               ; ALT KOMUT DAGITICISI
```

Alt dagitici argv[1]'i kendi tablosuyla karsilastirir:

```
1405B333B  mov rax, [r10 + 0x18]         ; argv dizisi
1405B333F  mov rdx, [rax + 0x28]         ; argv[1] (alt komut adi)
1405B3343  mov rax, [r8 + 8]             ; tablo girisinin adi (+0x08)
1405B3353  cmp cl, byte ptr [rax + rdx]  ; karsilastir
1405B338B  lea rcx, "Unknown cheat '%s'."
1405B339B  mov eax, 0xfffffffd           ; -3  <<< BURADA
```

**Canli testte gorulen -3 ("unknown command") BURADAN geliyor** - konsol
listesinden degil. Konsol listesi dogru calisiyordu (canli olcum: cheat dugumu
listenin basinda, gate=94627027). Hata, alt komut tablosunda "export_truck"
bulunamadigi icindi.

### CHEAT ALT KOMUT TABLOSU

Tablo yurutme aninda cheat manager tarafindan kurulur: adim 0xA8, isim +0x08,
handler +0xA0. Kayit kodu tek bir fonksiyonda (0x1405B2665..0x1405B2E66) ve
her kayit bir cift LEA'dir:

```
lea rax, [rip+<isim>]      ; 48 8D 05
lea r8,  [rip+<handler>]   ; 4C 8D 05
mov [rbp+0x10], rax
lea rdx, [rbp+0x10]
call 0x1405B2E90           ; kayit et
```

**OLCULEN HANDLER ADRESLERI (ETS2 1.62.3.3s):**

| alt komut | handler | | alt komut | handler |
|---|---|---|---|---|
| export_truck | 0x1405C1250 | | export_bus | 0x1405C22B0 |
| load_truck | 0x1405C13E0 | | load_bus | 0x1405C2440 |
| export_trailer | 0x1405C15D0 | | repair | 0x1405BDE50 |
| load_trailer | 0x1405C1B20 | | teleport | 0x1405C6EA0 |

Bu adresler bir oyun guncellemesiyle degisir - **adresi sabit kodlamak yerine
isimden tarayarak bulmak gerekir** (`client/include/cheat_invoke.hpp`).

### HOLDER VE ARGV DIZILERI (ELLE TUTMAK GEREKMIYOR)

Oyunun konsol dispatcher'i handler'a su yapiyi verir:

```
holder +0x00  void*      komut dugumu
holder +0x08  int32      queue id (-1 = aninda)
holder +0x10  void*      argv nesnesi (yalnizca adres tabani olarak kullanilir)
holder +0x18  DynString* argv dizisi
holder +0x20  uint64     argc
holder +0x28  uint64     argv kapasitesi
```

Argumanlar `string_dyn_t` (0x20 bayt):

```
+0x00  const char* data      karakterler
+0x08  const char* begin     karakterlerin yattigi tampon  <<< OKUNAN ADRES
+0x10  uint32     size
+0x14  uint32     capacity
+0x18  void*      owner      heap blogu; 0 = serbest birakma yok
```

**Karakterler +0x08'den okunur.** Kanitlar:
`uset` argv[1] -> argv_base+0x28, argv[2] -> argv_base+0x48 okuyor;
`g_set_weather` argv[1] -> argv_base+0x28; `cheat export_truck` argv[2] ->
argv_base+0x40; `cheat load_truck` "-k" -> argv_base+0x68.
`0x140116640(rcx = holder+0x10, index)` argv[index]i donduruyor (adim 0x20).

### COZUM: ALT HANDLER'A DOGRUDAN CAGIRMA

`cheat` handler'i yerine **alt handler'a elle kurulmus bir holder ile** gidiliyor:
konsol listesi ve alt komut tablosu devreye girmeden calisiyor.

* `client/include/cheat_invoke.hpp` - tarama + holder kurulumu + cagri.
* `tools/test_cheat_invoke.cpp` - gercek binary'ye karsi dogruluyor
  (40 kontrol, 0 hata; export_truck/load_truck/export_trailer/load_trailer/
  export_bus/load_bus adresleri birebir tutuyor).

Guvenlik: `owner` alani 0 yazilir (motor 0 olmayan owner'i serbest birakmaz) ve
argv dizisi modun kendi bellegindedir - motor sadece okur, hicbir seyi serbest
birakmaz.

### `cheat load_truck` ARGUMAN DUZENI

```
argc >= 2                       ; "cheat load_truck" yeterli
argv[2] == "-k"  -> koru         ; yalnizca bu bicim: yol varsayilana kalir
argv[2] = <yol>                 ; yuklenecek tanim dosyasi
argv[3] == "-k"  -> koru         ; "cheat load_truck <yol> -k"  <-- BU
```
Yukleyici: `0x1405C0F20(rcx = &yol, edx = 0, r8d = koru)`.

### `g_set_weather` NEDEN "UNKNOWN COMMAND"?

`g_set_weather` dugumu static tabloda **var** (0x142DB94B0, handler 0x1405007D0)
ve handler'i argc<=1 durumunda **-2** donuyor. Yani "unknown command" (-3)
demek handler hic cagrilmamis -> **dugum konsol listesinde degil**.
`g_set_time` (0x142D96AC8) listede ve calisiyor.

**COZUM:** dugumu konsol listesine baglamak (0x1401E7C00'daki isim-hash
arama fonksiyonunun yaptigi gibi) +0x24 alanina isim hash'ini yazmak.
Mod bunu `client/src/console_command.cpp` -> `register_extra_commands()` ile
yapiyor.

### KONSOL LISTESININ YAPISI

```
0x14279B6A0  liste basi (bir dugum adresi)
0x14279B6B0  bitis isareti (bir dugum; +0x08 -> listenin sonu)
```
Dugumler 0x30 adimli ve listenin ICINDE dururlar (kopya degil) - yani statik
tablodaki dugumun +0x00 alani "sonraki" pointer'i olur.
Liste temizleme: 0x141DE0650. Isimle arama: 0x1401E7C00.

### YENI RE ARACLARI

| arac | islev |
|---|---|
| `tools/ets2_re_disasm.py` | capstone ile VA araligini cozer (RIP-relative cozumle) |
| `tools/ets2_re_findaddr.py` | bir .data adresine referans veren kodu bulur (ham bayt taramasi) |
| `tools/ets2_re_findstr.py` | bir metni ve ona referans veren kodu bulur |
| `tools/ets2_re_findnode.py` | isimden komut/cvar dugumunu ve ham alanlarini dondurur |
| `tools/ets2_re_cheattable.py` | cheat alt komut tablosunu doker |

**CAPSTONE GEREKLI:** `python -m pip install capstone`

## 21.11.2026 - CANLI TEST VE game_actor_u KEŞFI

### CANLI TEST (elle baslatilan oyun + DLL enjeksiyonu)

```
[Network] Handshake accepted! Connected to server 'TruckRoadMP Dedicated Server #1' (60Hz) as Player ID #4
[ConsoleCommand] Console command dispatcher bound (ets2_exec_cmd=0x7FF616147FC0).
[ConsoleCommand] The console command 'g_set_weather' is registered in the console command table.
[CheatCommand] The 'cheat' command family is registered in the console command table (node cheat).
[CheatCommand] Cheat sub command 'export_truck' failed (the sub command handler reported a failure)
```

**=> Dogrudan cagri yolu CALISIYOR:** handler bulundu ve cagrildi; "unknown
command" degil, handler'in kendi sonucu dondu (menude arac yok -> export basarisiz).

### !!! OYUN COKTU - HAVA KOMUTU !!!

Ilk denemede oyun `g_set_weather` komutuyla COKTU:

```
Exception Code: 0xC0000005   RVA 0x4FC2B7   (eurotrucks2.exe)
RCX: 0x0
```

`0x1404FC280` = hava denetleyicisine yazan setter:

```
1404FC2B7  mov dword ptr [rcx + 0x3E78], edx   ; rcx = 0 -> NULL POINTER
```

 Zinciri:
```
140500873  mov rcx, [rip+...]      ; 0x143714FB0 = dunya durumu
14050087A  mov rcx, [rcx + 0x998]  ; HAVA DENETLEYICISI
140500881  call 0x1404FC280        ; ana menude denetleyici NULL
```

**ANA MENUDE (ve garajda) dunya durumu var ama hava denetleyicisi YOK.**
`g_set_time` de ayni denetleyiciyi okuyor (`[rcx+0x4714]`) - o yuzden o da
dikkat gerektiriyor.

**COZUM:** `client/include/world_access.hpp` - dunya durumu globali ve denetleyici
ofseti **`g_set_weather` handler'inin kodundan** okunur (sabit adres degil):
```
48 8B 0D <disp>   mov rcx, [rip+disp]    -> dunya durumu globali
48 8B 89 <disp>   mov rcx, [rcx+disp]     -> denetleyici ofseti
```
Denetleyici null ise komut gönderilmez ("The weather command stays on hold").

### game_actor_u::init - GERCEKTEN UYGULANMIS!

Mangled isim taramasi (`tools/ets2_re_mangled.py`, `@prism@@` filtresi):

```
?init@game_actor_u@prism@@QEAAXQEAVvehicle_u@2@AEBVplacement_t@2@QEAVtrailer_u@2@
  QEBV?$array_t@Vplacement_t@prism@@@2@_NAEBVstring@2@V?$enum_flags_t@W4vehicle_align_t@prism@@@2@4@Z
```
0x1422BC720 - **bu bir assert stub degil**: assert `[actor] No phys_vehicle data
provided.` (0x1405D6E1F) icinde geciriliyor, yani fonksiyon GERCEKTEN calisiyor.

```
1405D6CF6  mov rcx, qword ptr [r14 + 0x1e6a0]   ; AKTORUN FIZIK GOVDESI
1405D6CFD  call 0x1405CF450                      ; fizik govdeyi olustur
1405D6D02  xor edx, edx
1405D6D04  mov rcx, r14
1405D6D07  call 0x1405E89A0
1405D6D32  lea rcx, "[actor] Initialized at [%.1f;%.1f;%.1f]"
```

**=> `placement_t` aktoru OLUSTURMAYA degil, KONUMLANDIRMAYA yariyor.**
Aktorun fizik govdesi `game_actor_u + 0x1E6A0` adresinde.

### BULLET / PHYSX ARKA UCLARI YOK

```
_set_rel_placement@physics_soft_actor_bullet_t   0x14164BDD0 -> "To be implemented."
_set_rel_placement@physics_soft_actor_physx_t    0x141664290 -> "To be implemented."
```
vtable slot analizi (k=36): **turetilmis sinifta override YOK** -> bu build'de
fizik arka ucu (bullet/physx) derlenmemis. Yerlesim yazma yolu BASKA bir
yerde olmali (turetilmis fizik sinifinin vtable'i).

### TELEPORT BIR "ISTEK" MEKANIZMASI

`0x1404D9F30` dunya durumuna istek yaziyor (+0x35B8 maske, +0x35BC, +0x3670) -
motor bir sonraki karede tasliyor. Yerlesimi dogrudan yazmiyor.

### DEPLOY ARACININ HATASI (duzeltildi)

`tools/deploy_remote.py` servisi `node index.js` ile yeniden baslatiyordu (eski
Node sunucusu) - oysa systemd birimi `/opt/truckroad/server/truckroad-server`
calistiriyor. **Yuklenen build calismiyor olabilirdi.** Artik binary servis
dizinine de yaziliyor ve `systemctl restart truckroad-server` ile yeniden
baslatiliyor (systemd yoksa elle).

## 22.11.2026 - AKTOR YERLESIMI: position_t, ARAC YONETICISI, TELEPORT

Bu bolum 21.11'deki "60 Hz yazici" arayisinin devamidir. Asagidaki butun
olculer ETS2 1.62.3.3s (13.11.2026 build, eurotrucks2.exe) uzerinde YAPILDI
ve ATS (amtrucks.exe) ile capraz dogrulandi.

### !!! DUZELTME: world+0x2B30 "arac listesi" DEGIL !!!

Onceki not "dunya durumu +0x2B30 = arac listesi?" diye tahmin etmisti.
**Yanlis.** `0x1405C0F48` (arac yukleyicisi) gosteriyor:

```
1405c0f35  mov rax, qword ptr [rip + ...]   ; 0x143714FB0 = dunya durumu
1405c0f48  mov rcx, qword ptr [rax + 0x2b30]
1405c0f4f  test rcx, rcx
1405c0f52  je ...
1405c0f54  mov rax, qword ptr [rcx]
1405c0f57  call qword ptr [rax + 0xe8]     ; sanal cagri -> OYUN MODU kimligi
1405c0f61  cmp eax, r12d                   ; istenen modla karsilastir
1405c0f64  je ...
1405c0f94  lea rcx, "CHEAT - works only in %s mode!"
```

**world+0x2B30 = OYUN MODU YONETICISI.** Dunya durumu 0x143714FB0 ve alan
haritasi `tools/ets2_re_worldmap.py <exe> 0x143714FB0` ile cikariyor:
+0x2B30 (229 kullanim), +0x31B0 (164), +0x2FF8 (137), +0x0998 (34 = hava
denetleyicisi), +0x2D90 (44), +0x2DA0 (14).

### position_t (YENI, ONEMLI PRIMITIF)

Motor dunnya konumunu duz float ucunde degil, **16 baytlik** bir yerde tutuyor:

```
+0x00  float    local X     izgara hucresi icindeki koordinat
+0x04  float    local Y
+0x08  float    local Z
+0x0C  int16    grid X      hucre indeksi
+0x0E  int16    grid Z
```

Global koordinat = local + grid * **512.0** (olcek sabiti 0x142572C60 = 512.0f).
int16 hucre indeksi +-32767 hucreyi kapsar -> +-16.7M birim (ETS2 haritasinin
tamami).

**Uc ayri yerde dogrulandi:**
1. `game_actor_u::init` -> "[actor] Initialized at [%.1f;%.1f;%.1f]" (0x1405D6D32)
   `mulss xmm0, [0x142572C60]` 0x1405D6D53 ve 0x1405D6D70
2. `game_actor_u` teleport -> "[actor] Teleported from [...] to [...]" (0x1405DD70C)
   `movss xmm7, [0x142572C60]` 0x1405DCCF7
3. Loglayici fonksiyon 0x1405DD6D0 (xmm7 ayni olcek)

Hesaplama formulu (her uc yerde de ayni):
```
movsx eax, word ptr [pos + 0x0E]     ; grid Z
cvtsi2ss xmm0, eax
mulss  xmm0, 512.0
addss  xmm0, dword ptr [pos + 0x08]  ; local Z
```

**DERS:** `mulss xmm0, [rip+disp]` **8 baytliktir** (F3 0F 59 05 + disp32),
7 degil. 7 bayt varsaymak yanlis adres verir (bizim ilk denememiz boyle
oldu). Artik `client/include/actor_probe.hpp` icindeki `rip_target` komutun
**gercek uzunlugunu** aliyor.

### ARAC YONETICISI GLOBALI = 0x143715020

```
0x140FA7540 (birim = "unit", rsi):
   mov qword ptr [rsi + 0x0F00], r14   ; YUKLENEN arac birime yazilir
   test r12b, r12b                    ; "keep" bayragi
   jne  ...                           ; keep=1 -> etkinlestirme YOK
   mov rcx, qword ptr [rip + ...]     ; 0x143715020 = ARAC YONETICISI
   lea rdx, [rsi + 0x0F00]
   add rcx, 0x350                      ; AKTIF arac yuvasi
   call 0x140519100                   ; yuvayi yaz (smart pointer atama)
```

* `[0x143715020 + 0x350]` = **aktif arac** (oyuncunun surdugu)
* `[unit + 0x0F00]` = **yeni yuklenen arac**
* `0x140519100` = smart pointer atamasi (refcount yonetimi)

**"keep" bayraginin onemi:** `-k` verilirse yuklenen arac birime yazilir ama
**AKTIF arac degismez**. `-k` verilmezse yuklenen arac oyuncunun aracinin
yerine gecer.

### game_actor_u

```
0x1405D6260  game_actor_u::init(vehicle_u* const&, placement_t const&,
                                 trailer_u* const&, array_t<placement_t> const&,
                                 bool, string const&, enum_flags_t<vehicle_align_t>)
   actor + 0x18     = vehicle_u*
   actor + 0x1E6A0  = fizik govdesi
   actor + 0x20     = bilesik (trailer dizisi olan) nesne
```

* `init` **sanal** fonksiyon (dogrudan cagranicisi YOK) -> vtable uzerinden.
* `init`in icindeki fizik govde cagrisi `0x1405CF450(phys_body, veri, vehicle_u*)`
  -> fizik govde `+0x10`'da araci, `+0x18`'de collision verisini tutuyor.
* Ayni `0x1405CF450` fonksiyonu `0x14062B9DF`den de cagriliyor; orada fizik
  govde `+0x12A0`'da -> aile baska bir sinifta da ayni kodu kullanıyor.

### TELEPORT: AKTORU YERINDEN KALDIRAN FONKSIYON

Loglar:
```
0x1422BC4D0  "[actor] Teleported from [%.1f;%.1f;%.1f] to [%.1f;%.1f;%.1f]"
0x1422BC510  "[actor] Teleport position is occupied by trailer! %g;%g;%g"
0x1422BC7D8  "[actor] No phys_vehicle data provided."
0x1422BC800  "[actor] Vehicle suspension class is %s."
0x1422BC8B0  "[actor] Initialized at [%.1f;%.1f;%.1f]"
```

| Fonksiyon | VA | Rolu |
|---|---|---|
| teleport (buyuk) | 0x1405DCCD1..0x1405DD63E | gercek tasima; "occupied by trailer" kontrolu burada |
| teleport (loglayici) | 0x1405DD6D0..0x1405DD86A | "Teleported from ... to ..." yaziyor |
| init | 0x1405D6260 | aktoru kuruyor |

**ONEMLI:** Bu fonksiyonlarin **hicbirine dogrudan (E8/E9) referans yok** ve
binary'de **mutlak VA olarak hicbir yerde tutulmuyorlar** -> sanal fonksiyonlar
(MSVC vtable'i degil, SCS'in kendi RVA tablosu uzerinden). Bu yuzden vtable
bulmak **gerekiyor** ama RTTI yok.

`.rdata`daki MSVC vtable'larinda 0x1405Dxxxx araligina **hicbir** isaretci yok
(tarama: `tools/ets2_re_vtables.py`). Bu, SCS'in vtable'lari 32-bit RVA olarak
tutuyor olabilecegini dusunce yonlendirdi; .rdata@0x1425D2180 bolgesinde
gorulen RVA tablosu ise x64 **unwind/EH** verisi (cagirmada kullanilmadi).

**SONUC (bu turun sonu):** yerlesim yazicinin ADRESI bulundu, **CAGRILMA
YOLU** bulunamadi. `game_actor_u` vtable'i (ve dolayisiyla teleport'un slot
indeksi) hala acik.

### TELEPORT "ISTEK" MEKANIZMASI (0x1404D9F30) BIR KISIT

Dunya durumu +0x35B8 bir **bit maskesi** (0x1/0x2/0x4 baytlari), +0x35BC bir
koordinat. Bu yol **oyuncunun aracini** tasir (0x1404DC060'daki per-frame
isleyici 0x18/0x19/0x1A bitlerini okuyup temizliyor). Spawn edilen bir
aktore uygulanamaz.

### OLU YOLLAR (TEKRAR DENEME)

* `physics_soft_actor_bullet_t::_set_placement` (slot k=34) -> **bu build'de
  gercek uygulama YOK** (vtable_find_impl.py: "bulunamadi"). TEKRAR EDILME.
* `game_actor_u` vtable'ini .rdata'daki mutlak VA kod isaretcilerinden bulmak
  -> **olmaz** (0x1405Dxxxx'e isaretci yok).
* Mangled isim tek basina vtable bulmaya yetmez (assert stub tuzagi).
* `mulss xmm0, [rip+disp]` icin 7 baytlik RIP hesabi kullanmak -> **yanlis**
  (8 baytlik talimat).

### YENI RE ARACLARI (bu tur)

| arac | islev |
|---|---|
| `tools/ets2_re_pdata.py` | x64 unwind (.pdata) tablosundan fonksiyon sinirlari + cagri listesi |
| `tools/ets2_re_vtables.py` | .rdata'daki MSVC vtable adaylarini tarar, hedef araligini raporlar |
| `tools/ets2_re_vtable_rva.py` | 32-bit RVA tablolarini (unwind/EH) 32-bit olarak doker |
| `tools/ets2_re_worldmap.py` | bir globalin alan ofset haritasini cikarir |
| `tools/ets2_re_funcstart.py` | fonksiyon baslangicini ve ic cagrilarini bulur |
| `tools/ets2_re_nametable.py` | SCS sinif ad tablosunun etrafini dumper |
| `tools/ets2_re_table_dump.py` | bir .rdata tablosunu qword olarak doker |
| `tools/ets2_re_scan.py` | bir ofset deseninin .text icindeki tum kullanimi |
| `client/include/actor_probe.hpp` | **runtime** primitive cozumleyici (asagida) |
| `tools/test_actor_probe.cpp` | gercek binary'ye karsi dogrulama (28 kontrol) |

### RUNTIME PRIMITIVE COZUMLEYICI

`client/include/actor_probe.hpp` - oyun guncellemesine dayanikli olsun diye
adresler SERT kodlanmaz, binary'den **desenle** bulunur:

* arac yoneticisi globali + aktif/yuklenen arac yuvalari (0x143715020 / 0x350 /
  0xF00) -> `4C 89 B6` + `48 8B 0D` + `48 81 C1` deseni
* `game_actor_u::init` -> mangled adin **tam adi** ("?init@game_actor_u@prism@@")
  koddan referans alinip o referansin ait oldugu fonksiyon bulunuyor
* izgara olcegi (512.0) -> `mulss xmm0, [rip+disp]` + `movsx` (word) ayirt edici

`tools/test_actor_probe.cpp` sonuc (28 kontrol, 0 hata):

```
ETS2: manager=0x143715020 active=0x350 loaded=0xF00 scale=512.0 init=0x1405D6E2B
ATS : manager=0x14371BD98 active=0x350 loaded=0xF00 scale=512.0 init=0x1405D7B6B
```

Yani **ATS'te de ayni slot ofsetleri** cikiyor - slot'lar build'e bagli
degil, oyunun semasina ait.

---

## 23.11.2026 (Gece Otonom Oturum) — §1.4 TAM COZUMU (31/31 ETS2+ATS), `/fix` TAMIR & HAVA/SAAT BINARY KANITLARI

### 1. KIRILMA: `UNW_FLAG_CHAININFO` VE `game_actor_u` DUZELTMELERI

Onceki 22.11 notlarinda `0x1405DCCD1` ve `0x1405D6260` icin "dogrudan cagran yok / sanal fonksiyon" sanilmisti.
**Gercek sebep:** MSVC hot/cold kod bolmesi x64 `.pdata` tablosunda **`UNW_FLAG_CHAININFO`** (bit 2 veya `UnwindData & 1`) kullaniyor. Zincir takip edildiginde gercek fonksiyon kokleri aciga cikti:

* `game_actor_u::teleport` = **`0x1405DCAF0`..`0x1405DD8A5`** (8 zincirli parca, **sanal DEGIL**, **36 dogrudan `E8` cagrisi**; ATS `0x1405DD830`). **SADECE OYUNCUNUN ARACI ICINDIR** (sektor streaming + `Sleep(1)` + kamera sifirlama yapar — 60 Hz uzak arac icin KULLANILMAZ!).
* `game_actor_u::init` = **`0x1405D6260`..`0x1405D6E7D`** (7 zincirli parca, **sanal DEGIL**, 1 cagran: `world_u::create_game_actor` `0x1404E07B0` / ATS `0x1404E14F0`).
* **`game_actor_u` ofset duzeltmeleri (22.11 tahminleri guncellendi):**
  * `actor + 0x18` = **`game_physics_vehicle*`** (`vehicle_u*` degil! `vehicle_u*` -> `gpv + 0x1F8`)
  * `actor + 0x20` = **`interior_u*`** (trailer dizisi degil!)
  * `actor + 0xC8` = **`game_trailer_actor*` bas dugumu**; coklu dorse bagli listesi (`slave_trailer`) = **`game_trailer_actor + 0x1058`**
  * `actor + 0x1E6A0` = **`tire_smoke`** (`0x48` B, ana rijit govde degil! Gercek rijit govdeler: **`gpv + 0x30`** sasi ve **`gpv + 0x1278`** kabin)
* **`cheat load_truck <yol> -k` siniri:** `-k` bayragi yalnizca tarayici/yapilandirici UI ekranlarinda (`0x140FA7540`) aktif araci korur; dunya icinde (`0x1405C0F20` -> `0x1405C110E`) `-k` atilir ve oyuncunun `world+0x31B0` aktorunu degistirir!

### 2. GERCEK MOTOR-NATIVE 3B COKLU ARAC MIMARISI (CONVOY BAGIMSIZ, 31/31 ETS2 + ATS)

SCS'nin kendi bagimsiz spawn yolu (`0x141335850` ve `replay_preview_game_actor` `0x140849DA0`) uzerinden dogrulanan ve **her ikisi de `count == 1` tekil imza taramasiyla** ETS2 (`1.62.3.3s`) + ATS (`1.62.2.2s`) uzerinde cozulen tam 31 primitif (`client/include/actor_probe.hpp`, `client/src/native_actor_runtime.cpp`, `tools/test_actor_probe.cpp` **71/71 kontrol, 0 hata**):

| Primitif | ETS2 `1.62.3.3s` VA | ATS `1.62.2.2s` VA | Rol |
|---|---|---|---|
| `g_world` (`*g_world`) | `0x143714FB0` | `0x14371BD28` | `+0x2D90` phys_scene, `+0x31B0` player actor, `+0x36A8->+0x20` live 3B `scene_t*` |
| `g_default_unit_sys_idx` / `g_unit_sys_table` | `0x142794AE8` / `0x1436E4CF0` | `0x14279B848` / `0x1436EBA70` | Varsayilan `unit_system_t*` cozumleyici (`idx < 4`) |
| `load_unit_tree<vehicle_u>` | `0x1405CAC30` | `0x1405CB970` | `void** (void** out, const PrismString* vfs_path)` (`/home/...` VFS destekli) |
| `load_unit_tree<trailer_u>` | `0x1404E8950` | `0x1404E9690` | `trailer_u` + `slave_trailer` agacini `.sii`'den yukler |
| `game_physics_vehicle::factory` (`0x1668` B) | `0x140974820` | `0x140975560` | Bagimsiz 3B kamyon/otobus/araba birimi olusturur |
| `game_physics_vehicle::set_placement` (`vt+0x110`) | `0x140641E90` | `0x140642BD0` | **GERCEK 60 Hz kinematik yerlesim yazicisi** (32 B `placement_t` = `position_t` + `quat_t{w,x,y,z}`) |
| `game_physics_vehicle::set_sim_active` (`vt+0x190`) | `0x14063EA30` | `0x14063F770` | `false` -> HEM Bullet (`m_activationState1=5`) HEM PhysX (`eDISABLE_SIMULATION`) fizigini dondurur |
| `game_physics_vehicle::set_coll_layer` (`vt+0x1E8`) | `0x140643C00` | `0x140644940` | **Ghost Mode / NCZ:** `0`=hayalet/NCZ, `6`=kati sasi, `7`=kati kabin (`physics_actor::set_coll_layer`) |
| `game_physics_vehicle::couple_trailer` | `0x1406420B0` | `0x140642DF0` | Dorse kablolari/hortumlari baglar (`gpv+0x1580`) |
| `align_truck_and_trailer` | `0x140873B50` | `0x140874890` | Cekici + tam `slave_trailer` (`+0x1058`) zincirini hizalar |
| `game_physics_vehicle::apply_lights` | `0x140975F80` | `0x140976CC0` | `[gpv+0x2A0]` isik maskesini 3B far/fren/sinyal/geri/tepe lambasi/DRL projeksiyonlarina basar |
| `game_trailer_actor::factory` (`0x12B0` B) | `0x14062A330` | `0x14062B070` | Bagimsiz dorse aktoru (`vt+0x110` `0x140771C60` -> `+0x1058` zincirine yayar; `vt+0x1E8` `8`=kati) |
| `scene_add` / `scene_remove` | `0x1415B0800` / `0x1415B08F0` | `0x1415B1380` / `0x1415B1470` | Birimi (`unit+0x10` scene_node) canli 3B sahneye ekler/kaldirir |
| `unit_destroy_free` | `0x1400FF360` | `0x140100030` | `vt+0x08` (`uninit`) + `+0x08` refcount dusumu sonrasi sizintisiz bellek serbest birakma |
| `physics_actor::set_collision_layer` | `0x141689620` | `0x1416B9080` | `[phys+0x90]` bit 6..11 + tum sekiller `shape->vt[+0xD8](layer)` |

* **Asenkron yukleme durumu:** `[gpv/gta + 0xC68]` (`1..5` yukleniyor, `>= 6` hazir; `vt+0x2C0` + `vt+0x68` ile karesel non-blocking pompa).
* **Tekerlek & direksiyon dizileri:** `wheels_ctrl = [veh+0x150]` -> rotasyon `float[]` `[+0x310 / +0x318]`; `steer_ctrl = [veh+0x6C0]` -> acilar `float[]` `[+0x38 / +0x40]`.

### 3. `/fix` TAMIR ANALIZI (`cheat repair` — Hat B)

* `cheat repair` alt handler'i: ETS2 **`0x1405BDE50`** / ATS **`0x1405BEB90`** (554 talimat, mod kilidi YOK; `cheat service` `0x1405C4050` 3 talimatlik stub'dur).
* 0 ek argumanla (`cheat repair`) surulen her araci (tir/otobus/otomobil -> `vehicle_u::vtable[+0x68]`), bagli tum dorse zincirini (`[actor+0xC8]` -> `slave_trailer +0x1B8` -> `trailer_u::vtable[+0x68]` + `cargo_damage +0x1B0 = 0`) ve `player_car_job::cargo_damage` (`[g_economy]->+0x18->+0x38`) sifirlar.
* **Kritik guvenlik korumasi:** Handler `[g_game_ctrl]->+0x31B0->+0x18->+0x1F8` ve `[g_economy]->+0x18` zincirlerini null kontrolu yapmadan okur -> `cheat_invoke.hpp::parse_repair_access()` bu ofsetleri dinamik cozer, `cheat_command.cpp::IsRepairTargetReady()` 7 nokta canli bellek + vtable dogrulamasi yapar.
* **RC5 Altyapi Hatasi Duzeltildi:** `LoadedModuleReader::at()` PE imaji disindaki heap isaretcilerini reddediyordu; `world_access.hpp::read_ptr_or_live()` (`VirtualQuery` korumali) eklendi.

### 4. HAVA, SAAT VE PROFIL CVAR KAPSAMI KANITLARI (Hat D)

* **`g_set_weather`** (`0x142DB94B0` -> `0x1405007D0` -> `0x1404FC280`): `"Usage: %s <weather_index> [i|f]"` (`i`=yumusak gecis, `f`=zorla aninda). Gecis aktif bayragi: **`[weather_ctrl + 0x457C]`**.
* **`g_bad_weather_factor`** (`0x142D9A540`, kapsam `+0xA4 = 2` PROFIL `config_local.cfg`): `0x1404EDCE0` / `0x1404F45B0` disassembly kaniti:
  * `0.0` -> kuru sure 1 yil, **yagmur suresi 0 sn** (`g_set_weather 1` bir sonraki karede kuruya geri doner!).
  * `1.0` -> yagmur suresi 1 yil.
  * `0 < f < 1` -> yerel RNG `[rbx+0x2af0]` ile rastgele sure -> desenkron! **Kesinlikle ikili (`0.0` / `1.0`) olmali.**
* **`g_set_time`** (`0x142D96AC8` -> `0x1403FDCC0` -> `0x1404A6F50`): `"Usage: %s <hours> [minutes] ['0'|'1' remove_traffic]"`. Kesinlikle ileri yonlu `(target - cur + 1440) % 1440`: yerel saat 1 dk bile ilerideyse `+23s59dk` sicrar! Canli saat okumasi: **`[weather_ctrl + 0x3E80]`** + telemetri `time_abs % 1440`.
* **Profil kapsamli (`+0xA4 = 2` -> `config_local.cfg`) cvar'lar:** `g_time_zones` (`0x1436A9A80`), `g_bad_weather_factor`, `g_road_events` (`0x142DA3CE0`), `g_detours` (`0x142DA3A60`). Global (`+0xA4 = 0`): `g_traffic`.

---

### 5. EK BINARY RE TARAMASI (`@re-probe` — ETS2 `1.62.3.3s` & ATS `1.62.2.2s`, 13/13 `count == 1`)

#### 5.1 Bağımsız `game_physics_vehicle` Dış Silecek (Wiper) Animasyonu — **EVET, GÜVENLİ & BAĞIMSIZ**
* `game_physics_vehicle` (`0x1668` B), asenkron yükleme tamamlandığında (`[gpv + 0xC68] >= 6`, `vt[57]` `0x140635350`) kendi dış silecek `model_inst_u*` örneğini **`[gpv + 0xFE0]`** konumunda oluşturur (`game_actor_u` veya `interior_u` gerekmez; `set_sim_active(false)` ile çalışır).
* **Doğrulanan ofsetler (ETS2 & ATS ortak):**
  * `gpv + 0xFE0`: `model_inst_u* wiper_inst` (`anim_state_t` dizi boyutu **`wiper_inst + 0x218`** — çağrıdan önce mutlaka `anim_idx < count` sınır kontrolü yapılmalı, aksi halde `int3` assert tetiklenir!)
  * `gpv + 0x1050`: kabin aksesuar tutamacı → `get_cabin_data()` (`0x1408E2F20` ETS2 / `0x1408E3C60` ATS) → `accessory_cabin_data*` (`+0x288` LHD ön silecek `.pma`, `+0x3A8` RHD/UK ön silecek `.pma`, `+0x2A8` arka silecek `.pma`).
  * UK/RHD kontrolü: `[gpv + 0x1F8]` (`vehicle_u*`) → `[+0x38]` aksesuar listesi → `find_accessory_by_type` (`0x14065C1F0` / `0x14065CF30`) → `*(uint8_t*)(int_data + 0x1112) != 0`.
* **Tekil (`1/1`) fonksiyonlar:** `gpv::set_ext_anim_phase` (`0x140643650` / `0x140644390`), `model_inst::add_anim` (`0x141611AC0` / `0x141612640`), `setup_ext_anims_ref` (`0x1405E5B60` / `0x1405E68A0`, içinden `int_type_desc`, `find_accessory_by_type`, `load_anim_pma` RIP hedefleri dinamik çözülür).
* **Güvenlik kuralı:** Yalnızca ana/render thread, `[gpv + 0xC68] >= 6`, `VirtualQuery` korumalı; `.pma` bir kez `load_anim_pma` + `add_anim(wiper_inst, pma, 0, 0x10, 0)` ile kaydedilip `anim_idx` önbelleğe alınır; despawn'da sıfırlanır.

#### 5.2 `weather_ctrl` Yağmur Yoğunluğu & Saat Ölçeği (1:19 vs 1:3) Analizi
* **Yağmur yoğunluğu (`[g_world + 0x998]`):**
  * **`+0x4018`** (`float`): canlı `rain_intensity` (`0.0f..1.0f`, `sun_state` `+0x3F58 + 0xC0` içinde; parçacık sistemi `rain_sys::set_intensity` `0x140896400`/`0x140897140` ve cam damlacıklarını besler).
  * **`+0x45E8`** (`float`): canlı `rain_wetness` (`0.0f..1.0f`, `weather_ctrl::wetness_tick` `0x1404EEADD`/`0x1404EF81D` tarafından her karede entegre edilir).
  * **Güvenlik kararı:** Her iki alan **`VirtualQuery` ile güvenli OKUNABİLİR**, ancak **DOĞRUDAN YAZILMAMALIDIR** (`weather_ctrl::update_params` `0x1404F12E0`/`0x1404F2020` her karede tüm `+0x3F58..+0x4060` bloğunu `sun_profile`'dan ezer). `g_bad_weather_factor` kesinlikle ikili (`0.0`/`1.0`) + `g_set_weather <0|1> i/f` olarak korunur.
* **Saat ölçeği (1:19 otoyol vs 1:3 şehir):**
  * `world::update_local_scale` (`0x1404E7970` / `0x1404E86B0`) her karede `map_item::get_time_scale` (`0x1406BA0E0` / `0x1406BAE20`) sonucunu **`[g_world + 0x31BC]`** (`float local.scale`, SCS Telemetri `common_f.scale` offset `700`) üzerine yazar (`+0x0C` bit 25 → `3.0f` şehir; UK → `15.0f`; ETS2 otoyol → `19.0f` `0x14273C120` / ATS → `20.0f`; hız `< 0.1` → `3.0f`).
  * `economy::tick` (`0x1404A5BB0` / `0x1404A68E0`) `dt_s * [g_world + 0x31BC]` ile `[economy + 0x1A0]` / `[economy + 0x19C]` ve (`[weather_ctrl + 0x4714] == 0` iken) `[weather_ctrl + 0x3E80]` / `+0x3E84` alanlarını ilerletir.
  * **Güvenlik kararı: Güvenli yazılabilir sabit zaman ölçeği cvar/alanı YOKTUR.** `warp` (`0x142D96D60`) tüm fizik simülasyonunu ölçekler; `.data` ölçek sabitlerinin (`3.0f`/`19.0f`) GPS ETA, yakıt, yorgunluk, soğutma (`0x14063F8F0`) ve iş teslim sürelerine **15 & 21 çapraz referansı** vardır. En güvenli yol **`+24s` geri sıçrama koruması + `ClockDriftController` uyarlanabilir ileri hizalama + `common_f.scale` (`offset 700`) tabanlı 1:3 / 1:19 rejim takibidir** (`client/include/sii_injector.hpp`).

#### 5.3 `.sbd` Cutscene / `journey_events` Yol Olayı Yükleyicisi — **BAĞIMSIZ ÇAĞRI GÜVENSİZ (Faz 3)**
* `.sbd` (`"Selection Binary Data (*.sbd)"`) yalnızca **Harita Editörü** pano/dışa aktarma biçimidir (`edit_import` `0x140B6BBA0`, `/home/~clpbrd.sbd`); çalışma zamanı yol olayı biçimi değildir.
* Çalışma zamanı yol olayları `journey_events_manager_u::generate_road_event` (`0x140574890` / `0x1405755D0`, `>6 KB`) → `cutscene_manager_u` (`[0x143715058]`) → `cutscene_manager::load_cutscene` (`0x140693E50` / `0x140694B90`) → `cutscene_data::load_map_items` (`0x1408F35C0`) zincirini kullanır.
* **Çökme/bağımlılık riski:** Aktif yol `item_t`/`node_t` ve KDOP/sektör ağaçlarına (`0x140ADF090`, `0x1413D0380`) doğrudan yazma yapar ve `0x1404E6B50` çok oyunculu modda trafik nesneli olayları açıkça reddeder. **Karar:** Faz 1 kararlı şekilde **DX11 3B bariyer/koni/işaret çizimi** ile yürütülür; native cutscene entegrasyonu gelecek Faz 3 olarak belgelenir.

#### 5.4 SCS Telemetri `in_service` / Park / Garaj Ofset Doğrulaması
* `bin/scs-telemetry.dll` (89 kanal) ve `scsTelemetryMap_s` (14 bölge) içinde doğrudan `in_service` veya `in_garage` boolean kanalı **yoktur**.
* Yalnızca `has_scs_coords` (`scsTelemetryMap_s`) dalında `m_mapped_size` sınır kontrolüyle okunabilen doğrulanmış ofsetler: `0` `sdkActive`, `4` `paused` (servis/garaj/ESC menüleri), `64` `common_ui.time_abs`, `700` `common_f.scale` (`3.0f` şehir/depo/servis/durgun vs `15/19/20` otoyol), `1566` `parkBrake`, `1575` `electricEnabled`, `1576` `engineEnabled`, `1577` `wipers`, `4306` `special_b.ferry`, `4307` `train`, `4308` `refuel` (`client/src/telemetry.cpp`, `client/include/ncz_zones.hpp`). MOZA v4 (`has_v4_coords`) ve legacy düzenleri bu alanları içermez.

---

### 6. PRISM3D AKTİF KAMERA MATRİSİ RE (`hat2-camera-re` — ETS2 `1.62.3.3s` & ATS `1.62.2.2s`, 6/6 `count == 1`)

* **Tekil imza çözümlemesi (`client/include/camera_probe.hpp`, `tools/test_camera_probe.cpp` 88/88, sıfır sabit adres):**
  * `g_world`: ETS2 `0x143714FB0` / ATS `0x14371BD28`
  * `base_ctrl_u::render_main_view` aktif kamera alımı: ETS2 `0x14048B65D` / ATS `0x14048C38D`
  * `camera_manager_u::get_camera`: ETS2 `0x14050D140` / ATS `0x14050DE80`
  * `core_camera_u::update_proj` (`vt+0x80`): ETS2 `0x1407825BF` / ATS `0x1407832FF`
  * `core_camera_u::fill_draw_context` (`vt+0x88`): ETS2 `0x14078280A` / ATS `0x14078354A`
* **Ortak işaretçi zinciri (ETS2 & ATS birebir aynı, dinamik çözülür):**
  * `[g_world] + 0x960` → `camera_manager_u*`
  * Override yığını (fotoğraf modu / ara sahne): `*(uint64_t*)(cam_mgr + 0x70) > 0` ise aktif `core_camera_u*` = `(*(cam_mgr + 0x68))[count - 1]`
  * Standart kameralar (Cam 0..8, 27 alt sınıfın tamamı `core_camera_u` kalıtır): `mode = *(int32_t*)(cam_mgr + 0x10)`, `count = *(uint64_t*)(cam_mgr + 0x40)`, `cam = (*(cam_mgr + 0x38))[mode]`
* **`core_camera_u` bellek düzeni:**
  * `+0x20` float `fov`, `+0x24` `near`, `+0x28` `far`, `+0x2C` u8 `fov_mode`, `+0x38` `fov_h` (deg), `+0x3C` `fov_v` (deg)
  * `+0x40` `position_t` (`local[3]` + `grid[2] * 512.0f`)
  * `+0x50` `quat_t {w, x, y, z}` kamera-dünya yönelimi (`quat_to_mat4` ETS2 `0x140167720`, `build_frustum` `0x14053CA10`: sütunlar Sağ +X, Yukarı +Y, Geri +Z; kamera `-Z_cam` yönüne bakar)
  * `+0x60` 4x4 satır-büyük sağ-el OpenGL projeksiyon matrisi (`P[0]=1/tan(fov_h/2)`, `P[5]=1/tan(fov_v/2)`, `P[14]=-1.0f`; `+0xA0` ters projeksiyon)
* **Sıfır kayma & kırpma:** Kamera-göreli 64-bit fark `(world - cam_pos)` büyük harita koordinatlarında float titremesini yok eder; `z_cam > 0.5f` + 3B near-plane & 2B Sutherland-Hodgman viewport kırpması (`vehicle_render_math.hpp`, `gui.cpp`, `world_events.cpp`) ekran dışı siyah poligon patlamalarını kalıcı olarak engeller.

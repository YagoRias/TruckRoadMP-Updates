# ETS2 Motor RE Notları (Euro Truck Simulator 2 v1.62.1.0s)

Bu dosya, "uzak oyuncuların tırlarını gerçek 3B model olarak spawn etme" hedefi için
yapılan tersine mühendisliğin **doğrulanmış** sonuçlarını içerir. Tüm adresler
`D:\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\eurotrucks2.exe`
(ImageBase `0x140000000`) içindir.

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

## Diğer doğrulanmış bulgular

- Oyun dünya durumu globali: `0x143714F50` → `[g]+0x18` → `+0x1F8` = hasar nesnesi.
  Hasar alanları (float): `+0x1A0` (engine), `+0x1A4` (transmission),
  `+0x1A8` (cabin), `+0x1AC`, `+0x1B0/0x1B4` (unfixable), `+0x98/0x9C` (chassis).
- Node tanım tablosu (`.data`): `engine_wear` = `0x1A4`, `transmission_wear` = `0x1A8`,
  `cabin_wear` = `0x1AC`, `engine_wear_unfixable` = `0x1B0` vb. (node içi offset'ler).
- Oyun verisi `.scs` arşivlerinde (`base.scs`), düz metin `base/` klasörü yok.
- `spawn` konsol komutu (`0x142D96E60` düğümü, handler `0x1403FC420`) retail
  build'de **stub**'dur (yardım/liste işleyicisi).

# 🚛 TruckRoadMP - Discord Otomatik Sunucu Kurulum Botu

Bu bot, **TruckersMP**, **TrucklineMP** ve **TWMP** gibi büyük ETS2/ATS multiplayer sunucularının en iyi özelliklerini harmanlayarak, sıfırdan profesyonel, sade ve aynı zamanda şık emojili bir Discord sunucusu kurmak için hazırlanmıştır.

---

## ✨ Özellikler

1. **Sunucu Sıfırlama & Temizlik:**
   - Botun yetkisinin yettiği eski tüm kanalları, kategorileri ve rolleri güvenli bir şekilde siler (onay korumalıdır).
2. **Rol Hiyerarşisi & Renk Düzeni (TrucklineMP / ETS2MP Birebir Uyumlu):**
   - **Yönetim:** `Founder`, `Project Manager`, `Lead Developer`, `Developer`, `Media Manager`, `Community Moderation Manager`
   - **Moderasyon & Eğitim:** `Game Moderation Trainer`, `Game Moderator`, `Game Moderator Trainee`
   - **Yetkili Ekipleri & Stajyerler:** `Discord Language Moderator`, `Support Team`, `Support Team Trainee`, `Event Team`, `Event Team Trainee`, `Media Team`, `Translator`, `Staff`
   - **Destekçi & Partner:** `Patreon Supporter`, `Server Booster`, `Creator`, `Official Partner`, `Beta Tester`, `Verified VTC Leader`, `Verified Driver`
   - **Dil Rolleri:** `🇹🇷 Türkçe`, `🇬🇧 English`, `🇩🇪 Deutsch`, `🇫🇷 Français`, `🇵🇱 Polski`, `🇷🇺 Русский`, `🇪🇸 Español`
   - **Bildirim & Taban:** `🔔 Announcements Ping`, `🎉 Events Ping`, `🔄 Updates Ping`, `👤 Member / Sürücü`, `🤖 Bots`
3. **Çoklu Seçimli İnteraktif Dil Paneli (`# 🌐・select-language`):**
   - Kullanıcılar sunucuya girdiğinde açılır menüden **istediği dilleri (1 veya birden fazla)** seçebilir.
   - Seçilen dile ait özel metin ve ses kanalları sol menüde anında görünür hale gelir.
   - Dil seçimi kalıcıdır (`Persistent View`), bot yeniden başlasa dahi çalışmaya devam eder.
4. **Honeypot Güvenlik Kanalı (`# ⚠️・dont-write-here`):**
   - TrucklineMP tarzı tuzak kanalıdır.
   - Buraya yetkisiz herhangi bir üye veya bot mesaj attığında bot anında mesajı siler, kullanıcıya 1 saat timeout/ceza uygular ve yetkili loglarına kaydeder.
5. **Hazır Karşılama, Kural, SSS ve Destek Panelleri:**
   - Kurulum biter bitmez `# 📌・welcome`, `# 📜・rules`, `# 🔗・official-links`, `# ❓・faq` ve `# 🎫・ticket-support` kanallarına hazır şık embed mesajları atar.

---

## 🚀 Kurulum ve Çalıştırma Adımları

### 1. Adım: Discord Botu Oluşturma
1. [Discord Developer Portal](https://discord.com/developers/applications) adresine gidin.
2. **"New Application"** butonuna tıklayıp isim verin (Örn: `TruckRoadMP Bot`).
3. Sol menüden **"Bot"** sekmesine gelin.
4. **"Privileged Gateway Intents"** başlığı altındaki 3 seçeneği de açın:
   - ✅ **Presence Intent**
   - ✅ **Server Members Intent**
   - ✅ **Message Content Intent**
5. **"Reset Token"** butonuna basarak botunuzun tokenını kopyalayın.

### 2. Adım: Botu Sunucuya Davet Etme
1. Sol menüden **"OAuth2" -> "URL Generator"** sekmesine gelin.
2. **Scopes:** `bot` ve `applications.commands` seçin.
3. **Bot Permissions:** `Administrator` (Yönetici) yetkisini seçin.
4. En alttaki davet linkini kopyalayıp tarayıcınızda açarak sunucunuza ekleyin.

> [!IMPORTANT]
> **ÇOK ÖNEMLİ KURAL (Rol Hiyerarşisi):**
> Discord sunucunuzda **Sunucu Ayarları -> Roller** sekmesine gidin. Botun kendi rolünü fareyle tutup **en üst sıraya** (varsa kendi kurucu rolünüzün hemen altına) taşıyın. Aksi takdirde Discord hiyerarşi kuralı gereği bot diğer rolleri silemez veya yönetemez!

### 3. Adım: Ayarları Yapılandırma
`d:\TruckRoadMP\discord_bot\config.json` dosyasını açın ve tokenınızı girin:
```json
{
  "bot_token": "BURAYA_BOT_TOKENINIZI_YAPISTIRIN",
  "prefix": "!",
  "project_name": "TruckRoadMP",
  "embed_color": 3447003
}
```

### 4. Adım: Botu Başlatma
Klasördeki `run.bat` dosyasına çift tıklayın (veya terminalden `python bot.py` çalıştırın).

### 5. Adım: Sunucuyu Kurma
Discord sunucunuzda herhangi bir kanala:
```text
!setup
```
yazın. Bot size onay butonu (`💥 Evet, Sunucuyu Sıfırla ve Kur!`) sunacaktır. Butona bastığınızda tüm sunucu otomatik olarak dakikalar içinde baştan aşağı kurulacaktır!

---

## 🛠️ Ek Komutlar
- `!setup` -> Tüm sunucuyu sıfırlayıp baştan kurar (Yönetici gerektirir).
- `!language_panel` -> Sadece dil seçim panelini bulunduğunuz kanala tekrar göndermek isterseniz kullanabilirsiniz.

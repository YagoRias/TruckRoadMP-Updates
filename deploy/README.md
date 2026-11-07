# TruckRoadMP VDS 7/24 Server Dağıtım ve Watchdog Kılavuzu (HidenCloud Olivia)

Bu klasör, **TruckRoadMP Dedicated Multiplayer Sunucusu**'nun Linux VDS sunucularında (özellikle `olivia.hidencloud.com`) 7/24 kesintisiz, otomatik yeniden başlatmalı (systemd watchdog) ve saatlik otomatik veritabanı yedeklemeli olarak çalıştırılması için gerekli tüm üretim yapılandırmalarını içerir.

---

## 📁 Dosyalar

1. **`truckroad-server.service`**: Linux `systemd` servis dosyası. Çökme veya sunucu yeniden başlatma durumunda 3 saniye içinde sunucuyu otomatik olarak ayağa kaldırır.
2. **`vds_watchdog_backup.sh`**: 7/24 izleme ve otomatik yedekleme betiği:
   - Sunucu sürecini ve `UDP 24699` portunun dinlenip dinlenmediğini denetler.
   - Her saat başı `accounts.json`, `bans_and_roles.json` ve `accounts.db` dosyalarını sıkıştırarak `/var/backups/truckroad/` dizinine tarih/saat damgalı olarak yedekler.
   - 7 günden eski yedekleri otomatik olarak temizleyerek disk dolmasını engeller.
3. **`setup_vds_watchdog.sh`**: Tek komutla tüm kurulumu, sistemd kaydını, cronjob ve UFW güvenlik duvarı ayarlarını (UDP 24699, TCP 8080) yapan otomasyon betiği.

---

## 🚀 HidenCloud Olivia Üzerinde 1-Komutla Kurulum

Sunucunuza SSH ile bağlandıktan sonra:

```bash
# 1. Betiği çalıştırılabilir yapın ve kurulumu başlatın
chmod +x deploy/setup_vds_watchdog.sh
sudo ./deploy/setup_vds_watchdog.sh

# 2. Linux için derlenen truckroad-server ikili dosyasını hedef dizine kopyalayın
sudo cp target/release/truckroad-server /opt/truckroad/server/truckroad-server
sudo chmod +x /opt/truckroad/server/truckroad-server

# 3. Servisi başlatın
sudo systemctl start truckroad-server.service

# 4. Durumu ve canlı logları kontrol edin
sudo systemctl status truckroad-server.service
sudo journalctl -u truckroad-server.service -f
```

---

## 🛠️ Yönetim Komutları

| Eylem | Komut |
| :--- | :--- |
| **Sunucuyu Başlat** | `sudo systemctl start truckroad-server.service` |
| **Sunucuyu Durdur** | `sudo systemctl stop truckroad-server.service` |
| **Sunucuyu Yeniden Başlat** | `sudo systemctl restart truckroad-server.service` |
| **Canlı Logları Takip Et** | `sudo journalctl -u truckroad-server.service -f` |
| **Watchdog Loglarını İncele** | `tail -f /var/log/truckroad_watchdog.log` |
| **Veritabanı Yedeklerini Gör** | `ls -lh /var/backups/truckroad/` |

# TruckRoadMP - Euro Truck Simulator 2 Custom Multiplayer

TruckRoadMP is a high-performance, modular multiplayer framework and modification for **Euro Truck Simulator 2 (ETS2)**, built using modern C++17, Rust, DirectX 11 Hooking, and low-latency UDP networking with Area-of-Interest (AOI) spatial partitioning.

---

## 🚀 Quick Start (Nasıl Çalıştırılır?)

### 1. %100 Saf C++ DirectX 11 Yerel Başlatıcı (Önerilen):
Ana dizindeki **[`TruckRoadLauncher.exe`](file:///d:/TruckRoadMP/TruckRoadLauncher.exe)** dosyasına çift tıklayın:
* **%0 Web, %0 HTML, %0 Tarayıcı:** Tamamen saf C++17 ve DirectX 11 donanım hızlandırmalı grafik motoru ile çalışır.
* **1.8 MB Tek Bağımsız Dosya:** Açılış süresi 20 milisaniyedir, 60-144 FPS akıcı oyun motoru render'ı kullanır.
* Tıpkı TruckersMP'deki gibi sol menü, haber kartları, etkinlikler, sunucu tarayıcısı ve devasa **"OYNA"** butonuna sahiptir.
* Tek tıkla yerel sunucuyu açar, ETS2'yi başlatır ve `TruckRoadClient.dll`i enjekte eder.

### 2. Konsol Başlatıcı:
`scripts\start_mp.bat` dosyasını çift tıklayarak doğrudan oyunu açabilirsiniz.

---

## 🎮 Oyun İçi Kontroller (In-Game Controls)

Mod oyuna enjekte olduğunda oyunun içine entegre olan DirectX 11 arayüzü aktif olur:

| Tuş | İşlev |
|---|---|
| **TAB** | **Oyuncu Listesi & Menü:** Sunucudaki sürücüler, mesafeleri, hızları. Alt bardaki **AYARLAR** butonu ile ayar menüsü açılır. |
| **Sağ Tık (RMB)** | **Fare İmleci:** TAB açıkken sağ tıklayarak imleci serbest bırakır ve butonlara tıklayabilirsiniz. |
| **T** | **Multiplayer Chat:** Global, Yerel ve Sistem sohbet kanalları. |
| **X / V** | **CB Telsiz (Voice Chat):** Bas-konuş ile 500m menzilli telsiz yayını (Radyo bip efektli). |
| **ESC** | Açık olan pencereleri ve modalları kapatır. |

---

## 📁 Proje Klasör Yapısı

```
d:\TruckRoadMP/
├── bin/                          # Derlenmiş çalıştırılabilir dosyalar (.exe, .dll)
│   ├── TruckRoadClient.dll       # ETS2 DirectX 11 Hook + ImGui + Telemetry DLL
│   ├── truckroad-server.exe      # Dedicated multiplayer sunucu
│   └── truckroad-launcher.exe    # DLL enjektör ve Steam başlatıcı
│
├── client/                       # C++17 Oyun İstemcisi & Hook Modülü
│   ├── include/                  # DirectX hook, GUI, telemetry ve ağ başlıkları
│   ├── src/                      # D3D11 Present hook, ImGui render ve telemetry okuyucu
│   ├── deps/                     # Dear ImGui ve MinHook kütüphaneleri
│   └── CMakeLists.txt            # CMake derleme dosyası
│
├── server/                       # Rust Dedicated Multiplayer Sunucusu
│   ├── src/main.rs               # 30 Hz tick döngüsü, UDP dinleyici
│   ├── src/spatial.rs            # Area-of-Interest (AOI) harita ızgara bölümleme
│   └── src/session.rs            # Oyuncu oturumları, ping ve zaman aşımı takibi
│
├── launcher/                     # Rust Başlatıcı & Enjektör
│   ├── src/main.rs               # Süreç izleme ve kullanıcı arayüzü
│   └── src/injector.rs           # Windows API (CreateRemoteThread) DLL enjektörü
│
├── shared/                       # C++ ve Rust ortak ikili ağ protokolü
│   └── src/packet.rs             # Senkronizasyon, el sıkışma, chat paketleri
│
├── docs/                         # Teknik dokümanlar
│   ├── ARCHITECTURE.md           # Sistem mimarisi ve Prism3D actor yol haritası
│   └── PROTOCOL.md               # Ağ paketi ve bayrak (flags) özellikleri
│
└── scripts/                      # Yardımcı çalıştırma ve derleme betikleri
    ├── start_mp.bat              # Sunucu + Başlatıcıyı tek tıkla çalıştırır
    ├── run_server.bat            # Yalnızca sunucuyu çalıştırır
    ├── build_all.bat             # Tüm projeyi sıfırdan derler
    └── test_telemetry.ps1        # Canlı ETS2 telemetri teşhis aracı
```

---

## 🛠️ Sıfırdan Tekrar Derleme (Build)

Bilgisayarınızda kurulu olan CMake, Ninja, GCC ve Rust ile tüm projeyi yeniden derlemek için:
```cmd
scripts\build_all.bat
```
Bu betik hem Rust bileşenlerini (`shared`, `server`, `launcher`) hem de C++ DirectX hook istemcisini (`TruckRoadClient.dll`) derleyip `bin/` klasörüne kopyalar.

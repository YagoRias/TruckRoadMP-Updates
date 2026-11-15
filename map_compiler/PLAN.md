# TruckRoadMP Master Map Compiler Plan (20x20 Sectors, No-DLC, Native ETS 2 Binary)

Detaylı çalışma planı ve alt ajan sorumlulukları:
- Çalışma dizini: `d:\TruckRoadMP\map_compiler\`
- Nihai mod çıktısı: `C:\Users\demir\Documents\Euro Truck Simulator 2\mod\truckroad_map.scs`
- Aşamalar:
  - Aşama 0: Format 907 ikili çözümleme (`binary-format-re`) + HashFS v2 / `ETS2MAP` Sıfır-DLC kataloglama (`scs-catalog-curator`)
  - Aşama 1: Blender + SCS `.pmd/.pmg/.pmc` özel köprü/rampa varlıkları (`custom-scs-assets`) + 20x20 Sektör Master Topoloji & Yol Hiyerarşisi (`map-topology-architect`)
  - Aşama 2: Prosedürel Harita Derleyicisi & Paketleyici (`binary-compiler-builder`)
  - Aşama 3: Bağımsız doğrulama + ETS 2 `game.log.txt` harita yükleme kanıtı (`qa-verifier`)

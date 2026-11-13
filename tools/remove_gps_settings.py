"""Ayar panelinden kaldirilan F3 GPS onay kutularini (satir bazli) temizler."""
import sys

path = r"D:\TruckRoadMP\client\src\gui.cpp"
with open(path, "r", encoding="utf-8", newline="") as f:
    lines = f.readlines()

start = None
for i, ln in enumerate(lines):
    if "GPS Navigasyonunda Diger Oyunculari Goster" in ln:
        start = i
        break
if start is None:
    print("UYARI: baslangic bulunamadi")
    sys.exit(1)

# "if (m_show_gps_player_dots || m_show_gps_roads) {" blogunu ve icindekilerini at
end = None
depth = 0
for i in range(start, len(lines)):
    depth += lines[i].count("{") - lines[i].count("}")
    if depth == 0 and i > start:
        end = i
        break
if end is None:
    print("UYARI: blok sonu bulunamadi")
    sys.exit(1)

new = ('                ImGui::TextDisabled("%s", loc("F3 GPS ekrani kullanilmaz - oyunun kendi haritasi '
       'gosterilir. Oyuncular M ile acilan tam ekran haritada gorunur.", "The F3 GPS overlay is not used - '
       'the game shows its own map. Players appear on the full screen map (M key)."));\n')

lines[start:end + 1] = [new]

with open(path, "w", encoding="utf-8", newline="") as f:
    f.writelines(lines)

print("F3 GPS ayar onay kutulari kaldirildi (satir %d..%d)" % (start + 1, end + 1))

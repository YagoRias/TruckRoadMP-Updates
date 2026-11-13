"""F3 GPS ayar blogunu duzgun sekilde kaldirir (blok parantezleri korunur)."""
import sys

path = r"D:\TruckRoadMP\client\src\gui.cpp"
with open(path, "r", encoding="utf-8", newline="") as f:
    lines = f.readlines()

# Mevcut (bozuk) durum: "F3 GPS ekrani kullanilmaz" satiri + yalniz "}" var.
# Kaynak: git HEAD surumu - dogru blogu oradan alip yerine koyuyoruz.
import subprocess
orig = subprocess.run(
    ["git", "-C", r"D:\TruckRoadMP", "show", "HEAD:client/src/gui.cpp"],
    capture_output=True, text=True, encoding="utf-8").stdout.splitlines(True)

o_start = None
for i, ln in enumerate(orig):
    if "GPS Navigasyonunda Diger Oyunculari Goster" in ln:
        o_start = i
        break
if o_start is None:
    print("UYARI: HEAD icinde blok bulunamadi")
    sys.exit(1)

# HEAD'deki blogun sonu: "if (...) {" satirindan sonraki ilk "}" satiri.
o_if = None
for j in range(o_start, min(o_start + 20, len(orig))):
    if "m_show_gps_player_dots || m_show_gps_roads) {" in orig[j]:
        o_if = j
        break
if o_if is None:
    print("UYARI: HEAD icinde if blogu bulunamadi")
    sys.exit(1)

o_end = None
for j in range(o_if + 1, min(o_if + 30, len(orig))):
    if orig[j].strip() == "}":
        o_end = j
        break
if o_end is None:
    print("UYARI: HEAD blogun sonu bulunamadi")
    sys.exit(1)

new_block = [
    '                ImGui::TextDisabled("%s", loc("F3 GPS ekrani kullanilmaz - oyunun kendi haritasi '
    'gosterilir. Oyuncular M ile acilan tam ekran haritada gorunur.", "The F3 GPS overlay is not used - '
    'the game shows its own map. Players appear on the full screen map (M key)."));\n',
]
new_block.extend(orig[o_start + 6:o_end + 1])  # dunnya haritasi ayarlari + F3 durum blogu

# Mevcut dosyada hedef blogu bul (bozuk hali) ve degistir.
c_start = None
for i, ln in enumerate(lines):
    if "F3 GPS ekrani kullanilmaz" in ln:
        c_start = i
        break
if c_start is None:
    print("UYARI: mevcut dosyada hedef bulunamadi")
    sys.exit(1)

c_end = c_start
while lines[c_end].strip() != "}":
    c_end += 1

lines[c_start:c_end + 1] = new_block

with open(path, "w", encoding="utf-8", newline="") as f:
    f.writelines(lines)

print("F3 GPS ayar blogu duzeltildi: %d satir -> %d satir" % (c_end - c_start + 1, len(new_block)))

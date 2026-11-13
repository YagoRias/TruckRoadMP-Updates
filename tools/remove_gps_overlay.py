"""gui.cpp icinden render_gps_dots fonksiyonunu ve cagri tamamen kaldirir.

F3 Route Advisor uzerine cizilen sahte GPS ekrani (yerel arac ikonu + oyuncu
noktalari + kenar oklari) tamamen placeholder oldugu icin kaldiriliyor.
"""
import re, sys

path = r"D:\TruckRoadMP\client\src\gui.cpp"
with open(path, "r", encoding="utf-8", newline="") as f:
    src = f.read()

# 1) Cagriyi kaldir
before = src
src = src.replace("        render_gps_dots(net, telemetry);\r\n", "")
src = src.replace("        render_gps_dots(net, telemetry);\n", "")
if src == before:
    print("UYARI: cagri bulunamadi")

# 2) Fonksiyonu kaldir (acilis parantezinden eslesen kapanis parantezine kadar)
m = re.search(r"\nvoid GuiOverlay::render_gps_dots\(", src)
if not m:
    print("UYARI: fonksiyon bulunamadi")
    sys.exit(1)

start = m.start() + 1
i = src.index("{", m.end())
depth = 0
while True:
    if src[i] == "{":
        depth += 1
    elif src[i] == "}":
        depth -= 1
        if depth == 0:
            break
    i += 1
end = i + 1
while end < len(src) and src[end] in "\r\n":
    end += 1

removed = src[start:end]
src = src[:start] + src[end:]

with open(path, "w", encoding="utf-8", newline="") as f:
    f.write(src)

print("render_gps_dots kaldirildi: %d karakter" % len(removed))

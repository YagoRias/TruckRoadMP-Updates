#!/usr/bin/env python3
"""Removes the DX11 wireframe vehicle renderer from gui.cpp / gui.hpp."""
import re
import sys

GUI = r"D:\TruckRoadMP\client\src\gui.cpp"
HPP = r"D:\TruckRoadMP\client\include\gui.hpp"

with open(GUI, "r", encoding="utf-8") as f:
    src = f.read()
lines = src.split("\n")

# 1) locate the wireframe function and remove it completely
start = None
for i, line in enumerate(lines):
    if line.startswith("static void DrawProjectedVehicle3DBox("):
        start = i
        break
if start is None:
    print("ERROR: DrawProjectedVehicle3DBox not found")
    sys.exit(1)

depth = 0
end = None
seen_open = False
for i in range(start, len(lines)):
    depth += lines[i].count("{") - lines[i].count("}")
    if lines[i].count("{"):
        seen_open = True
    if seen_open and depth == 0:
        end = i
        break
if end is None:
    print("ERROR: could not find the end of the wireframe function")
    sys.exit(1)
print("removing DrawProjectedVehicle3DBox: lines %d..%d" % (start + 1, end + 1))
del lines[start:end + 1]
# drop a possible double blank line left behind
while start < len(lines) and lines[start].strip() == "" and start > 0 and lines[start - 1].strip() == "":
    del lines[start]

src = "\n".join(lines)

# 2) remove the call sites (if (draw_3d) { DrawProjectedVehicle3DBox(...); })
src, n = re.subn(
    r"[ \t]*if \(draw_3d\) \{\s*\n\s*DrawProjectedVehicle3DBox\((?:[^;]*?)\);\s*\n\s*\}\n",
    "",
    src,
)
print("removed call sites:", n)

# 3) remove the draw_3d flag
src, n = re.subn(r"[ \t]*bool draw_3d = m_show_3d_vehicles;\n", "", src)
print("removed draw_3d flag:", n)

# 4) remove the settings checkbox for the 3D wireframe vehicles
src, n = re.subn(
    r"[ \t]*ImGui::Checkbox\(loc\(\"Oyun Duzleminde Diger Oyuncu Araclarini 3B Goster\", \"Show Other Players' Vehicles in 3D\"\), &m_show_3d_vehicles\);\n",
    "",
    src,
)
print("removed settings checkbox:", n)

# 5) variables that were only used by the wireframe
for dead in ("        float rear_len = (p.last_sync.flags & FLAG_TRAILER_ATTACHED) ? 13.5f : 4.2f;\n",
             "            float cab_height = 3.8f;\n"):
    if dead in src:
        src = src.replace(dead, "")

with open(GUI, "w", encoding="utf-8", newline="") as f:
    f.write(src)

# 6) header: drop the member and the accessor
with open(HPP, "r", encoding="utf-8") as f:
    hpp = f.read()
hpp, n = re.subn(r"[ \t]*bool m_show_3d_vehicles = true;\n", "", hpp)
print("removed member:", n)
hpp, n = re.subn(r"[ \t]*bool show_3d_vehicles\(\) const \{ return m_show_3d_vehicles; \}\n", "", hpp)
print("removed accessor:", n)
with open(HPP, "w", encoding="utf-8", newline="") as f:
    f.write(hpp)

print("done")

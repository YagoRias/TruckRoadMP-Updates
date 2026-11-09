#!/usr/bin/env python3
"""
TruckRoadMP - High-Performance Binary Road Network Generator
Parses SCS Prism3D europe-nodes.json and europe-roads.json from ETS2MAP dataset
to generate a compact, fast-loading 1.7 MB binary road database (roads.bin) for DirectX 11 radar projection.
"""

import json
import struct
import os
import sys

def main():
    nodes_file = r"C:\Users\demir\Desktop\ETS2MAP\ETS2MAP\europe-nodes.json"
    roads_file = r"C:\Users\demir\Desktop\ETS2MAP\ETS2MAP\europe-roads.json"

    if not os.path.exists(nodes_file) or not os.path.exists(roads_file):
        print(f"[ERROR] Required datasets not found at {nodes_file}")
        sys.exit(1)

    print("[*] Loading European node coordinates...")
    nodes = {}
    with open(nodes_file, "r", encoding="utf-8") as f:
        for n in json.load(f):
            nodes[n["uid"]] = (float(n["x"]), float(n["y"]))

    print(f"[+] Loaded {len(nodes)} 3D nodes.")

    print("[*] Resolving road segments...")
    segments = []
    with open(roads_file, "r", encoding="utf-8") as f:
        for r in json.load(f):
            s_uid = r.get("startNodeUid")
            e_uid = r.get("endNodeUid")
            if s_uid in nodes and e_uid in nodes:
                x1, z1 = nodes[s_uid]
                x2, z2 = nodes[e_uid]
                segments.append((x1, z1, x2, z2))

    print(f"[+] Successfully resolved {len(segments)} road segments.")

    # Header: Magic "ROAD" (0x524F4144), Version 1, Count
    header = struct.pack("<III", 0x524F4144, 1, len(segments))
    body = bytearray()
    for x1, z1, x2, z2 in segments:
        body.extend(struct.pack("<ffff", x1, z1, x2, z2))

    data = header + body

    targets = [
        r"D:\TruckRoadMP\bin\roads.bin",
        r"D:\TruckRoadMP\assets\roads.bin",
        r"D:\TruckRoadMP\client\build\bin\roads.bin",
    ]

    for t in targets:
        os.makedirs(os.path.dirname(t), exist_ok=True)
        with open(t, "wb") as f:
            f.write(data)
        print(f"[SUCCESS] Wrote {len(segments)} road segments ({len(data)} bytes) -> {t}")

if __name__ == "__main__":
    main()

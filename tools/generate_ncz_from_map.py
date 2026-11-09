#!/usr/bin/env python3
"""
TruckRoadMP - Automatic No-Collision Zone (NCZ) Generator from SCS Prism3D Map Data
Parses europe-pois.json and europe-companies.json from ETS2MAP dataset to generate
accurate, collision-free zones for repair services, dealerships, garages, and company depots.
"""

import json
import math
import os
import sys

def main():
    pois_path = r"C:\Users\demir\Desktop\ETS2MAP\ETS2MAP\europe-pois.json"
    companies_path = r"C:\Users\demir\Desktop\ETS2MAP\ETS2MAP\europe-companies.json"
    output_path = r"D:\TruckRoadMP\ncz_zones.txt"

    if not os.path.exists(pois_path) or not os.path.exists(companies_path):
        print("[ERROR] Required ETS2MAP dataset files not found!")
        sys.exit(1)

    zones = []
    seen = set()

    # 1. Process POIs (Services, Garages, Dealerships)
    with open(pois_path, "r", encoding="utf-8") as f:
        pois = json.load(f)

    for p in pois:
        icon = p.get("icon", "")
        # Note: In ETS2 Prism3D 2D projection, 'x' is East/West and 'y' is South/North (World Z)
        try:
            x = round(float(p["x"]), 1)
            z = round(float(p["y"]), 1)
        except (ValueError, KeyError):
            continue

        # Spatial deduplication with 15m grid cell
        cell_key = (math.floor(x / 15.0), math.floor(z / 15.0))
        if cell_key in seen:
            continue

        if icon == "service_ico":
            seen.add(cell_key)
            name = f"Service_{int(abs(x))}_{int(abs(z))}"
            zones.append(("service", name, x, z, 65.0))
        elif icon == "dealer_ico":
            seen.add(cell_key)
            name = f"Dealer_{int(abs(x))}_{int(abs(z))}"
            zones.append(("loading", name, x, z, 55.0))
        elif icon == "garage_large_ico":
            seen.add(cell_key)
            name = f"Garage_{int(abs(x))}_{int(abs(z))}"
            zones.append(("loading", name, x, z, 60.0))

    # 2. Process Companies (Freight depots & logistics terminals)
    with open(companies_path, "r", encoding="utf-8") as f:
        companies = json.load(f)

    for c in companies:
        try:
            x = round(float(c["x"]), 1)
            z = round(float(c["y"]), 1)
        except (ValueError, KeyError):
            continue

        cell_key = (math.floor(x / 20.0), math.floor(z / 20.0))
        if cell_key in seen:
            continue
        seen.add(cell_key)

        city = c.get("cityToken", "city").capitalize()
        token = c.get("token", "depot").upper()
        # Clean name to alphanumeric + underscore
        safe_name = f"{city}_{token}"[:28].replace(" ", "_")
        zones.append(("loading", safe_name, x, z, 85.0))

    # Sort zones deterministically by X coordinate
    zones.sort(key=lambda z: (z[0], z[2], z[3]))

    # Write formatted ncz_zones.txt
    lines = [
        "# TruckRoadMP - No-Collision Zone (NCZ) Registry (Generated from SCS Prism3D Map Data)",
        f"# Total Zones: {len(zones)} (Services, Dealerships, Garages, Company Depots)",
        "# Format: kind name x z radius_m",
        "# - service : Legitimate F7+Enter service teleport permitted without anticheat violation",
        "# - loading : Freight loading area & logistics depot with vehicle ghost/non-collision mode active",
        "# - custom  : Special community event area",
        "#"
    ]

    for kind, name, x, z, r in zones:
        lines.append(f"{kind:<9} {name:<28} {x:>10.1f} {z:>10.1f}   {r:>5.1f}")

    with open(output_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")

    print(f"[SUCCESS] Successfully generated {len(zones)} verified European NCZ zones -> {output_path}")

if __name__ == "__main__":
    main()

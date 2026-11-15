import struct, glob, os
from pathlib import Path

src = Path(r"d:\TruckRoadMP\map_compiler\_re_probe.py").read_text()
ns = {}
exec(src.split("root = ")[0], ns)
parse_item = ns["parse_item"]

base_dir = Path(r"C:\Users\demir\Documents\Euro Truck Simulator 2\mod\user_map\map\europe")

def parse_grid(buf, p):
    mc = struct.unpack_from("<H", buf, p)[0]; p += 2 + mc * 10
    cc = struct.unpack_from("<H", buf, p)[0]; p += 2 + cc * 4
    w, h = struct.unpack_from("<HH", buf, p); p += 4
    qc = struct.unpack_from("<I", buf, p)[0]; p += 4 + qc * 4
    vc = struct.unpack_from("<I", buf, p)[0]; p += 4 + vc * 16
    nc = struct.unpack_from("<I", buf, p)[0]; p += 4 + nc * 16
    return p

def load_sec_items(sec):
    items = {}
    for ext in (".base", ".aux"):
        b = (base_dir / (sec + ext)).read_bytes()
        ic = struct.unpack_from("<I", b, 16)[0]
        pos = 20
        for _ in range(ic):
            t, nxt = parse_item(b, pos)
            uid = struct.unpack_from("<Q", b, pos + 4)[0]
            items[uid] = (ext, t, b[pos:nxt])
            pos = nxt
    return items

dfs = sorted(base_dir.glob("*.data"), key=lambda p: p.stat().st_size)
ok = 0
for df in dfs:
    dd = df.read_bytes()
    if len(dd) == 24 and struct.unpack_from("<q", dd, 16)[0] == -1:
        ok += 1
        continue
    items = load_sec_items(df.stem)
    pos = 16
    rec_idx = 0
    try:
        while pos < len(dd):
            uid = struct.unpack_from("<Q", dd, pos)[0]
            if uid == 0xFFFFFFFFFFFFFFFF:
                pos += 8
                break
            if uid not in items:
                raise RuntimeError(f"Unknown UID {uid:#x} at {pos:#x}")
            ext, itype, raw_item = items[uid]
            if itype == 3: # RoadItem
                q = parse_grid(dd, pos + 0x62)
                q = parse_grid(dd, q + 82)
                sc = struct.unpack_from("<I", dd, q + 42)[0]
                if sc > 1000:
                    raise RuntimeError(f"RoadItem huge sc={sc} at {pos:#x}")
                p2 = q + 46 + sc * 20
                cnt0 = struct.unpack_from("<I", dd, p2)[0]
                if cnt0 > 1000:
                    raise RuntimeError(f"RoadItem huge cnt0={cnt0} at {pos:#x}")
                cnt1 = struct.unpack_from("<I", dd, p2 + 4 + 8 * cnt0)[0]
                if cnt1 > 1000:
                    raise RuntimeError(f"RoadItem huge cnt1={cnt1} at {pos:#x}")
                pos = p2 + 8 + 8 * (cnt0 + cnt1) + 48
            elif itype == 4: # PrefabItem
                q = pos + 400
                for _ in range(6):
                    q = parse_grid(dd, q)
                pos = q
            else:
                raise KeyError(f"Data itype={itype} uid={uid:#x}")
            rec_idx += 1
        if pos != len(dd):
            raise RuntimeError(f"EOF mismatch {pos} != {len(dd)}")
        ok += 1
    except Exception as e:
        print(f"STOP at {df.name} (size={len(dd)}, ok={ok}/{len(dfs)}) rec={rec_idx} pos={pos:#x}: {e}")
        for i in range(0, min(len(dd) - pos, 320), 16):
            ch = dd[pos+i:pos+i+16]
            print(f"  {pos+i:05x} (+{i:03x}): {' '.join(f'{b:02x}' for b in ch)}")
        break
else:
    print(f"ALL {ok} .data FILES PARSED!")

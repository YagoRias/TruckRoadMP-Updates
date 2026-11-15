import os, sys, struct, glob

ALPHABET = "\x000123456789abcdefghijklmnopqrstuvwxyz_"
def dec_tok(val: int) -> str:
    if val == 0: return ""
    c = []
    while val:
        c.append(ALPHABET[val % 38])
        val //= 38
    return "".join(c)

def hexdump(data: bytes, base=0, limit=256):
    for i in range(0, min(len(data), limit), 16):
        chunk = data[i:i+16]
        hexs = " ".join(f"{x:02x}" for x in chunk)
        asc = "".join(chr(x) if 32 <= x < 127 else "." for x in chunk)
        print(f"    {base+i:04x}: {hexs:<48} {asc}")

def parse_item(data, pos):
    itype, uid = struct.unpack_from("<IQ", data, pos)
    kmin = struct.unpack_from("<5f", data, pos + 12)
    kmax = struct.unpack_from("<5f", data, pos + 32)
    flags, vdist = struct.unpack_from("<IB", data, pos + 52)
    p = pos + 57

    if itype == 8: # CutPlaneItem
        ncnt = struct.unpack_from("<I", data, p)[0]; p += 4
        p += 8 * ncnt
        return itype, p

    if itype == 5: # ModelItem
        model, look, var, add_cnt = struct.unpack_from("<QQQI", data, p)
        p += 28 + 8 * add_cnt + 36
        return itype, p

    if itype == 2: # BuildingsItem
        scheme, look_ov, n0, n1, length, seed, stretch, cnt = struct.unpack_from("<QQQQfIfI", data, p)
        if cnt > 10000:
            raise RuntimeError(f"BuildingsItem huge cnt={cnt} at {pos:#x}")
        p += 48 + 4 * cnt
        return itype, p

    if itype == 44: # CurveItem
        mask = struct.unpack_from("<I", data, p + 36)[0]
        p += 40
        for _ in range(mask.bit_count()):
            cnt = struct.unpack_from("<I", data, p + 76)[0]
            if cnt > 5000:
                raise RuntimeError(f"CurveItem huge cnt={cnt} at {pos:#x}")
            p += 80 + 4 * cnt + 20
        return itype, p

    if itype == 46: # CutsceneItem
        tag_cnt = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * tag_cnt
        node_uid, u1, u2 = struct.unpack_from("<QII", data, p); p += 16
        if u2 > 10:
            raise RuntimeError(f"CutsceneItem huge u2={u2} at {pos:#x}")
        p += 4 * u2
        sc = struct.unpack_from("<I", data, p)[0]; p += 4
        for _ in range(sc):
            sl = struct.unpack_from("<Q", data, p)[0]; p += 8 + sl
        c1 = struct.unpack_from("<I", data, p)[0]; p += 4 + 16 * c1
        u3, c2 = struct.unpack_from("<II", data, p); p += 8
        for _ in range(c2):
            sl = struct.unpack_from("<Q", data, p)[0]; p += 8 + sl
            c3 = struct.unpack_from("<I", data, p)[0]; p += 4 + 16 * c3
        return itype, p

    if itype == 3: # RoadItem
        # Tentative fixed 269 bytes (57 + 212) - check counts!
        # Let's check offsets inside 212 bytes!
        p += 212
        return itype, p

    if itype == 4: # PrefabItem
        # p+0..16: model(8), variant(8)
        # p+16: add_cnt(4), then add_cnt * 8, then node_cnt(4), node_cnt * 8
        add_cnt = struct.unpack_from("<I", data, p + 16)[0]
        p += 20 + 8 * add_cnt
        node_cnt = struct.unpack_from("<I", data, p)[0]
        p += 4 + 8 * node_cnt
        slave_cnt = struct.unpack_from("<I", data, p)[0]; p += 4
        if slave_cnt > 500:
            raise RuntimeError(f"PrefabItem slave_cnt={slave_cnt} at {pos:#x}")
        p += 8 * slave_cnt + 18 + 12 * node_cnt
        return itype, p

    if itype == 1: # TerrainItem
        # p is pos+57 (0x39). Side 0 is at p+0x52 (pos+0x8b), Side 1 at p+0xa0, stamp_cnt at p+0xee
        sc = struct.unpack_from("<I", data, p + 0xee)[0]
        if sc > 10000:
            raise RuntimeError(f"TerrainItem huge stamp_cnt={sc} at {pos:#x}")
        q = p + 0xf2 + sc * 20
        for side in range(2):
            mc = struct.unpack_from("<H", data, q)[0]; q += 2 + mc * 10
            cc = struct.unpack_from("<H", data, q)[0]; q += 2 + cc * 4
            w, h = struct.unpack_from("<HH", data, q); q += 4
            qc = struct.unpack_from("<I", data, q)[0]; q += 4 + qc * 4
            vc = struct.unpack_from("<I", data, q)[0]; q += 4 + vc * 16
            nc = struct.unpack_from("<I", data, q)[0]; q += 4 + nc * 16
        return itype, q + 32

    if itype == 9: # MoverItem
        tag_cnt = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * tag_cnt
        p += 24 + 16 # model, look, var, 3f, u32
        lc = struct.unpack_from("<I", data, p)[0]; p += 4 + 4 * lc
        nc = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * nc
        return itype, p

    if itype == 11: # EnvAreaItem
        return itype, p + 36 # w(f), h(f), 20B, node_uid(Q)

    if itype == 12: # CityItem
        return itype, p + 24 # city_tok(Q), width(f), height(f), node_uid(Q)

    if itype == 18: # MapOverlayItem
        return itype, p + 16 # name(Q), node_uid(Q)

    if itype == 19: # FerryItem
        return itype, p + 36 # ferry_port(Q), prefab_uid(Q), node_uid(Q), unload_offset(3f)

    if itype == 22: # GarageItem
        cc = struct.unpack_from("<I", data, p + 28)[0] # city(Q), type(I), node(Q), prefab(Q), cnt(I), children[cnt](Q)
        return itype, p + 32 + 8 * cc

    if itype == 34: # TriggerItem
        tag_cnt = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * tag_cnt
        nc = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * nc
        ac = struct.unpack_from("<I", data, p)[0]; p += 4
        for _ in range(ac):
            tok, has_p = struct.unpack_from("<Qi", data, p); p += 12
            if has_p == -1:
                pass
            elif has_p >= 0:
                p += 4 * has_p
                sc = struct.unpack_from("<I", data, p)[0]; p += 4
                for _ in range(sc):
                    sl = struct.unpack_from("<Q", data, p)[0]; p += 8 + sl
                tcnt = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * tcnt + 8
            else:
                raise RuntimeError(f"TriggerItem strange has_p={has_p} at {pos:#x}")
        if nc == 1:
            p += 4 # radius f32
        return itype, p

    if itype == 36: # SignItem
        model, node_uid, look, variant, board_cnt = struct.unpack_from("<QQQQB", data, p)
        p += 33 + board_cnt * 24
        slen = struct.unpack_from("<Q", data, p)[0]; p += 8
        if slen > 1000:
            raise RuntimeError(f"SignItem huge slen={slen} at {pos:#x}")
        if slen > 0:
            p += slen
            c1 = struct.unpack_from("<I", data, p)[0]; p += 4
            if c1 > 200:
                raise RuntimeError(f"SignItem huge c1={c1} at {pos:#x}")
            for _ in range(c1):
                tok, kind = struct.unpack_from("<QB", data, p); p += 9
                if kind & ~3:
                    raise RuntimeError(f"SignItem unknown c1 kind={kind} at {pos:#x}")
                if kind & 1:
                    p += 2
                if kind & 2:
                    p += 8
            c2 = struct.unpack_from("<I", data, p)[0]; p += 4
            if c2 > 200:
                raise RuntimeError(f"SignItem huge c2={c2} at {pos:#x}")
            for _ in range(c2):
                p += 12 # i16 + u16 + u64
                ac = struct.unpack_from("<I", data, p)[0]; p += 4
                for _ in range(ac):
                    at = struct.unpack_from("<H", data, p)[0]; p += 2
                    if at == 1:
                        p += 5 # u32 idx + u8 bool
                    elif at in (2, 3, 4):
                        p += 8 # u32 idx + 4B val
                    elif at == 6:
                        p += 12 # u32 idx + u64 token
                    elif at == 5:
                        p += 4 # u32 idx
                        tl = struct.unpack_from("<Q", data, p)[0]; p += 8 + tl
                    else:
                        raise RuntimeError(f"SignItem unknown attr_type={at} at {p-2:#x}")
        return itype, p

    if itype == 6: # CompanyItem
        cnt = struct.unpack_from("<I", data, p + 32)[0] # city(Q), prefab_uid(Q), overlay(Q), node(Q), cnt(I)
        if cnt > 10000:
            raise RuntimeError(f"CompanyItem huge cnt={cnt} at {pos:#x}")
        return itype, p + 36 + 12 * cnt

    if itype in (7, 35): # ServicesItem, FuelPumpItem
        node_uid, prefab_uid, sub_cnt = struct.unpack_from("<QQI", data, p)
        if sub_cnt > 100:
            raise RuntimeError(f"ServicesItem huge sub_cnt={sub_cnt} at {pos:#x}")
        return itype, p + 20 + 8 * sub_cnt

    if itype == 37: # BusStopItem
        return itype, p + 24 # city_tok(Q), prefab_uid(Q), node_uid(Q)

    if itype == 38: # TrafficAreaItem
        tag_cnt = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * tag_cnt
        nc = struct.unpack_from("<I", data, p)[0]
        return itype, p + 4 + 8 * nc + 12 # traffic_rule(8) + 4 bytes

    if itype == 39: # BezierPatchItem
        q = p + 192 + 4 + 8 + 37 # 16*vec3f + x/z_tess + node_uid + 4B + 3*11B veg
        sc = struct.unpack_from("<I", data, q)[0]; q += 4 + sc * 20
        mc = struct.unpack_from("<H", data, q)[0]; q += 2 + mc * 10
        cc = struct.unpack_from("<H", data, q)[0]; q += 2 + cc * 4
        w, h = struct.unpack_from("<HH", data, q); q += 4
        qc = struct.unpack_from("<I", data, q)[0]; q += 4 + qc * 4
        vc = struct.unpack_from("<I", data, q)[0]; q += 4 + vc * 16
        nc = struct.unpack_from("<I", data, q)[0]; q += 4 + nc * 16
        return itype, q

    if itype == 40: # CompoundItem
        p += 8 # node_uid(Q)
        sub_ic = struct.unpack_from("<I", data, p)[0]; p += 4
        for _ in range(sub_ic):
            _, p = parse_item(data, p)
        sub_nc = struct.unpack_from("<I", data, p)[0]; p += 4 + 56 * sub_nc
        return itype, p

    if itype == 41: # TrajectoryItem
        nc = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * nc
        p += 8 # route_tok
        chk_cnt = struct.unpack_from("<I", data, p)[0]; p += 4
        if chk_cnt > 100:
            raise RuntimeError(f"TrajectoryItem huge chk_cnt={chk_cnt} at {pos:#x}")
        p += chk_cnt * 28
        rc = struct.unpack_from("<I", data, p)[0]; p += 4
        if rc > 100:
            raise RuntimeError(f"TrajectoryItem huge rc={rc} at {pos:#x}")
        p += rc * 16
        tc = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * tc
        return itype, p

    if itype == 42: # MapAreaItem
        nc = struct.unpack_from("<I", data, p)[0]
        return itype, p + 8 + 8 * nc # nc(I), nodes[nc](Q), color_index(I)

    if itype == 43: # FarModelItem
        # width(f), height(f), model_cnt(I), models[model_cnt]*(Q+3f=20B), child_cnt(I), children[child_cnt](Q), node_cnt(I), nodes[node_cnt](Q)
        c0 = struct.unpack_from("<I", data, p + 8)[0]
        p += 12 + 20 * c0
        c1 = struct.unpack_from("<I", data, p)[0]
        p += 4 + 8 * c1
        c2 = struct.unpack_from("<I", data, p)[0]
        p += 4 + 8 * c2
        return itype, p

    if itype == 23: # CameraPointItem
        tc = struct.unpack_from("<I", data, p)[0]
        return itype, p + 4 + 8 * tc + 8

    if itype == 45: # CameraPathItem
        tc = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * tc
        nc = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * nc
        u0 = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * u0
        c1 = struct.unpack_from("<I", data, p)[0]; p += 4 + 8 * c1
        c2 = struct.unpack_from("<I", data, p)[0]; p += 4
        if c2 == 1:
            p += 16
        elif c2 >= 2:
            p += 16 + (c2 - 1) * 40
        return itype, p + 28

    if itype == 47: # HookupItem
        sl = struct.unpack_from("<Q", data, p)[0] # name_str(Q+bytes), node_uid(Q)
        return itype, p + 8 + sl + 8

    if itype == 48: # VisibilityAreaItem
        cc = struct.unpack_from("<I", data, p + 16)[0] # node(Q), w(f), h(f), cnt(I), children[cnt](Q)
        return itype, p + 20 + 8 * cc

    if itype == 49: # GateItem
        # model(Q), node_cnt(I), nodes[nc](Q), then 2*(slen(Q)+str+i32)
        nc = struct.unpack_from("<I", data, p + 8)[0]; p += 12 + 8 * nc
        for _ in range(2):
            sl = struct.unpack_from("<Q", data, p)[0]; p += 8
            if sl > 1000:
                raise RuntimeError(f"GateItem huge sl={sl} at {pos:#x}")
            p += sl + 4
        return itype, p

    raise KeyError(itype)

root = r"C:\Users\demir\Documents\Euro Truck Simulator 2\mod\user_map\map\europe"
files = sorted(glob.glob(os.path.join(root, "*.base")) + glob.glob(os.path.join(root, "*.aux")), key=os.path.getsize)

parsed_ok = 0
for fp in files:
    data = open(fp, "rb").read()
    ic = struct.unpack_from("<I", data, 16)[0]
    pos = 20
    try:
        for idx in range(ic):
            itype, next_pos = parse_item(data, pos)
            pos = next_pos
        nc = struct.unpack_from("<I", data, pos)[0]; pos += 4
        if nc > 50000 or pos + nc * 56 + 4 > len(data):
            raise RuntimeError(f"Bad node_count={nc} at pos={pos:#x} (len={len(data)})")
        pos += nc * 56
        vc = struct.unpack_from("<I", data, pos)[0]; pos += 4
        if vc > 50000 or pos + vc * 8 != len(data):
            raise RuntimeError(f"Bad vis_child_count={vc} at pos={pos:#x} (end={pos+vc*8:#x}, len={len(data):#x})")
        parsed_ok += 1
    except Exception as e:
        print(f"STOP at {os.path.basename(fp)} (size={len(data)}, parsed_ok={parsed_ok}/{len(files)}) item {idx}/{ic} at pos={pos:#x}: {type(e).__name__}: {e}")
        hexdump(data[max(0, pos-16):pos+320], max(0, pos-16), 336)
        break
else:
    print(f"ALL {parsed_ok} FILES PARSED!")

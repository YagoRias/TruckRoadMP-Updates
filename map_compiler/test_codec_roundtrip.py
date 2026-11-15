"""End-to-end verification & byte-for-byte round-trip suite for ETS 2 map & asset codecs."""

from __future__ import annotations

import argparse
import os
import sys
import time
from collections import Counter
from pathlib import Path
from typing import Dict

from ets2_binary_codec import (
    GAME_TOKEN_EURO2,
    ITEM_TYPE_NAMES,
    decode_token,
    encode_token,
    parse_desc,
    parse_layer,
    parse_mbd,
    parse_sector_bytes,
    parse_sector_data,
    parse_sector_items,
    serialize_desc,
    serialize_layer,
    serialize_mbd,
    serialize_sector_data,
    serialize_sector_items,
)
from hashfs_v2 import HashFSv2Archive
from scs_model_codec import (
    MatFile,
    MatTexture,
    build_box_pmc,
    build_simple_pmd,
    build_static_pmg,
    format_tobj_text,
    parse_mat,
    parse_pmc,
    parse_pmd,
    parse_pmg,
    parse_ppd,
    parse_tobj_text,
    serialize_pmc,
    serialize_pmd,
    serialize_pmg,
    serialize_ppd,
)

USER_MAP_ROOT = Path(r"C:\Users\demir\Documents\Euro Truck Simulator 2\mod\user_map\map")
ETS2_DIR = Path(r"D:\Steam\steamapps\common\Euro Truck Simulator 2")


def test_tokens() -> None:
    assert encode_token("") == 0
    assert decode_token(0) == ""
    assert encode_token("euro2") == GAME_TOKEN_EURO2
    assert decode_token(GAME_TOKEN_EURO2) == "euro2"
    samples = [
        "a",
        "0",
        "_",
        "default",
        "clean",
        "ger1",
        "single_de",
        "profile112",
        "mod_ger_67",
        "scheme239",
        "a0123456789_",
    ]
    for s in samples:
        v = encode_token(s)
        assert decode_token(v) == s, f"token mismatch for {s!r}: {decode_token(v)!r}"
    print(f"[PASS] Token codec: {len(samples) + 2} token cases verified")


def test_user_map() -> Dict[int, int]:
    t0 = time.perf_counter()
    mbd_raw = (USER_MAP_ROOT / "europe.mbd").read_bytes()
    mbd = parse_mbd(mbd_raw)
    assert serialize_mbd(mbd) == mbd_raw, "user_map europe.mbd round-trip mismatch"

    sec_dir = USER_MAP_ROOT / "europe"
    bases = sorted(sec_dir.glob("*.base"))
    assert bases, f"No .base files found in {sec_dir}"

    item_counts: Counter[int] = Counter()
    ext_counts: Counter[str] = Counter()
    data_rec_counts: Counter[str] = Counter()

    for base_path in bases:
        sec_name = base_path.stem
        base_raw = base_path.read_bytes()
        aux_raw = (sec_dir / f"{sec_name}.aux").read_bytes()
        data_raw = (sec_dir / f"{sec_name}.data").read_bytes()
        desc_raw = (sec_dir / f"{sec_name}.desc").read_bytes()
        layer_raw = (sec_dir / f"{sec_name}.layer").read_bytes()

        bundle = parse_sector_bytes(
            sec_name, base_raw, aux_raw, data_raw, desc_raw, layer_raw
        )

        # Verify byte-for-byte round-trip of all 5 sector files
        assert serialize_sector_items(bundle.base) == base_raw, f"{sec_name}.base mismatch"
        assert serialize_sector_items(bundle.aux) == aux_raw, f"{sec_name}.aux mismatch"
        assert serialize_sector_data(bundle.data) == data_raw, f"{sec_name}.data mismatch"
        assert serialize_desc(bundle.desc) == desc_raw, f"{sec_name}.desc mismatch"
        assert bundle.layer is not None
        assert serialize_layer(bundle.layer) == layer_raw, f"{sec_name}.layer mismatch"

        ext_counts["base"] += 1
        ext_counts["aux"] += 1
        ext_counts["data"] += 1
        ext_counts["desc"] += 1
        ext_counts["layer"] += 1

        for it in bundle.base.items:
            item_counts[it.item_type] += 1
        for it in bundle.aux.items:
            item_counts[it.item_type] += 1
        for rec in bundle.data.records:
            data_rec_counts[type(rec).__name__] += 1

    dt = time.perf_counter() - t0
    total_files = 1 + sum(ext_counts.values())
    print(
        f"[PASS] user_map: {len(bases)} sectors ({total_files} files inc. europe.mbd) "
        f"100% byte-for-byte round-trip in {dt:.2f}s"
    )
    print(f"       distinct item types ({len(item_counts)}): {dict(sorted(item_counts.items()))}")
    print(f"       .data records: {dict(data_rec_counts)}")
    return dict(item_counts)


def test_base_map_scs() -> None:
    t0 = time.perf_counter()
    scs_path = ETS2_DIR / "base_map.scs"
    with HashFSv2Archive(str(scs_path)) as arc:
        mbd_raw = arc.read_file("map/europe.mbd")
        assert serialize_mbd(parse_mbd(mbd_raw)) == mbd_raw

        all_files = sorted(arc.list_all_files("map/europe"))
        secs = sorted(
            {
                p.rsplit(".", 1)[0]
                for p in all_files
                if p.rsplit("/", 1)[-1].startswith("sec")
            }
        )
        assert secs, "No sectors found in base_map.scs"
        item_counts: Counter[int] = Counter()
        files_checked = 1

        for sec in secs:
            base_raw = arc.read_file(sec + ".base")
            aux_raw = arc.read_file(sec + ".aux")
            data_raw = arc.read_file(sec + ".data")
            desc_raw = arc.read_file(sec + ".desc")

            bundle = parse_sector_bytes(sec, base_raw, aux_raw, data_raw, desc_raw)
            assert serialize_sector_items(bundle.base) == base_raw, f"{sec}.base mismatch"
            assert serialize_sector_items(bundle.aux) == aux_raw, f"{sec}.aux mismatch"
            assert serialize_sector_data(bundle.data) == data_raw, f"{sec}.data mismatch"
            assert serialize_desc(bundle.desc) == desc_raw, f"{sec}.desc mismatch"
            files_checked += 4

            for it in bundle.base.items:
                item_counts[it.item_type] += 1
            for it in bundle.aux.items:
                item_counts[it.item_type] += 1

    dt = time.perf_counter() - t0
    print(
        f"[PASS] base_map.scs: {len(secs)} sectors ({files_checked} files inc. europe.mbd) "
        f"100% byte-for-byte round-trip in {dt:.2f}s"
    )
    print(f"       distinct item types ({len(item_counts)}): {dict(sorted(item_counts.items()))}")


def test_model_assets(limit_per_ext: Optional[int] = 2000) -> None:
    t0 = time.perf_counter()
    scs_path = ETS2_DIR / "base.scs"
    share_path = ETS2_DIR / "base_share.scs"

    with HashFSv2Archive(str(scs_path)) as arc:
        pmds = []
        pmgs = []
        pmcs = []
        ppds = []
        for sub in ("model", "model2", "prefab", "prefab2", "vehicle"):
            files = arc.list_all_files(sub)
            pmds.extend(f for f in files if f.endswith(".pmd"))
            pmgs.extend(f for f in files if f.endswith(".pmg"))
            pmcs.extend(f for f in files if f.endswith(".pmc"))
            ppds.extend(f for f in files if f.endswith(".ppd"))

        if limit_per_ext is not None:
            pmds = pmds[:limit_per_ext]
            pmgs = pmgs[:limit_per_ext]
            pmcs = pmcs[:limit_per_ext]
            ppds = ppds[:limit_per_ext]

        for f in pmds:
            raw = arc.read_file(f)
            assert serialize_pmd(parse_pmd(raw)) == raw, f"PMD round-trip mismatch: {f}"

        for f in pmgs:
            raw = arc.read_file(f)
            assert serialize_pmg(parse_pmg(raw)) == raw, f"PMG round-trip mismatch: {f}"

        for f in pmcs:
            raw = arc.read_file(f)
            assert serialize_pmc(parse_pmc(raw)) == raw, f"PMC round-trip mismatch: {f}"

        for f in ppds:
            raw = arc.read_file(f)
            assert serialize_ppd(parse_ppd(raw)) == raw, f"PPD round-trip mismatch: {f}"

        mats = [f for f in arc.list_all_files("automat") if f.endswith(".mat")][:50]
        for f in mats:
            txt = arc.read_file(f).decode("utf-8")
            mat = parse_mat(txt)
            re_parsed = parse_mat(mat.serialize())
            assert re_parsed == mat, f"MAT round-trip mismatch: {f}"

    # Verify base_share.scs sample too
    with HashFSv2Archive(str(share_path)) as arc_sh:
        sh_pmds = [f for f in arc_sh.list_all_files("prefab") if f.endswith(".pmd")]
        sh_pmgs = [f for f in arc_sh.list_all_files("prefab") if f.endswith(".pmg")]
        for f in sh_pmds:
            raw = arc_sh.read_file(f)
            assert serialize_pmd(parse_pmd(raw)) == raw, f"base_share PMD mismatch: {f}"
        for f in sh_pmgs:
            raw = arc_sh.read_file(f)
            assert serialize_pmg(parse_pmg(raw)) == raw, f"base_share PMG mismatch: {f}"

    dt = time.perf_counter() - t0
    print(
        f"[PASS] Asset binary round-trips in {dt:.2f}s: "
        f"PMD={len(pmds)}+{len(sh_pmds)}, PMG={len(pmgs)}+{len(sh_pmgs)}, "
        f"PMC={len(pmcs)}, PPD={len(ppds)}, MAT={len(mats)}"
    )


def test_custom_model_builders() -> None:
    """Verify building fresh wooden-plank PMD/PMG/PMC/MAT/TOBJ and round-tripping them."""
    positions = [
        (-1.0, 0.0, -2.0),
        (1.0, 0.0, -2.0),
        (1.0, 0.0, 2.0),
        (-1.0, 0.0, 2.0),
    ]
    normals = [(0.0, 1.0, 0.0)] * 4
    uvs = [(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)]
    indices = [0, 2, 1, 0, 3, 2]

    pmg = build_static_pmg([(positions, normals, uvs, indices, 0)])
    pmg_bytes = serialize_pmg(pmg)
    pmg2 = parse_pmg(pmg_bytes)
    assert serialize_pmg(pmg2) == pmg_bytes
    assert pmg2.pieces[0].unpack_positions() == positions
    assert pmg2.pieces[0].unpack_normals() == normals
    assert pmg2.pieces[0].unpack_uvs(0) == uvs

    pmd = build_simple_pmd(["/model/truckroad/wood_plank.mat"], part_count=1)
    pmd_bytes = serialize_pmd(pmd)
    pmd2 = parse_pmd(pmd_bytes)
    assert serialize_pmd(pmd2) == pmd_bytes
    assert pmd2.look_materials == [["/model/truckroad/wood_plank.mat"]]

    pmc = build_box_pmc([((0.0, 0.0, 0.0), (1.0, 0.1, 2.0), (1.0, 0.0, 0.0, 0.0))])
    pmc_bytes = serialize_pmc(pmc)
    assert serialize_pmc(parse_pmc(pmc_bytes)) == pmc_bytes

    mat = MatFile(
        effect="eut2.dif.spec.rfx",
        properties=[("diffuse", "{ 1.0 , 1.0 , 1.0 }"), ("shininess", "10.0")],
        textures=[MatTexture("texture_base", "/model/truckroad/wood_plank.tobj")],
    )
    assert parse_mat(mat.serialize()) == mat

    tobj_txt = format_tobj_text("/model/truckroad/wood_plank.dds")
    assert parse_tobj_text(tobj_txt) == (
        "/model/truckroad/wood_plank.dds",
        "repeat",
        "repeat",
    )
    print("[PASS] Custom model builders (.pmg, .pmd, .pmc, .mat, .tobj)")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--full-assets",
        action="store_true",
        help="Verify every PMD/PMG/PMC/PPD file in base.scs without count cap",
    )
    args = parser.parse_args()

    test_tokens()
    user_types = test_user_map()
    assert all(t in ITEM_TYPE_NAMES for t in user_types)
    test_base_map_scs()
    test_model_assets(limit_per_ext=None if args.full_assets else 2000)
    test_custom_model_builders()
    print("[ALL CHECKS PASSED]")
    return 0


if __name__ == "__main__":
    sys.exit(main())

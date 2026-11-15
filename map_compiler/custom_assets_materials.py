"""Material library and `def/world/model.truckroad_custom.sii` writer for TruckRoadMP custom assets.

Every `.tobj` path referenced here is verified to reside inside base ETS 2 archives
(`base.scs` / `base_share.scs`, zero DLC dependencies).
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import scs_custom_codec as codec


@dataclass(frozen=True)
class MaterialSpec:
    key: str
    mat_rel_path: str  # inside archive e.g. "material/truckroad_custom/tr_wood_planks.mat"
    base_tobj: Optional[str] = None
    nmap_tobj: Optional[str] = None
    diffuse: Tuple[float, float, float] = (1.0, 1.0, 1.0)
    specular: Tuple[float, float, float] = (0.12, 0.12, 0.12)
    shininess: float = 16.0
    substance: Optional[str] = None
    is_collision: bool = False
    is_shadowonly: bool = False

    @property
    def pmd_path(self) -> str:
        return "/" + self.mat_rel_path

    @property
    def uses_tangents(self) -> bool:
        return self.nmap_tobj is not None


CUSTOM_MATERIALS: Dict[str, MaterialSpec] = {
    "wood_planks": MaterialSpec(
        key="wood_planks",
        mat_rel_path="material/truckroad_custom/tr_wood_planks.mat",
        base_tobj="/material/building/wood/wood_06_03_difspec.tobj",
        nmap_tobj="/material/building/wood/generic_wood_06_nrm.tobj",
        diffuse=(0.80, 0.72, 0.64),
        specular=(0.05, 0.04, 0.04),
        shininess=10.0,
    ),
    "wood_logs": MaterialSpec(
        key="wood_logs",
        mat_rel_path="material/truckroad_custom/tr_wood_logs.mat",
        base_tobj="/material/nature/wood/pine_bark_01_damaged_difspec.tobj",
        nmap_tobj="/material/nature/wood/pine_bark_01_damaged_nrm.tobj",
        diffuse=(0.88, 0.82, 0.76),
        specular=(0.04, 0.04, 0.04),
        shininess=8.0,
    ),
    "wood_peeled": MaterialSpec(
        key="wood_peeled",
        mat_rel_path="material/truckroad_custom/tr_wood_peeled.mat",
        base_tobj="/material/nature/wood/log_no_bark_01_difspec.tobj",
        nmap_tobj="/material/nature/wood/log_no_bark_01_nrm.tobj",
        diffuse=(0.84, 0.77, 0.67),
        specular=(0.06, 0.05, 0.04),
        shininess=12.0,
    ),
    "wood_dark": MaterialSpec(
        key="wood_dark",
        mat_rel_path="material/truckroad_custom/tr_wood_dark.mat",
        base_tobj="/material/building/wood/generic_wood_02_difspec.tobj",
        nmap_tobj="/material/building/wood/generic_wood_02_nrm.tobj",
        diffuse=(0.64, 0.56, 0.50),
        specular=(0.04, 0.04, 0.04),
        shininess=9.0,
    ),
    "stone_masonry": MaterialSpec(
        key="stone_masonry",
        mat_rel_path="material/truckroad_custom/tr_stone_masonry.mat",
        base_tobj="/material/building/stone/stones_03_01_difspec.tobj",
        nmap_tobj="/material/building/stone/generic_stones_03_nrm.tobj",
        diffuse=(0.76, 0.74, 0.70),
        specular=(0.06, 0.06, 0.06),
        shininess=10.0,
    ),
    "rock_riprap": MaterialSpec(
        key="rock_riprap",
        mat_rel_path="material/truckroad_custom/tr_rock_riprap.mat",
        base_tobj="/material/rocks/rock_01_sc.tobj",
        nmap_tobj="/material/rocks/rock_01_nrm_sc.tobj",
        diffuse=(0.72, 0.70, 0.66),
        specular=(0.04, 0.04, 0.04),
        shininess=6.0,
    ),
    "metal_iron": MaterialSpec(
        key="metal_iron",
        mat_rel_path="material/truckroad_custom/tr_metal_iron.mat",
        base_tobj="/material/building/metal/metal_rusted_07_difspec.tobj",
        nmap_tobj="/material/building/metal/metal_rusted_07_nrm.tobj",
        diffuse=(0.74, 0.68, 0.62),
        specular=(0.20, 0.16, 0.13),
        shininess=14.0,
    ),
    "asphalt_cut": MaterialSpec(
        key="asphalt_cut",
        mat_rel_path="material/truckroad_custom/tr_asphalt_cut.mat",
        base_tobj="/material/terrain/asphalt_old_01_fr.tobj",
        nmap_tobj="/material/terrain/asphalt_old_01_fr_nrm.tobj",
        diffuse=(0.76, 0.76, 0.76),
        specular=(0.07, 0.07, 0.07),
        shininess=14.0,
    ),
    "dirt_excavated": MaterialSpec(
        key="dirt_excavated",
        mat_rel_path="material/truckroad_custom/tr_dirt_excavated.mat",
        base_tobj="/material/ground/ground/construction_chalky_soil_excavator_marks_01_stones_01_difspec.tobj",
        nmap_tobj="/material/ground/ground/construction_chalky_soil_excavator_marks_01_stones_01_nrm.tobj",
        diffuse=(0.80, 0.75, 0.68),
        specular=(0.03, 0.03, 0.03),
        shininess=7.0,
    ),
    "gravel_arrestor": MaterialSpec(
        key="gravel_arrestor",
        mat_rel_path="material/truckroad_custom/tr_gravel_arrestor.mat",
        base_tobj="/material/ground/ground/generic_chalky_soil_dry_gravel_01_01_difspec.tobj",
        nmap_tobj="/material/ground/ground/generic_chalky_soil_dry_gravel_01_01_nrm.tobj",
        diffuse=(0.84, 0.80, 0.74),
        specular=(0.04, 0.04, 0.04),
        shininess=8.0,
    ),
    "concrete_curb": MaterialSpec(
        key="concrete_curb",
        mat_rel_path="material/truckroad_custom/tr_concrete_curb.mat",
        base_tobj="/material/tiled/concrete/generic_concrete_02_difspec.tobj",
        nmap_tobj="/material/tiled/concrete/generic_concrete_02_nrm.tobj",
        diffuse=(0.76, 0.75, 0.73),
        specular=(0.06, 0.06, 0.06),
        shininess=12.0,
    ),
    "chevron_stripe": MaterialSpec(
        key="chevron_stripe",
        mat_rel_path="material/truckroad_custom/tr_chevron_stripe.mat",
        base_tobj="/material/sign/flag/stripes_01.tobj",
        nmap_tobj=None,
        diffuse=(0.96, 0.94, 0.90),
        specular=(0.15, 0.15, 0.15),
        shininess=24.0,
    ),
    "tire_rubber": MaterialSpec(
        key="tire_rubber",
        mat_rel_path="material/truckroad_custom/tr_tire_rubber.mat",
        base_tobj="/material/building/rubber/generic_rubber_01_difspec.tobj",
        nmap_tobj="/material/building/rubber/generic_rubber_01_nrm.tobj",
        diffuse=(0.40, 0.40, 0.42),
        specular=(0.10, 0.10, 0.10),
        shininess=14.0,
    ),
    "coll_wood": MaterialSpec(
        key="coll_wood",
        mat_rel_path="material/truckroad_custom/tr_coll_wood.mat",
        substance="wood",
        is_collision=True,
    ),
    "coll_road": MaterialSpec(
        key="coll_road",
        mat_rel_path="material/truckroad_custom/tr_coll_road.mat",
        substance="road",
        is_collision=True,
    ),
    "coll_road_dirt": MaterialSpec(
        key="coll_road_dirt",
        mat_rel_path="material/truckroad_custom/tr_coll_road_dirt.mat",
        substance="road_dirt",
        is_collision=True,
    ),
    "coll_gravel": MaterialSpec(
        key="coll_gravel",
        mat_rel_path="material/truckroad_custom/tr_coll_gravel.mat",
        substance="gravel",
        is_collision=True,
    ),
    "coll_concrete": MaterialSpec(
        key="coll_concrete",
        mat_rel_path="material/truckroad_custom/tr_coll_concrete.mat",
        substance="concrete",
        is_collision=True,
    ),
    "shadowonly": MaterialSpec(
        key="shadowonly",
        mat_rel_path="material/truckroad_custom/tr_shadowonly.mat",
        is_shadowonly=True,
    ),
}


CUSTOM_MODEL_DEFS: List[Tuple[str, str]] = [
    ("model.tr_bridge_01", "/model/truckroad_custom/wood_log_bridge_36m.pmd"),
    ("model.tr_bridge_02", "/model/truckroad_custom/wood_truss_bridge_44m.pmd"),
    ("model.tr_bridge_03", "/model/truckroad_custom/wood_gorge_bridge_30m.pmd"),
    ("model.tr_trench_40", "/model/truckroad_custom/excavated_trench_segment.pmd"),
    ("model.tr_ramp_25m", "/model/truckroad_custom/excavated_ramp_25m.pmd"),
    ("model.tr_arrest_60", "/model/truckroad_custom/runaway_arrestor_bed.pmd"),
]


def format_material_file(spec: MaterialSpec) -> str:
    if spec.is_shadowonly:
        return codec.format_mat_shadowonly()
    if spec.is_collision:
        return codec.format_mat_collision(spec.substance or "road")
    assert spec.base_tobj is not None
    return codec.format_mat_dif_spec(
        base_tobj=spec.base_tobj,
        nmap_tobj=spec.nmap_tobj,
        diffuse=spec.diffuse,
        specular=spec.specular,
        shininess=spec.shininess,
        substance=spec.substance,
    )


def write_all_materials(asset_root: Path) -> List[Path]:
    written: List[Path] = []
    for spec in CUSTOM_MATERIALS.values():
        out_path = asset_root / spec.mat_rel_path
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(format_material_file(spec), encoding="utf-8")
        written.append(out_path)
    return written


def write_model_sii(asset_root: Path) -> Path:
    sii_path = asset_root / "def" / "world" / "model.truckroad_custom.sii"
    sii_path.parent.mkdir(parents=True, exist_ok=True)
    lines = ["SiiNunit", "{", ""]
    for unit_name, pmd_desc in CUSTOM_MODEL_DEFS:
        lines.extend(
            [
                f"model_def : {unit_name}",
                "{",
                f'\tmodel_desc: "{pmd_desc}"',
                "}",
                "",
            ]
        )
    lines.append("}")
    sii_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return sii_path

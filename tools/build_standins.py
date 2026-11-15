#!/usr/bin/env python3
"""TruckRoadMP - the generator of the DLC stand-in pack.

A driver who owns a DLC (Krone, Schmitz, Kogel, ...) drives a vehicle whose
definition files live inside that DLC archive. A player who does NOT own the
DLC cannot load those definition files - the engine would crash on a missing
asset and the vehicle would be invisible.

The fix is the approach American Truck Simulator uses: everybody SEES the
vehicle in full, nobody can USE the DLC. The missing DLC definition is
replaced by a FREE stand-in definition that points at BASE GAME models - the
player owns the base game, so referencing base game assets is legitimate. SCS
DLC assets are NEVER copied or redistributed.

This tool is the reference implementation of the pack. The launcher has the
same generator in Rust (launcher-rust/src/standin.rs) - both write exactly the
same file names, the same block names and they use the same discovery rules.

    python tools/build_standins.py --game "<game folder>" --out <folder> \
        [--families krone,schmitz]

The generated pack is an ordinary mod folder:

    manifest.sii
    base/def/vehicle/trailer/trump_standin_<family>_chassis.sii
    base/def/vehicle/trailer/trump_standin_<family>_body.sii
    base/def/vehicle/trailer/trump_standin_<family>_paint.sii
    base/def/vehicle/trailer/trump_standin_<family>_wheel.sii
    base/def/vehicle/trailer_defs/trump_standin_<family>.sii
    base/def/vehicle/truck/trump_standin_<family>_chassis.sii
    base/def/vehicle/truck/trump_standin_<family>_cab.sii
    base/def/vehicle/truck/trump_standin_<family>_paint.sii

HARD RULE: every asset path that is written into a generated file MUST exist
in the game. The tool checks that before it writes and again after it wrote -
a definition that names a missing asset crashes the game.
"""

import argparse
import os
import re
import sys

# The reader of the SCS archives lives next to this tool.
HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

from scs_hashfs import HashFsV2

# The DLCs the stand-ins are built for. The catalogue of the launcher
# (src/manifest_standins.json) holds the same list.
DEFAULT_FAMILIES = [
    "krone",
    "schmitz",
    "kogel",
    "wielton",
    "schwarzmuller",
    "kassbohrer",
    "tirsan",
    "feldbinder",
    "hs_schoch",
]

# The physical definition of the trailer. Its values (mass, length, axles,
# volume, body type) are the base game ones - only the name of the block
# changes.
TRAILER_DEF_MEMBER = "def/vehicle/trailer_defs/scs.box.bdouble_2_2.curtain.sii"

# The keys that are dropped when a base game block is copied into a stand-in.
# They either name a file of the base game that is not needed (the defaults
# of the original brand) or they are shop data that does not belong to a
# stand-in.
DROPPED_KEYS = frozenset(
    [
        "defaults",
        "overrides",
        "require",
        "fallback",
        "icon",
        "price",
        "unlock",
        "part_type",
    ]
)

# The name every stand-in part shows in the shop.
STANDIN_NAME = "TruckRoadMP stand-in"


# ── the SII text ─────────────────────────────────────────────────────────────


def strip_comment(line):
    """Removes the comment of a line (a '#' that is not inside a string)."""
    out = []
    in_quote = False
    for ch in line:
        if ch == '"':
            in_quote = not in_quote
            out.append(ch)
        elif ch == "#" and not in_quote:
            break
        else:
            out.append(ch)
    return "".join(out)


def split_braces(line):
    """Splits a line at the braces that are not inside a string."""
    pieces = []
    buf = []
    in_quote = False
    for ch in line:
        if ch == '"':
            in_quote = not in_quote
            buf.append(ch)
        elif ch in "{}" and not in_quote:
            if buf:
                pieces.append("".join(buf))
                buf = []
            pieces.append(ch)
        else:
            buf.append(ch)
    if buf:
        pieces.append("".join(buf))
    return pieces


def sii_lines(text):
    """The logical lines of a SII file (the braces are on their own line)."""
    lines = []
    for raw in text.splitlines():
        line = strip_comment(raw).strip()
        if not line:
            continue
        for piece in split_braces(line):
            piece = piece.strip()
            if piece:
                lines.append(piece)
    return lines


BLOCK_HEADER = re.compile(r"^([A-Za-z_][A-Za-z_0-9]*)\s+:\s+(\S+)$")
KEY_LINE = re.compile(r"^([A-Za-z_][A-Za-z_0-9]*)(\[\])?:(.*)$")


class SiiBlock:
    """One block of a SII file ("type : name" and its body)."""

    def __init__(self, btype, name, depth):
        self.type = btype
        self.name = name
        self.depth = depth
        self.items = []          # the (key, value) pairs, in the file order
        self.keys = {}           # key -> the list of its values

    def add(self, key, value):
        self.items.append((key, value))
        self.keys.setdefault(key, []).append(value)

    def first(self, key):
        """The first value of a key (an empty string when there is none)."""
        values = self.keys.get(key)
        return values[0] if values else ""

    def all(self, key):
        """Every value of a key."""
        return list(self.keys.get(key, []))

    def asset_paths(self):
        """Every absolute path the block names."""
        paths = []
        for _key, value in self.items:
            value = value.strip().strip('"')
            if value.startswith("/"):
                paths.append(value)
        return paths


def parse_sii(text, strict=True):
    """Parses a SII file and returns its blocks.

    Raises ValueError when the file is not valid SII text. The parser is
    lenient about the lines it does not understand (an "@include" for
    example) when strict is False - the base game definitions use them.
    """
    lines = sii_lines(text)
    if not lines or lines[0] != "SiiNunit":
        raise ValueError("the file does not start with SiiNunit")

    blocks = []
    stack = []
    pending = None
    index = 1
    if index >= len(lines) or lines[index] != "{":
        raise ValueError("the file has no outer block")
    index += 1

    while index < len(lines):
        line = lines[index]

        if line == "{":
            if pending is None:
                raise ValueError("'{' without a block header")
            btype, bname = pending
            pending = None
            stack.append(SiiBlock(btype, bname, len(stack) + 1))
            index += 1
            continue

        if line == "}":
            if not stack:
                # The end of the outer block - the file has to end here.
                index += 1
                break
            blocks.append(stack.pop())
            index += 1
            continue

        header = BLOCK_HEADER.match(line)
        if header and index + 1 < len(lines) and lines[index + 1] == "{":
            pending = (header.group(1), header.group(2))
            index += 1
            continue

        key = KEY_LINE.match(line)
        if key:
            if not stack:
                raise ValueError("a key outside of a block: %r" % line)
            stack[-1].add(key.group(1) + (key.group(2) or ""), key.group(3).strip())
            index += 1
            continue

        if line.startswith("@include"):
            if strict:
                raise ValueError("unexpected @include")
            index += 1
            continue

        if strict:
            raise ValueError("bad line: %r" % line)
        index += 1

    if stack:
        raise ValueError("an unterminated block")
    if pending is not None:
        raise ValueError("a block header without a body")
    return blocks


def find_block(text, btype):
    """The first block of a type (the blocks of the outer level only)."""
    for block in parse_sii(text, strict=False):
        if block.type == btype and block.depth == 1:
            return block
    return None


def render_block(block, btype, name):
    """Renders a block as a SII file with a new type and a new name."""
    lines = ["SiiNunit", "{", "%s : %s" % (btype, name), "{"]
    for key, value in block.items:
        base = key[:-2] if key.endswith("[]") else key
        if base in DROPPED_KEYS:
            continue
        if base == "name":
            value = '"%s"' % STANDIN_NAME
        lines.append("\t%s: %s" % (key, value))
    lines.append("}")
    lines.append("}")
    return "\n".join(lines) + "\n"


# ── the index of the game ────────────────────────────────────────────────────


class GameIndex:
    """The paths of every archive of the game folder.

    The index is the exact answer to "is this asset really installed here?".
    It also remembers the archive every path comes from - that is how the
    tool proves that a generated stand-in never points at a DLC.
    """

    def __init__(self, game_root):
        self.game_root = game_root
        self.paths = set()        # "/vehicle/..." and "/def/..."
        self.archive_of = {}      # "/vehicle/..." -> the archive it lives in
        self.archives = {}        # the archive name -> the open reader
        self.archive_count = 0
        self.file_count = 0

    def build(self):
        """Reads every archive of the game folder."""
        try:
            names = sorted(os.listdir(self.game_root))
        except OSError as e:
            raise SystemExit("the game folder cannot be read: %s" % e)
        for name in names:
            if not name.lower().endswith(".scs"):
                continue
            path = os.path.join(self.game_root, name)
            try:
                archive = HashFsV2(path)
            except Exception:
                # A file that is not an archive (or one that cannot be read)
                # is not a reason to give the whole game up.
                continue
            try:
                _dirs, files = archive.build_tree()
            except Exception:
                files = []
            finally:
                archive.close()
            self.archive_count += 1
            self.file_count += len(files)
            for member in files:
                full = "/" + member
                self.paths.add(full)
                self.archive_of[full] = name
        return self

    def _reader(self, archive_name):
        reader = self.archives.get(archive_name)
        if reader is None:
            reader = HashFsV2(os.path.join(self.game_root, archive_name))
            self.archives[archive_name] = reader
        return reader

    def read_bytes(self, path):
        """The bytes of a member of the game ("/def/x.sii")."""
        full = path if path.startswith("/") else "/" + path
        archive_name = self.archive_of.get(full)
        if archive_name is None:
            return None
        try:
            return self._reader(archive_name).read_path(full.lstrip("/"))
        except Exception:
            return None

    def read_text(self, path):
        """The text of a member of the game."""
        data = self.read_bytes(path)
        if data is None:
            return None
        return data.decode("utf-8", "replace")

    def close(self):
        for reader in self.archives.values():
            try:
                reader.close()
            except Exception:
                pass
        self.archives = {}

    def is_dlc(self, path):
        """True when the path lives inside a DLC archive."""
        archive = self.archive_of.get(path)
        if archive is None:
            return False
        return archive.lower().startswith("dlc_")


# ── the discovery of the base game assets ───────────────────────────────────

TRAILER_CHASSIS = re.compile(
    r"^/def/vehicle/trailer/[^/]+/[^/]+/chassis[^/]*\.sii$")
TRAILER_BODY = re.compile(
    r"^/def/vehicle/trailer_owned/[^/]+/body/[^/]+\.sii$")
TRAILER_PAINT = re.compile(
    r"^/def/vehicle/trailer/[^/]+/[^/]+/(special|custom)_paint_job/[^/]+\.sii$")
TRAILER_WHEEL = re.compile(
    r"^/def/vehicle/t_wheel/[^/]+\.sii$")
TRUCK_CHASSIS = re.compile(r"^/def/vehicle/truck/[^/]+/chassis/[^/]+\.sii$")
TRUCK_CABIN = re.compile(r"^/def/vehicle/truck/[^/]+/cabin/[^/]+\.sii$")
TRUCK_PAINT = re.compile(r"^/def/vehicle/truck/[^/]+/paint_job/[^/]+\.sii$")


def rank(path, preferred):
    """The rank of a candidate - the lower the better."""
    for order, needle in enumerate(preferred):
        if needle in path:
            return order
    return len(preferred)


def candidates(index, pattern, preferred):
    """The definition files of a kind, the best one first."""
    found = [p for p in index.paths if pattern.match(p)]
    found.sort(key=lambda p: (rank(p, preferred), p))
    return found


def discover(index, pattern, preferred, btype, required):
    """Finds a base game definition whose assets are ALL installed.

    The definition is read out of the game - nothing is hard coded - and
    every asset it names has to exist in the index. The first definition
    that is complete wins.
    """
    for path in candidates(index, pattern, preferred):
        text = index.read_text(path)
        if text is None:
            continue
        block = find_block(text, btype)
        if block is None:
            continue
        values = {}
        complete = True
        for key in required:
            value = block.first(key)
            if key.endswith("[]"):
                value_list = block.all(key)
                if not value_list:
                    complete = False
                    break
                values[key] = value_list
            else:
                if not value:
                    complete = False
                    break
                values[key] = value
        if not complete:
            continue
        # Every asset the block names has to be really installed - and it
        # must NEVER be an asset of a DLC: the stand-in has to work on a
        # player who does not own the DLC.
        for asset in block.asset_paths():
            if asset not in index.paths or index.is_dlc(asset):
                complete = False
                break
        if not complete:
            continue
        return path, block
    return None, None


def asset_paths(text):
    """Every absolute path a SII file names."""
    found = []
    for line in text.splitlines():
        line = strip_comment(line)
        for match in re.finditer(r'"([^"]*)"', line):
            value = match.group(1)
            if value.startswith("/"):
                found.append(value)
    return found


def discover_assets(index):
    """Discovers the base game assets the stand-ins point at."""
    assets = {}

    found = discover(
        index,
        TRAILER_CHASSIS,
        ["scs_box/curtain_sider/chassis_bd", "scs_box/curtain_sider/", "scs_box/"],
        "accessory_chassis_data",
        [
            "detail_model",
            "model",
            "lods[]",
            "collision",
            "trailer_brace_model",
            "trailer_brace_anim",
            "extended_shadow_texture",
            "ui_shadow",
        ],
    )
    if found[1] is None:
        raise SystemExit("no base game trailer chassis is installed")
    assets["trailer_chassis_source"], assets["trailer_chassis"] = found

    found = discover(
        index,
        TRAILER_BODY,
        ["trailer_owned/scs.box/body/curtain_78.sii", "trailer_owned/scs.box/body/"],
        "accessory_trailer_body_data",
        ["model", "collision"],
    )
    if found[1] is None:
        raise SystemExit("no base game trailer body is installed")
    assets["trailer_body_source"], assets["trailer_body"] = found

    found = discover(
        index,
        TRAILER_PAINT,
        ["trailer/scs_box/curtain_sider/special_paint_job/", "trailer/"],
        "accessory_paint_job_data",
        ["paint_job_mask"],
    )
    if found[1] is None:
        raise SystemExit("no base game trailer paint job is installed")
    assets["trailer_paint_source"], assets["trailer_paint"] = found

    found = discover(
        index,
        TRAILER_WHEEL,
        ["t_wheel/single_385_55_steel.sii", "t_wheel/", "trailer_wheel/r_tire/"],
        "accessory_wheel_data",
        ["model"],
    )
    if found[1] is None:
        raise SystemExit("no base game trailer wheel is installed")
    assets["trailer_wheel_source"], assets["trailer_wheel"] = found

    found = discover(
        index,
        TRUCK_CHASSIS,
        ["truck/man.tgx/chassis/4x2.sii", "truck/"],
        "accessory_chassis_data",
        ["detail_model", "collision"],
    )
    if found[1] is None:
        raise SystemExit("no base game truck chassis is installed")
    assets["truck_chassis_source"], assets["truck_chassis"] = found

    found = discover(
        index,
        TRUCK_CABIN,
        ["truck/man.tgx/cabin/xl_cab.sii", "truck/"],
        "accessory_cabin_data",
        ["detail_model", "collision"],
    )
    if found[1] is None:
        raise SystemExit("no base game truck cabin is installed")
    assets["truck_cabin_source"], assets["truck_cabin"] = found

    found = discover(
        index,
        TRUCK_PAINT,
        ["truck/man.tgx/paint_job/", "truck/"],
        "accessory_paint_job_data",
        ["base_color"],
    )
    if found[1] is None:
        raise SystemExit("no base game truck paint job is installed")
    assets["truck_paint_source"], assets["truck_paint"] = found

    # The physical definition of the trailer.
    text = index.read_text("/" + TRAILER_DEF_MEMBER)
    if text is None:
        raise SystemExit("the base game trailer definition is not readable")
    block = find_block(text, "trailer_def")
    if block is None:
        raise SystemExit("the base game trailer definition has no trailer_def block")
    assets["trailer_def_source"] = "/" + TRAILER_DEF_MEMBER
    assets["trailer_def"] = block

    return assets


# ── the generation ───────────────────────────────────────────────────────────


def family_files(family, assets):
    """The files of one family - the name and the content of each of them."""
    return [
        (
            "base/def/vehicle/trailer/trump_standin_%s_chassis.sii" % family,
            render_block(
                assets["trailer_chassis"],
                "accessory_chassis_data",
                ".trump_standin_%s_chassis" % family,
            ),
        ),
        (
            "base/def/vehicle/trailer/trump_standin_%s_body.sii" % family,
            render_block(
                assets["trailer_body"],
                "accessory_trailer_body_data",
                ".trump_standin_%s_body" % family,
            ),
        ),
        (
            "base/def/vehicle/trailer/trump_standin_%s_paint.sii" % family,
            render_block(
                assets["trailer_paint"],
                "vehicle_paint_job_data",
                ".trump_standin_%s_paint" % family,
            ),
        ),
        (
            "base/def/vehicle/trailer/trump_standin_%s_wheel.sii" % family,
            render_block(
                assets["trailer_wheel"],
                "vehicle_wheel_data",
                ".trump_standin_%s_wheel" % family,
            ),
        ),
        (
            "base/def/vehicle/trailer_defs/trump_standin_%s.sii" % family,
            render_block(
                assets["trailer_def"],
                "trailer_def",
                "trailer_def.trump_standin.%s" % family,
            ),
        ),
        (
            "base/def/vehicle/truck/trump_standin_%s_chassis.sii" % family,
            render_block(
                assets["truck_chassis"],
                "accessory_chassis_data",
                ".trump_standin_%s_chassis" % family,
            ),
        ),
        (
            "base/def/vehicle/truck/trump_standin_%s_cab.sii" % family,
            render_block(
                assets["truck_cabin"],
                "accessory_cabin_data",
                ".trump_standin_%s_cab" % family,
            ),
        ),
        (
            "base/def/vehicle/truck/trump_standin_%s_paint.sii" % family,
            render_block(
                assets["truck_paint"],
                "vehicle_paint_job_data",
                ".trump_standin_%s_paint" % family,
            ),
        ),
    ]


MANIFEST = (
    "SiiNunit\n"
    "{\n"
    "\tmod : _nameless.trump_standin {\n"
    '\t\tdescription: "TruckRoadMP - DLC stand-ins"\n'
    "\t}\n"
    "}\n"
)


def write_file(path, content):
    """Writes a file and creates the folders it lives in."""
    parent = os.path.dirname(path)
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(content)


def verify(index, out_dir, files):
    """Checks the pack that was written.

    Every file is read back, parsed as SII text and every path it names is
    looked up in the index. A path that is not installed - or that lives in
    a DLC archive - is an error: the game would crash on it.
    """
    problems = []
    checked = 0
    dlc_paths = []

    for relative in files:
        path = os.path.join(out_dir, relative)
        if not os.path.isfile(path):
            problems.append("%s was not written" % relative)
            continue
        with open(path, "r", encoding="utf-8") as handle:
            text = handle.read()
        try:
            blocks = parse_sii(text)
        except ValueError as e:
            problems.append("%s is not valid SII text: %s" % (relative, e))
            continue
        if not blocks:
            problems.append("%s holds no block" % relative)
        for asset in asset_paths(text):
            checked += 1
            if asset not in index.paths:
                problems.append("%s names the asset %s, which is not installed"
                                % (relative, asset))
                continue
            if index.is_dlc(asset):
                dlc_paths.append((relative, asset))

    if dlc_paths:
        for relative, asset in dlc_paths:
            problems.append("%s names the DLC asset %s" % (relative, asset))

    return checked, problems


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Builds the TruckRoadMP DLC stand-in pack.")
    parser.add_argument("--game", required=True,
                        help="the game folder (the one with the .scs archives)")
    parser.add_argument("--out", required=True,
                        help="the folder the pack is written into")
    parser.add_argument("--families", default="",
                        help="the comma separated DLC families "
                             "(default: %s)" % ", ".join(DEFAULT_FAMILIES))
    args = parser.parse_args(argv)

    game_root = os.path.abspath(args.game)
    out_dir = os.path.abspath(args.out)

    if args.families.strip():
        families = [f.strip().lower() for f in args.families.split(",")]
        families = [f for f in families if f]
    else:
        families = list(DEFAULT_FAMILIES)

    if not families:
        print("no family was given", file=sys.stderr)
        return 2

    print("game folder : %s" % game_root)
    print("output      : %s" % out_dir)

    index = GameIndex(game_root).build()
    print("index       : %d archives, %d files, %d paths"
          % (index.archive_count, index.file_count, len(index.paths)))

    assets = discover_assets(index)
    print("")
    print("the base game assets the stand-ins are built from:")
    for key in sorted(assets):
        if not key.endswith("_source"):
            continue
        print("  %-24s %s" % (key[:-7], assets[key]))

    os.makedirs(out_dir, exist_ok=True)

    written = ["manifest.sii"]
    write_file(os.path.join(out_dir, "manifest.sii"), MANIFEST)

    for family in families:
        for relative, content in family_files(family, assets):
            write_file(os.path.join(out_dir, relative), content)
            written.append(relative)

    print("")
    print("the pack:")
    for relative in written:
        print("  %s" % relative)
    print("  %d files written" % len(written))

    checked, problems = verify(index, out_dir, written)

    print("")
    print("verification: %d asset paths checked against the index" % checked)
    if problems:
        print("")
        print("FAILED - %d problems:" % len(problems))
        for problem in problems:
            print("  %s" % problem)
        index.close()
        return 1

    print("every asset path of every generated file exists in the game")
    print("no asset path points at a DLC archive - only base game assets are used")

    referenced = []
    for relative in written:
        with open(os.path.join(out_dir, relative), "r", encoding="utf-8") as handle:
            for asset in asset_paths(handle.read()):
                if asset not in referenced:
                    referenced.append(asset)
    print("")
    print("the %d base game assets the stand-ins reference:" % len(referenced))
    for asset in sorted(referenced):
        print("  %s" % asset)

    index.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())

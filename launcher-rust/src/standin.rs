//! The stand-in manager.
//!
//! A player who does not own a DLC must still SEE the other drivers' vehicles
//! in full. Two things make that possible:
//!
//!  * the mod draws the vehicle from the CONFIGURATION (the cabin variant,
//!    the chassis, the paint, every accessory) - that part always works,
//!  * and the missing DLC content is replaced by a FREE stand-in that the
//!    launcher installs automatically.
//!
//! The stand-ins are ordinary Workshop mods / mod packages that the launcher
//! installs into the game's `mod` folder, exactly like the curated mods. The
//! catalogue (`src/manifest_standins.json`) says which stand-in belongs to
//! which DLC.
//!
//! The DLC ownership is decided by looking at the game folder: a DLC the
//! player owns is present there as an archive ("dlc_krone.scs"). That is the
//! same information the game itself uses, so no extra data is needed.

use std::collections::{HashMap, HashSet};
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

use crate::mods;

// ─────────────────────────────────────────────────────────────────────────────
//  The stand-in PACK - generated locally out of the base game assets.
//
//  A player who does not own a DLC still has to see the other drivers'
//  vehicles in full. The DLC content itself is NEVER copied - that would be
//  redistributing a commercial product. Instead a FREE stand-in definition is
//  generated from the BASE GAME assets the player already owns: the result is
//  a real 3D vehicle with a real collision model, it simply is not the DLC
//  vehicle. That is the approach American Truck Simulator uses as well.
//
//  The pack is an ordinary mod folder, so the game loads it like every other
//  mod. The launcher writes it before the game starts - nothing is downloaded.
//
//  The pack is built exactly like the reference implementation of the tools
//  (tools/build_standins.py): the base game DEFINITION that fits is found in
//  the game, its block is copied and only the name of the block changes.
//  Nothing is hard coded - a path that is not installed is never written.
//
//  The block types are the ones the engine resolves a path by:
//      accessory_chassis_data            -> the chassis (model + collision)
//      accessory_trailer_body_data       -> the body (model + collision)
//      accessory_paint_job_data          -> the paint job
//      accessory_wheel_data              -> the wheel
//      accessory_cargo_data              -> the 1.54+ decoupled cargo proxy
//      trailer_def                       -> the physical definition of a trailer
//      accessory_cabin_data              -> the cabin of a truck
//
//  Every asset path that is written is checked against the local index first:
//  a definition that names a missing asset makes the game CRASH.
// ─────────────────────────────────────────────────────────────────────────────

/// The DLC families the stand-ins are built for (trailers, 1.54+ cargo/machinery, trucks).
const K_STAND_IN_FAMILIES: &[&str] = &[
    // Trailer DLCs
    "krone",
    "schmitz",
    "kogel",
    "wielton",
    "schwarzmuller",
    "kassbohrer",
    "tirsan",
    "feldbinder",
    "hs_schoch",
    "trailers",
    // 1.54+ Cargo & Machinery DLCs
    "heavy_cargo",
    "oversize",
    "jcb",
    "volvo_construction",
    "farm_machinery",
    "forest_harvesting",
    "bobcat",
    "krone_agriculture",
    // Truck DLCs
    "daf_2021",
    "daf_xd",
    "man_tgx_2020",
    "iveco_sway",
    "volvo_fh_2021",
    "volvo_fh_2024",
];

/// Verified base-game `trailer_defs/scs.*.sii` profiles covering every major
/// `(body_type, chain_type)` class so DLC trailers match real geometry, axle
/// count, and length (never forcing a silo or lowbed onto a b-double curtain).
const K_TRAILER_DEF_PROFILES: &[(&str, &str)] = &[
    ("curtain",   "def/vehicle/trailer_defs/scs.box.single_3.curtain.sii"),
    ("reefer",    "def/vehicle/trailer_defs/scs.box.single_3.reefer.sii"),
    ("dryvan",    "def/vehicle/trailer_defs/scs.box.single_3.dryvan.sii"),
    ("flatbed",   "def/vehicle/trailer_defs/scs.flatbed.single_3.flatbed_s.sii"),
    ("container", "def/vehicle/trailer_defs/scs.gooseneck.single_3_40.container.sii"),
    ("fueltank",  "def/vehicle/trailer_defs/scs.fueltank.single_3.fueltank.sii"),
    ("silo",      "def/vehicle/trailer_defs/scs.silo.single_3_10.silo.sii"),
    ("lowbed",    "def/vehicle/trailer_defs/scs.lowbed.single_3.short.sii"),
    ("log",       "def/vehicle/trailer_defs/scs.log.single_3.steel.sii"),
    ("bdouble",   "def/vehicle/trailer_defs/scs.box.bdouble_2_2.curtain.sii"),
    ("double",    "def/vehicle/trailer_defs/scs.box.double_3_1.curtain.sii"),
    ("hct",       "def/vehicle/trailer_defs/scs.box.hct_3_2_3.curtain.sii"),
];

/// Default fallback trailer def when a family has no specialised profile.
const K_BASE_TRAILER_DEF: &str = "def/vehicle/trailer_defs/scs.box.single_3.curtain.sii";

/// Selects the closest vanilla `trailer_def` profile key for a DLC family.
fn preferred_trailer_profile_for(family: &str) -> &'static str {
    match family {
        "feldbinder" => "silo",
        "heavy_cargo" | "oversize" | "jcb" | "volvo_construction" | "bobcat"
        | "farm_machinery" | "krone_agriculture" => "lowbed",
        "forest_harvesting" => "log",
        "tirsan" => "flatbed",
        _ => "curtain",
    }
}

/// True for DLC families that supply 1.54+ decoupled cargo models needing a Tier 3 proxy.
fn is_cargo_dlc_family(family: &str) -> bool {
    matches!(
        family,
        "heavy_cargo"
            | "oversize"
            | "jcb"
            | "volvo_construction"
            | "farm_machinery"
            | "forest_harvesting"
            | "bobcat"
            | "krone_agriculture"
    )
}

/// The keys that are dropped when a base game block is copied into a
/// stand-in. They either name a file of the base game that is not needed (the
/// defaults of the original brand) or they are shop data that does not
/// belong to a stand-in.
const K_DROPPED_KEYS: &[&str] = &[
    "defaults",
    "overrides",
    "require",
    "fallback",
    "icon",
    "price",
    "unlock",
    "part_type",
];

/// The name every stand-in part shows in the shop.
const K_STANDIN_NAME: &str = "TruckRoadMP stand-in";

/// The manifest of the generated mod folder.
const K_MANIFEST: &str =
    "SiiNunit\n{\n\tmod : _nameless.trump_standin {\n\t\tdescription: \"TruckRoadMP - DLC stand-ins\"\n\t}\n}\n";

/// A block of a SII definition ("type : name" and its body).
#[derive(Debug, Clone, Default)]
pub struct Block {
    /// The type of the block ("accessory_chassis_data").
    pub btype: String,
    /// The name of the block (".chassis").
    #[allow(dead_code)]
    pub name: String,
    /// How deep the block sits (1 = directly in the outer block).
    pub depth: usize,
    /// The (key, value) pairs of the body, in the order of the file.
    pub items: Vec<(String, String)>,
}

impl Block {
    /// The first value of a key.
    fn value(&self, key: &str) -> Option<&str> {
        self.items
            .iter()
            .find(|(k, _)| k == key)
            .map(|(_, v)| v.as_str())
    }

    /// Every value of a key.
    fn values(&self, key: &str) -> Vec<String> {
        self.items
            .iter()
            .filter(|(k, _)| k == key)
            .map(|(_, v)| v.clone())
            .collect()
    }

    /// Every absolute path the block names.
    fn asset_paths(&self) -> Vec<String> {
        self.items
            .iter()
            .map(|(_, v)| v.trim_matches('"').to_string())
            .filter(|v| v.starts_with('/'))
            .collect()
    }
}

/// Removes the comment of a line (a '#' that is not inside a string).
fn strip_comment(line: &str) -> String {
    let mut out = String::new();
    let mut in_quote = false;
    for ch in line.chars() {
        if ch == '"' {
            in_quote = !in_quote;
            out.push(ch);
        } else if ch == '#' && !in_quote {
            break;
        } else {
            out.push(ch);
        }
    }
    out
}

/// Splits a line at the braces that are not inside a string.
fn split_braces(line: &str) -> Vec<String> {
    let mut pieces: Vec<String> = Vec::new();
    let mut buf = String::new();
    let mut in_quote = false;
    for ch in line.chars() {
        if ch == '"' {
            in_quote = !in_quote;
            buf.push(ch);
        } else if (ch == '{' || ch == '}') && !in_quote {
            if !buf.is_empty() {
                pieces.push(std::mem::take(&mut buf));
            }
            pieces.push(ch.to_string());
        } else {
            buf.push(ch);
        }
    }
    if !buf.is_empty() {
        pieces.push(buf);
    }
    pieces
}

/// The logical lines of a SII file (the braces stand on their own line).
fn sii_lines(text: &str) -> Vec<String> {
    let mut lines: Vec<String> = Vec::new();
    for raw in text.lines() {
        for piece in split_braces(&strip_comment(raw)) {
            let piece = piece.trim();
            if !piece.is_empty() {
                lines.push(piece.to_string());
            }
        }
    }
    lines
}

/// The header of a block ("type : name").
fn block_header(line: &str) -> Option<(String, String)> {
    let at = line.find(':')?;
    // The header of a block has spaces around the colon, a key has not.
    if !line[..at].ends_with(' ') {
        return None;
    }
    let head = line[..at].trim();
    let tail = line[at + 1..].trim();
    if head.is_empty() || tail.is_empty() {
        return None;
    }
    if !head.chars().all(|c| c.is_ascii_alphanumeric() || c == '_') {
        return None;
    }
    if !head
        .chars()
        .next()
        .map(|c| c.is_ascii_alphabetic() || c == '_')
        .unwrap_or(false)
    {
        return None;
    }
    Some((head.to_string(), tail.to_string()))
}

/// A key of a block ("key: value" or "key[]: value").
fn key_line(line: &str) -> Option<(String, String)> {
    let at = line.find(':')?;
    let mut head = line[..at].trim().to_string();
    let mut list = false;
    if head.ends_with("[]") {
        head.truncate(head.len() - 2);
        list = true;
    }
    if head.is_empty() {
        return None;
    }
    if !head.chars().all(|c| c.is_ascii_alphanumeric() || c == '_') {
        return None;
    }
    if !head
        .chars()
        .next()
        .map(|c| c.is_ascii_alphabetic() || c == '_')
        .unwrap_or(false)
    {
        return None;
    }
    let key = if list { format!("{}[]", head) } else { head };
    Some((key, line[at + 1..].trim().to_string()))
}

/// Parses a SII file and returns its blocks.
///
/// The parser is lenient about the lines it does not understand (an
/// "@include" for example) - the base game definitions use them.
fn parse_sii(text: &str) -> Result<Vec<Block>, String> {
    let lines = sii_lines(text);
    if lines.first().map(|s| s.as_str()) != Some("SiiNunit") {
        return Err("the file does not start with SiiNunit".to_string());
    }
    let mut blocks: Vec<Block> = Vec::new();
    let mut stack: Vec<Block> = Vec::new();
    let mut pending: Option<(String, String)> = None;
    let mut at = 1usize;
    if at >= lines.len() || lines[at] != "{" {
        return Err("the file has no outer block".to_string());
    }
    at += 1;

    while at < lines.len() {
        let line = lines[at].clone();

        if line == "{" {
            let (btype, name) = match pending.take() {
                Some(header) => header,
                None => return Err("'{' without a block header".to_string()),
            };
            stack.push(Block {
                btype,
                name,
                depth: stack.len() + 1,
                items: Vec::new(),
            });
            at += 1;
            continue;
        }

        if line == "}" {
            if stack.is_empty() {
                // The end of the outer block - the file has to end here.
                break;
            }
            blocks.push(stack.pop().unwrap());
            at += 1;
            continue;
        }

        if let Some(header) = block_header(&line) {
            if at + 1 < lines.len() && lines[at + 1] == "{" {
                pending = Some(header);
                at += 1;
                continue;
            }
        }

        if let Some((key, value)) = key_line(&line) {
            match stack.last_mut() {
                Some(block) => block.items.push((key, value)),
                None => return Err(format!("a key outside of a block: {}", line)),
            }
            at += 1;
            continue;
        }

        if line.starts_with("@include") {
            at += 1;
            continue;
        }

        return Err(format!("bad line: {}", line));
    }

    if !stack.is_empty() {
        return Err("an unterminated block".to_string());
    }
    if pending.is_some() {
        return Err("a block header without a body".to_string());
    }
    Ok(blocks)
}

/// The first block of a type (the blocks of the outer level only).
fn find_block<'a>(blocks: &'a [Block], btype: &str) -> Option<&'a Block> {
    blocks.iter().find(|b| b.btype == btype && b.depth == 1)
}

/// Every absolute path a line names.
fn asset_paths(line: &str) -> Vec<String> {
    let mut found: Vec<String> = Vec::new();
    let mut rest = line;
    while let Some(start) = rest.find('"') {
        rest = &rest[start + 1..];
        let Some(end) = rest.find('"') else {
            break;
        };
        let value = &rest[..end];
        if value.starts_with('/') {
            found.push(value.to_string());
        }
        rest = &rest[end + 1..];
    }
    found
}

/// Renders a block as a SII file with a new type and a new name.
fn render_block(block: &Block, btype: &str, name: &str) -> String {
    let mut out = String::new();
    out.push_str("SiiNunit\n{\n");
    out.push_str(&format!("{} : {}\n{{\n", btype, name));
    for (key, value) in &block.items {
        let base = key.trim_end_matches("[]");
        if K_DROPPED_KEYS.contains(&base) {
            continue;
        }
        if base == "name" {
            out.push_str(&format!("\t{}: \"{}\"\n", key, K_STANDIN_NAME));
            continue;
        }
        out.push_str(&format!("\t{}: {}\n", key, value));
    }
    out.push_str("}\n}\n");
    out
}

/// The paths of every archive of the game folder.
///
/// The index is the exact answer to "is this asset really installed here?".
/// It also remembers the archive every path comes from - that is how the
/// stand-in proves that it never points at a DLC.
#[derive(Debug, Default)]
struct ArchiveIndex {
    /// The path of every member ("/def/x.sii").
    paths: HashSet<String>,
    /// The archive every member lives in.
    archive_of: HashMap<String, String>,
}

impl ArchiveIndex {
    /// Reads every archive of the game folder.
    fn build(game_root: &Path) -> ArchiveIndex {
        let mut index = ArchiveIndex::default();
        let Ok(entries) = fs::read_dir(game_root) else {
            return index;
        };
        let mut archives: Vec<PathBuf> = Vec::new();
        for entry in entries.flatten() {
            let name = entry.file_name().to_string_lossy().to_lowercase();
            if name.ends_with(".scs") {
                archives.push(entry.path());
            }
        }
        archives.sort();
        for path in archives {
            let archive_name = path
                .file_name()
                .map(|n| n.to_string_lossy().to_string())
                .unwrap_or_default();
            for member in crate::scs::read_archive_paths(&path) {
                let full = format!("/{}", member.trim_start_matches('/'));
                index.paths.insert(full.clone());
                index.archive_of.insert(full, archive_name.clone());
            }
        }
        index
    }

    /// The text of a member of the game ("/def/x.sii").
    fn read_text(&self, game_root: &Path, path: &str) -> Option<String> {
        let archive = self.archive_of.get(path)?;
        let data =
            crate::scs::read_archive_file(&game_root.join(archive), path.trim_start_matches('/'))?;
        Some(String::from_utf8_lossy(&data).into_owned())
    }

    /// True when the path lives inside a DLC archive.
    fn is_dlc(&self, path: &str) -> bool {
        self.archive_of
            .get(path)
            .map(|a| a.to_lowercase().starts_with("dlc_"))
            .unwrap_or(false)
    }
}

/// The base game definitions the stand-ins are built from.
struct StandInAssets {
    trailer_chassis: Block,
    trailer_body: Block,
    trailer_paint: Block,
    trailer_wheel: Block,
    trailer_def: Block,
    trailer_def_profiles: HashMap<String, Block>,
    cargo_proxy: Option<Block>,
    truck_chassis: Block,
    truck_cabin: Block,
    truck_paint: Block,
}

/// True for the definitions of a base game 1.54+ cargo accessory (`accessory_cargo_data`).
fn is_cargo_accessory_def(path: &str) -> bool {
    let Some(rest) = path.strip_prefix("/def/vehicle/cargo/") else {
        return false;
    };
    let parts: Vec<&str> = rest.split('/').collect();
    parts.len() == 2 && parts[1].starts_with("accessory_") && parts[1].ends_with(".sii")
}

/// True for the definitions of the chassis of a base game trailer.
fn is_trailer_chassis_def(path: &str) -> bool {
    let Some(rest) = path.strip_prefix("/def/vehicle/trailer/") else {
        return false;
    };
    let parts: Vec<&str> = rest.split('/').collect();
    parts.len() == 3 && parts[2].starts_with("chassis") && parts[2].ends_with(".sii")
}

/// True for the definitions of the body of a base game trailer.
fn is_trailer_body_def(path: &str) -> bool {
    let Some(rest) = path.strip_prefix("/def/vehicle/trailer_owned/") else {
        return false;
    };
    let parts: Vec<&str> = rest.split('/').collect();
    parts.len() == 3 && parts[1] == "body" && parts[2].ends_with(".sii")
}

/// True for the definitions of a base game trailer paint job.
fn is_trailer_paint_def(path: &str) -> bool {
    let Some(rest) = path.strip_prefix("/def/vehicle/trailer/") else {
        return false;
    };
    let parts: Vec<&str> = rest.split('/').collect();
    parts.len() == 4
        && (parts[2] == "special_paint_job" || parts[2] == "custom_paint_job")
        && parts[3].ends_with(".sii")
}

/// True for the definitions of a base game trailer wheel.
fn is_trailer_wheel_def(path: &str) -> bool {
    let Some(rest) = path.strip_prefix("/def/vehicle/t_wheel/") else {
        return false;
    };
    let rest = rest.trim_start_matches('/');
    !rest.is_empty() && !rest.contains('/') && rest.ends_with(".sii")
}

/// True for the definitions of the chassis of a base game truck.
fn is_truck_chassis_def(path: &str) -> bool {
    let Some(rest) = path.strip_prefix("/def/vehicle/truck/") else {
        return false;
    };
    let parts: Vec<&str> = rest.split('/').collect();
    parts.len() == 3 && parts[1] == "chassis" && parts[2].ends_with(".sii")
}

/// True for the definitions of the cabin of a base game truck.
fn is_truck_cabin_def(path: &str) -> bool {
    let Some(rest) = path.strip_prefix("/def/vehicle/truck/") else {
        return false;
    };
    let parts: Vec<&str> = rest.split('/').collect();
    parts.len() == 3 && parts[1] == "cabin" && parts[2].ends_with(".sii")
}

/// True for the definitions of a base game truck paint job.
fn is_truck_paint_def(path: &str) -> bool {
    let Some(rest) = path.strip_prefix("/def/vehicle/truck/") else {
        return false;
    };
    let parts: Vec<&str> = rest.split('/').collect();
    parts.len() == 3 && parts[1] == "paint_job" && parts[2].ends_with(".sii")
}

/// The rank of a candidate - the lower the better.
fn rank(path: &str, preferred: &[&str]) -> usize {
    preferred
        .iter()
        .position(|needle| path.contains(needle))
        .unwrap_or(preferred.len())
}

/// The candidates of a kind, the best one first.
fn candidates(index: &ArchiveIndex, matches: fn(&str) -> bool, preferred: &[&str]) -> Vec<String> {
    let mut found: Vec<String> = index.paths.iter().filter(|p| matches(p)).cloned().collect();
    found.sort_by(|a, b| {
        rank(a, preferred)
            .cmp(&rank(b, preferred))
            .then_with(|| a.cmp(b))
    });
    found
}

/// The block of a definition, when it is complete and all of its assets are
/// installed.
fn usable_block(
    blocks: &[Block],
    btype: &str,
    required: &[&str],
    index: &ArchiveIndex,
) -> Option<Block> {
    let block = find_block(blocks, btype)?;
    let complete = required.iter().all(|key| {
        if key.ends_with("[]") {
            !block.values(key).is_empty()
        } else {
            block.value(key).is_some()
        }
    });
    if !complete {
        return None;
    }
    // Every asset the block names has to be really installed - and it must
    // NEVER be an asset of a DLC: the stand-in has to work on a player who
    // does not own the DLC.
    if !block
        .asset_paths()
        .iter()
        .all(|asset| index.paths.contains(asset) && !index.is_dlc(asset))
    {
        return None;
    }
    Some(block.clone())
}

/// Finds a base game definition whose assets are ALL installed.
///
/// The definition is read out of the game - nothing is hard coded - and
/// every asset it names has to exist in the index. The first definition
/// that is complete wins.
fn discover(
    game_root: &Path,
    index: &ArchiveIndex,
    matches: fn(&str) -> bool,
    preferred: &[&str],
    btype: &str,
    required: &[&str],
) -> Option<Block> {
    for path in candidates(index, matches, preferred) {
        let Some(text) = index.read_text(game_root, &path) else {
            continue;
        };
        let Ok(blocks) = parse_sii(&text) else {
            continue;
        };
        if let Some(block) = usable_block(&blocks, btype, required, index) {
            return Some(block);
        }
    }
    None
}

/// Discovers the base game assets the stand-ins point at.
fn discover_assets(game_root: &Path, index: &ArchiveIndex) -> Result<StandInAssets, String> {
    let trailer_chassis = discover(
        game_root,
        index,
        is_trailer_chassis_def,
        &[
            "scs_box/curtain_sider/chassis_bd",
            "scs_box/curtain_sider/",
            "scs_box/",
        ],
        "accessory_chassis_data",
        &[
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
    .ok_or("no base game trailer chassis is installed")?;

    let trailer_body = discover(
        game_root,
        index,
        is_trailer_body_def,
        &[
            "trailer_owned/scs.box/body/curtain_78.sii",
            "trailer_owned/scs.box/body/",
        ],
        "accessory_trailer_body_data",
        &["model", "collision"],
    )
    .ok_or("no base game trailer body is installed")?;

    let trailer_paint = discover(
        game_root,
        index,
        is_trailer_paint_def,
        &[
            "trailer/scs_box/curtain_sider/special_paint_job/",
            "trailer/",
        ],
        "accessory_paint_job_data",
        &["paint_job_mask"],
    )
    .ok_or("no base game trailer paint job is installed")?;

    let trailer_wheel = discover(
        game_root,
        index,
        is_trailer_wheel_def,
        &[
            "t_wheel/single_385_55_steel.sii",
            "t_wheel/",
            "trailer_wheel/r_tire/",
        ],
        "accessory_wheel_data",
        &["model"],
    )
    .ok_or("no base game trailer wheel is installed")?;

    let truck_chassis = discover(
        game_root,
        index,
        is_truck_chassis_def,
        &["truck/man.tgx/chassis/4x2.sii", "truck/"],
        "accessory_chassis_data",
        &["detail_model", "collision"],
    )
    .ok_or("no base game truck chassis is installed")?;

    let truck_cabin = discover(
        game_root,
        index,
        is_truck_cabin_def,
        &["truck/man.tgx/cabin/xl_cab.sii", "truck/"],
        "accessory_cabin_data",
        &["detail_model", "collision"],
    )
    .ok_or("no base game truck cabin is installed")?;

    let truck_paint = discover(
        game_root,
        index,
        is_truck_paint_def,
        &["truck/man.tgx/paint_job/", "truck/"],
        "accessory_paint_job_data",
        &["base_color"],
    )
    .ok_or("no base game truck paint job is installed")?;

    // Discover multi-profile vanilla `trailer_def` entries (single_3 curtain/reefer/
    // dryvan/flatbed/container/fueltank/silo/lowbed/log, bdouble, double, hct).
    let mut trailer_def_profiles: HashMap<String, Block> = HashMap::new();
    for (profile_key, rel_path) in K_TRAILER_DEF_PROFILES {
        let Some(text) = index.read_text(game_root, &format!("/{}", rel_path)) else {
            continue;
        };
        let Ok(blocks) = parse_sii(&text) else {
            continue;
        };
        if let Some(block) = find_block(&blocks, "trailer_def") {
            trailer_def_profiles.insert((*profile_key).to_string(), block.clone());
        }
    }

    // Default physical definition of the trailer (falls back to any discovered profile).
    let trailer_def = if let Some(b) = trailer_def_profiles.get("curtain").cloned() {
        b
    } else {
        let Some(text) = index.read_text(game_root, &format!("/{}", K_BASE_TRAILER_DEF)) else {
            return Err("the base game trailer definition is not readable".to_string());
        };
        let blocks =
            parse_sii(&text).map_err(|e| format!("the base game trailer definition: {}", e))?;
        find_block(&blocks, "trailer_def")
            .cloned()
            .ok_or_else(|| {
                "the base game trailer definition has no trailer_def block".to_string()
            })?
    };

    // Tier 3 (1.54+ decoupled cargo proxy): discover a verified vanilla cargo model
    // (`accessory_cargo_data`) whose model/collision assets all exist in base archives.
    let cargo_proxy = discover(
        game_root,
        index,
        is_cargo_accessory_def,
        &[
            "cargo/excavator/accessory_excavator.sii",
            "cargo/bricks/accessory_bricks.sii",
            "cargo/acetylene/accessory_container_20.sii",
            "cargo/",
        ],
        "accessory_cargo_data",
        &["model", "collision"],
    );

    Ok(StandInAssets {
        trailer_chassis,
        trailer_body,
        trailer_paint,
        trailer_wheel,
        trailer_def,
        trailer_def_profiles,
        cargo_proxy,
        truck_chassis,
        truck_cabin,
        truck_paint,
    })
}

/// The files of one family - the name and the content of each of them.
fn family_files(family: &str, assets: &StandInAssets) -> Vec<(String, String)> {
    let profile_key = preferred_trailer_profile_for(family);
    let selected_trailer_def = assets
        .trailer_def_profiles
        .get(profile_key)
        .unwrap_or(&assets.trailer_def);

    let mut files = vec![
        (
            format!(
                "base/def/vehicle/trailer/trump_standin_{}_chassis.sii",
                family
            ),
            render_block(
                &assets.trailer_chassis,
                "accessory_chassis_data",
                &format!(".trump_standin_{}_chassis", family),
            ),
        ),
        (
            format!("base/def/vehicle/trailer/trump_standin_{}_body.sii", family),
            render_block(
                &assets.trailer_body,
                "accessory_trailer_body_data",
                &format!(".trump_standin_{}_body", family),
            ),
        ),
        (
            format!(
                "base/def/vehicle/trailer/trump_standin_{}_paint.sii",
                family
            ),
            render_block(
                &assets.trailer_paint,
                "accessory_paint_job_data",
                &format!(".trump_standin_{}_paint", family),
            ),
        ),
        (
            format!(
                "base/def/vehicle/trailer/trump_standin_{}_wheel.sii",
                family
            ),
            render_block(
                &assets.trailer_wheel,
                "accessory_wheel_data",
                &format!(".trump_standin_{}_wheel", family),
            ),
        ),
        (
            format!("base/def/vehicle/trailer_defs/trump_standin_{}.sii", family),
            render_block(
                selected_trailer_def,
                "trailer_def",
                &format!("trailer_def.trump_standin.{}", family),
            ),
        ),
        (
            format!(
                "base/def/vehicle/truck/trump_standin_{}_chassis.sii",
                family
            ),
            render_block(
                &assets.truck_chassis,
                "accessory_chassis_data",
                &format!(".trump_standin_{}_chassis", family),
            ),
        ),
        (
            format!("base/def/vehicle/truck/trump_standin_{}_cab.sii", family),
            render_block(
                &assets.truck_cabin,
                "accessory_cabin_data",
                &format!(".trump_standin_{}_cab", family),
            ),
        ),
        (
            format!("base/def/vehicle/truck/trump_standin_{}_paint.sii", family),
            render_block(
                &assets.truck_paint,
                "accessory_paint_job_data",
                &format!(".trump_standin_{}_paint", family),
            ),
        ),
    ];

    if is_cargo_dlc_family(family) {
        if let Some(cargo) = &assets.cargo_proxy {
            files.push((
                format!(
                    "base/def/vehicle/cargo/trump_standin_{}_cargo.sii",
                    family
                ),
                render_block(
                    cargo,
                    "accessory_cargo_data",
                    &format!(".trump_standin_{}_cargo", family),
                ),
            ));
        }
    }

    files
}

/// Writes a file and creates the folders it lives in.
fn write_file(path: &Path, content: &str) -> io::Result<()> {
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent)?;
    }
    fs::write(path, content)
}

/// Checks the pack that was written.
///
/// Every file is read back, parsed as SII text and every path it names is
/// looked up in the index. A path that is not installed - or that lives in a
/// DLC archive - is an error: the game would crash on it.
fn verify_pack(index: &ArchiveIndex, out_dir: &Path, files: &[String]) -> Result<(), String> {
    for relative in files {
        let path = out_dir.join(relative);
        let text =
            fs::read_to_string(&path).map_err(|e| format!("{} cannot be read: {}", relative, e))?;
        parse_sii(&text).map_err(|e| format!("{} is not valid SII text: {}", relative, e))?;
        for line in text.lines() {
            for asset in asset_paths(line) {
                if !index.paths.contains(&asset) {
                    return Err(format!(
                        "{} names the asset {}, which is not installed",
                        relative, asset
                    ));
                }
                if index.is_dlc(&asset) {
                    return Err(format!("{} names the DLC asset {}", relative, asset));
                }
            }
        }
    }
    Ok(())
}

/// Generates the stand-in pack of every known DLC family.
///
/// The pack is written into `out_dir` and holds one definition per accessory
/// kind, so the engine always finds the block type it expects in the file it
/// loads. Returns the list of the files that were written.
pub fn generate_standin_pack(game_root: &Path, out_dir: &Path) -> io::Result<Vec<String>> {
    let families: Vec<String> = K_STAND_IN_FAMILIES.iter().map(|f| f.to_string()).collect();
    generate_standin_pack_for(game_root, out_dir, &families)
}

/// Generates the stand-in pack of the given DLC families.
///
/// The pack is written into `out_dir` and holds one definition per accessory
/// kind, so the engine always finds the block type it expects in the file it
/// loads. Returns the list of the files that were written.
pub fn generate_standin_pack_for(
    game_root: &Path,
    out_dir: &Path,
    families: &[String],
) -> io::Result<Vec<String>> {
    let index = ArchiveIndex::build(game_root);
    if index.paths.is_empty() {
        return Err(io::Error::new(
            io::ErrorKind::NotFound,
            "the game folder holds no readable archive - the stand-in cannot be built",
        ));
    }
    let assets = discover_assets(game_root, &index).map_err(io::Error::other)?;

    let mut written: Vec<String> = Vec::new();
    write_file(&out_dir.join("manifest.sii"), K_MANIFEST)?;
    written.push("manifest.sii".to_string());

    for family in families {
        let family = family.trim();
        if family.is_empty() {
            continue;
        }
        for (relative, content) in family_files(family, &assets) {
            write_file(&out_dir.join(&relative), &content)?;
            written.push(relative);
        }
    }

    verify_pack(&index, out_dir, &written).map_err(io::Error::other)?;

    Ok(written)
}

/// The folder of the game's mod directory ("Documents\<Game>\mod").
///
/// The mod folder sits next to the "home" folder of the game.
pub fn game_mod_dir(cfg: &crate::types::AppConfig) -> Option<PathBuf> {
    let game_name = if cfg.selected_game == "ats" {
        "American Truck Simulator"
    } else {
        "Euro Truck Simulator 2"
    };
    let documents = std::env::var("USERPROFILE")
        .ok()
        .filter(|p| !p.trim().is_empty())
        .map(|p| PathBuf::from(p).join("Documents"))
        .or_else(|| {
            std::env::var("APPDATA").ok().and_then(|p| {
                PathBuf::from(p)
                    .parent()
                    .map(|parent| parent.join("Documents"))
            })
        })?;
    let dir = documents.join(game_name).join("mod");
    // The game creates the folder itself on the first run - the launcher
    // only writes into it.
    let _ = fs::create_dir_all(&dir);
    Some(dir)
}

/// The file of a family in the generated pack.
fn pack_file(family: &str) -> String {
    format!(
        "base/def/vehicle/trailer/trump_standin_{}_chassis.sii",
        family
    )
}

/// True when the pack of a family is really installed.
fn pack_installed(cfg: &crate::types::AppConfig, family: &str) -> bool {
    let Some(mod_dir) = game_mod_dir(cfg) else {
        return false;
    };
    mod_dir
        .join("trump_standin")
        .join(pack_file(family))
        .is_file()
}

/// The catalogue file (the launcher looks in the same places as the curated
/// mod manifest).
fn catalogue_path(root_dir: &Path) -> Option<PathBuf> {
    let candidates = [
        root_dir.join("src").join("manifest_standins.json"),
        root_dir
            .join("launcher-gui")
            .join("src")
            .join("manifest_standins.json"),
        PathBuf::from("D:\\TruckRoadMP\\src\\manifest_standins.json"),
        PathBuf::from("D:\\TruckRoadMP\\launcher-gui\\src\\manifest_standins.json"),
    ];
    candidates.into_iter().find(|c| c.exists())
}

/// The game folder of the selected game.
fn game_root(cfg: &crate::types::AppConfig) -> Option<PathBuf> {
    let raw = if cfg.selected_game == "ats" {
        cfg.ats_path.clone()
    } else {
        Some(cfg.ets2_path.clone())
    };
    let path = raw?;
    if path.trim().is_empty() {
        return None;
    }
    Some(PathBuf::from(path))
}

/// The DLC archives the player owns.
///
/// The game folder holds one archive per DLC ("dlc_krone.scs"). The name is
/// the family of the DLC ("dlc_krone" -> "krone"), which is also how the
/// definition paths of the parts are named.
pub fn owned_dlc_families(game_root: &Path) -> HashSet<String> {
    let mut families = HashSet::new();
    let entries = match fs::read_dir(game_root) {
        Ok(e) => e,
        Err(_) => return families,
    };
    for entry in entries.flatten() {
        let name = entry.file_name().to_string_lossy().to_lowercase();
        if !name.starts_with("dlc_") {
            continue;
        }
        let Some(stem) = name.strip_prefix("dlc_") else {
            continue;
        };
        let Some(family) = stem.split('.').next() else {
            continue;
        };
        if family.is_empty() {
            continue;
        }
        families.insert(family.to_string());
    }
    families
}

/// Reads the stand-in catalogue.
fn load_catalogue(root_dir: &Path) -> serde_json::Value {
    let Some(path) = catalogue_path(root_dir) else {
        return serde_json::json!({ "standins": [] });
    };
    let Ok(text) = fs::read_to_string(path) else {
        return serde_json::json!({ "standins": [] });
    };
    serde_json::from_str(&text).unwrap_or_else(|_| serde_json::json!({ "standins": [] }))
}

/// The file the client reads to know which definitions are really installed.
fn asset_index_path() -> PathBuf {
    let base = std::env::var("APPDATA")
        .unwrap_or_else(|_| ".".to_string())
        .replace('/', "\\");
    PathBuf::from(base)
        .join("truckroad-launcher")
        .join("asset_index.txt")
}

/// Builds the index of the locally installed definitions and writes it for the
/// client.
///
/// The index is the exact answer to "is this part really installed here?" - a
/// definition that names a missing asset crashes the game when the engine
/// loads it. The client uses it for the crash guard and for the stand-in
/// substitution.
pub fn build_asset_index(cfg: &crate::types::AppConfig) -> serde_json::Value {
    let Some(root) = game_root(cfg) else {
        return serde_json::json!({ "success": false, "error": "the game folder is unknown" });
    };

    let index = crate::scs::build_local_index(&root);
    let owned = crate::scs::owned_dlc_families(&root);

    let path = asset_index_path();
    if let Some(parent) = path.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let mut sorted: Vec<&String> = index.iter().collect();
    sorted.sort();
    let mut text = String::with_capacity(sorted.len() * 48);
    for path in sorted {
        text.push_str(path);
        text.push('\n');
    }
    if let Err(e) = fs::write(&path, text) {
        return serde_json::json!({ "success": false, "error": e.to_string() });
    }

    serde_json::json!({
        "success": true,
        "path": path.to_string_lossy(),
        "definitions": index.len(),
        "ownedDlcCount": owned.len(),
    })
}

/// The state of every stand-in of the catalogue.
pub fn standin_status(root_dir: &Path, cfg: &crate::types::AppConfig) -> serde_json::Value {
    let catalogue = load_catalogue(root_dir);
    let entries = catalogue
        .get("standins")
        .and_then(|v| v.as_array())
        .cloned()
        .unwrap_or_default();

    let owned = match game_root(cfg) {
        Some(root) => owned_dlc_families(&root),
        None => HashSet::new(),
    };
    let installed = mods::get_installed_mods();
    let installed_names: HashSet<String> = installed
        .iter()
        .map(|m| m.filename.trim_end_matches(".disabled").to_lowercase())
        .collect();

    let mut list = Vec::new();
    for entry in entries {
        let mut obj = entry.as_object().cloned().unwrap_or_default();

        let family = obj
            .get("dlc")
            .and_then(|v| v.as_str())
            .unwrap_or("")
            .to_lowercase();
        let filename = obj
            .get("filename")
            .and_then(|v| v.as_str())
            .unwrap_or("")
            .to_lowercase();

        let dlc_owned = owned.contains(&family);
        // The stand-in is installed when its package is in the mod folder or
        // when the generated pack holds the family.
        let standin_installed = (!filename.is_empty() && installed_names.contains(&filename))
            || (!family.is_empty() && pack_installed(cfg, &family));

        // "needed" = the player does NOT own the DLC, so the stand-in has to
        // be there for the other drivers' vehicles to be complete.
        let needed = !dlc_owned && !filename.is_empty();

        let status = if dlc_owned {
            "dlc_owned"
        } else if standin_installed {
            "installed"
        } else {
            "missing"
        };

        obj.insert("dlcOwned".to_string(), serde_json::json!(dlc_owned));
        obj.insert(
            "standinInstalled".to_string(),
            serde_json::json!(standin_installed),
        );
        obj.insert("needed".to_string(), serde_json::json!(needed));
        obj.insert("status".to_string(), serde_json::json!(status));
        list.push(serde_json::Value::Object(obj));
    }

    let missing = list
        .iter()
        .filter(|e| e.get("status").and_then(|v| v.as_str()) == Some("missing"))
        .count();

    serde_json::json!({
        "success": true,
        "standins": list,
        "missingCount": missing,
        "ownedDlcCount": owned.len(),
    })
}

/// Installs every stand-in that is needed and missing.
///
/// This is the MANDATORY part: the launcher runs it before the game starts,
/// so a player without the DLC still sees the other drivers' vehicles in
/// full. It never asks - the stand-ins are free and they are the price of
/// the multiplayer.
///
/// The stand-ins are GENERATED locally out of the base game assets - nothing
/// is downloaded and no commercial DLC content is copied. A player who owns
/// the DLC keeps the real thing.
pub fn ensure_standins(root_dir: &Path, cfg: &crate::types::AppConfig) -> serde_json::Value {
    // The index of the locally installed definitions is refreshed first - the
    // client needs it for the crash guard.
    let index = build_asset_index(cfg);

    let status = standin_status(root_dir, cfg);
    let entries = status
        .get("standins")
        .and_then(|v| v.as_array())
        .cloned()
        .unwrap_or_default();

    // The families whose DLC the player does NOT own.
    let mut missing_families: Vec<String> = Vec::new();
    let mut installed = Vec::new();
    let mut failed = Vec::new();
    let mut skipped = Vec::new();
    let mut folder = String::new();

    for entry in &entries {
        let state = entry.get("status").and_then(|v| v.as_str()).unwrap_or("");
        let id = entry
            .get("id")
            .and_then(|v| v.as_str())
            .unwrap_or("")
            .to_string();
        let family = entry
            .get("dlc")
            .and_then(|v| v.as_str())
            .unwrap_or("")
            .to_string();

        match state {
            // The player owns the DLC - the real content is used.
            "dlc_owned" | "installed" => skipped.push(id),
            "missing" => {
                if !family.trim().is_empty() && !missing_families.contains(&family) {
                    missing_families.push(family);
                }
            }
            _ => {}
        }
    }

    if !missing_families.is_empty() {
        match (game_root(cfg), game_mod_dir(cfg)) {
            (Some(root), Some(mod_dir)) => {
                let target = mod_dir.join("trump_standin");
                match generate_standin_pack_for(&root, &target, &missing_families) {
                    Ok(files) => {
                        installed = missing_families.clone();
                        folder = target.to_string_lossy().to_string();
                        log_generated(&target, files.len());
                    }
                    Err(e) => {
                        failed.push(serde_json::json!({
                            "id": "standin_pack",
                            "error": e.to_string(),
                        }));
                    }
                }
            }
            _ => {
                failed.push(serde_json::json!({
                    "id": "standin_pack",
                    "error": "the game folder or the mod folder is unknown",
                }));
            }
        }
    } else if entries.is_empty() {
        // The catalogue is not there at all - the whole pack is built
        // instead. Having the stand-ins is better than having nothing.
        match (game_root(cfg), game_mod_dir(cfg)) {
            (Some(root), Some(mod_dir)) => {
                let target = mod_dir.join("trump_standin");
                match generate_standin_pack(&root, &target) {
                    Ok(files) => {
                        installed = K_STAND_IN_FAMILIES.iter().map(|f| f.to_string()).collect();
                        folder = target.to_string_lossy().to_string();
                        log_generated(&target, files.len());
                    }
                    Err(e) => {
                        failed.push(serde_json::json!({
                            "id": "standin_pack",
                            "error": e.to_string(),
                        }));
                    }
                }
            }
            _ => {
                failed.push(serde_json::json!({
                    "id": "standin_pack",
                    "error": "the game folder or the mod folder is unknown",
                }));
            }
        }
    }

    serde_json::json!({
        "success": true,
        "installed": installed,
        "skipped": skipped,
        "failed": failed,
        "installedCount": installed.len(),
        "failedCount": failed.len(),
        "folder": folder,
        "assetIndex": index,
    })
}

/// Writes a line into the launcher's log file.
fn log_generated(target: &Path, count: usize) {
    let base = std::env::var("APPDATA").unwrap_or_else(|_| ".".to_string());
    let path = PathBuf::from(base)
        .join("truckroad-launcher")
        .join("launcher.log");
    if let Some(parent) = path.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let line = format!(
        "[Standin] {} stand-in definitions written into {}\n",
        count,
        target.display()
    );
    if let Ok(mut file) = fs::OpenOptions::new().create(true).append(true).open(&path) {
        use std::io::Write;
        let _ = file.write_all(line.as_bytes());
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_owned_dlc_families_are_read_from_the_game_folder() {
        let dir = std::env::temp_dir().join("trmp_standin_test");
        let _ = fs::create_dir_all(&dir);
        // The archives of the DLCs the player owns.
        for name in ["dlc_krone.scs", "dlc_wielton.scs", "dlc_lines.scs"] {
            fs::write(dir.join(name), b"x").unwrap();
        }
        // Something that is not a DLC.
        fs::write(dir.join("base.scs"), b"x").unwrap();
        fs::write(dir.join("readme.rtf"), b"x").unwrap();

        let owned = owned_dlc_families(&dir);
        assert!(owned.contains("krone"), "the Krone DLC is owned");
        assert!(owned.contains("wielton"), "the Wielton DLC is owned");
        assert!(owned.contains("lines"), "the lines paint pack is owned");
        assert!(!owned.contains("base"), "the base game is not a DLC");
        assert_eq!(owned.len(), 3, "only the DLC archives count");

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn test_a_missing_game_folder_owns_nothing() {
        let owned = owned_dlc_families(Path::new("Z:\\does_not_exist"));
        assert!(owned.is_empty());
    }

    /// The values of a definition are read out of its block.
    #[test]
    fn test_the_values_of_a_definition_are_read_out_of_its_block() {
        let text = "SiiNunit\n{\ntrailer_def : x\n{\n\tchassis_mass: 11720\n\tlength: 22.7 # metres\n\tbody_type: curtainside\n}\n}\n";
        let blocks = parse_sii(text).expect("the definition is parsed");
        let block = find_block(&blocks, "trailer_def").expect("the block is there");
        assert_eq!(block.value("chassis_mass"), Some("11720"));
        assert_eq!(block.value("length"), Some("22.7"));
        assert_eq!(block.value("body_type"), Some("curtainside"));
        assert_eq!(block.value("axles"), None);
    }

    /// A definition is only used when every asset it names is installed.
    #[test]
    fn test_a_definition_is_only_used_when_all_of_its_assets_are_installed() {
        let text = "SiiNunit\n{\naccessory_chassis_data : .chassis\n{\n\tmodel: \"/vehicle/c.pmd\"\n\tcollision: \"/vehicle/c.pmc\"\n}\n}\n";
        let blocks = parse_sii(text).expect("the definition is parsed");

        // An index that holds only a part of the assets must not be used.
        let mut index = ArchiveIndex::default();
        index.paths.insert("/vehicle/c.pmd".to_string());
        assert!(usable_block(
            &blocks,
            "accessory_chassis_data",
            &["model", "collision"],
            &index
        )
        .is_none());

        // A complete index is used.
        index.paths.insert("/vehicle/c.pmc".to_string());
        let block = usable_block(
            &blocks,
            "accessory_chassis_data",
            &["model", "collision"],
            &index,
        )
        .expect("the definition is complete");
        assert_eq!(block.value("model"), Some("\"/vehicle/c.pmd\""));
    }

    /// The generated definitions hold the blocks the client expects.
    #[test]
    fn test_the_generated_definitions_hold_the_expected_blocks() {
        let assets = StandInAssets {
            trailer_chassis: Block {
                btype: "accessory_chassis_data".to_string(),
                name: ".chassis".to_string(),
                depth: 1,
                items: vec![
                    ("detail_model".to_string(), "\"/vehicle/c.pmd\"".to_string()),
                    ("model".to_string(), "\"/vehicle/c.pmd\"".to_string()),
                    ("lods[]".to_string(), "\"/vehicle/c_lod1.pmd\"".to_string()),
                    ("collision".to_string(), "\"/vehicle/c.pmc\"".to_string()),
                    ("defaults[]".to_string(), "\"/def/x.sii\"".to_string()),
                ],
            },
            trailer_body: Block {
                btype: "accessory_trailer_body_data".to_string(),
                name: ".body".to_string(),
                depth: 1,
                items: vec![
                    ("model".to_string(), "\"/vehicle/b.pmd\"".to_string()),
                    ("collision".to_string(), "\"/vehicle/b.pmc\"".to_string()),
                ],
            },
            trailer_paint: Block {
                btype: "accessory_paint_job_data".to_string(),
                name: ".paint".to_string(),
                depth: 1,
                items: vec![(
                    "paint_job_mask".to_string(),
                    "\"/vehicle/mask.tobj\"".to_string(),
                )],
            },
            trailer_wheel: Block {
                btype: "accessory_wheel_data".to_string(),
                name: ".wheel".to_string(),
                depth: 1,
                items: vec![("model".to_string(), "\"/vehicle/w.pmd\"".to_string())],
            },
            trailer_def: Block {
                btype: "trailer_def".to_string(),
                name: "trailer_def.x".to_string(),
                depth: 1,
                items: vec![
                    ("chassis_mass".to_string(), "11720".to_string()),
                    ("body_type".to_string(), "curtainside".to_string()),
                ],
            },
            trailer_def_profiles: {
                let mut m = HashMap::new();
                m.insert(
                    "silo".to_string(),
                    Block {
                        btype: "trailer_def".to_string(),
                        name: "trailer_def.scs.silo".to_string(),
                        depth: 1,
                        items: vec![
                            ("chassis_mass".to_string(), "5800".to_string()),
                            ("body_type".to_string(), "silo".to_string()),
                        ],
                    },
                );
                m.insert(
                    "lowbed".to_string(),
                    Block {
                        btype: "trailer_def".to_string(),
                        name: "trailer_def.scs.lowbed".to_string(),
                        depth: 1,
                        items: vec![
                            ("chassis_mass".to_string(), "8200".to_string()),
                            ("body_type".to_string(), "lowbed".to_string()),
                        ],
                    },
                );
                m
            },
            cargo_proxy: Some(Block {
                btype: "accessory_cargo_data".to_string(),
                name: ".cargo".to_string(),
                depth: 1,
                items: vec![
                    ("model".to_string(), "\"/vehicle/cargo.pmd\"".to_string()),
                    ("collision".to_string(), "\"/vehicle/cargo.pmc\"".to_string()),
                ],
            }),
            truck_chassis: Block {
                btype: "accessory_chassis_data".to_string(),
                name: ".chassis".to_string(),
                depth: 1,
                items: vec![("collision".to_string(), "\"/vehicle/tc.pmc\"".to_string())],
            },
            truck_cabin: Block {
                btype: "accessory_cabin_data".to_string(),
                name: ".cab".to_string(),
                depth: 1,
                items: vec![("collision".to_string(), "\"/vehicle/cab.pmc\"".to_string())],
            },
            truck_paint: Block {
                btype: "accessory_paint_job_data".to_string(),
                name: ".paint".to_string(),
                depth: 1,
                items: vec![("base_color".to_string(), "(0.1, 0.1, 0.1)".to_string())],
            },
        };

        let files = family_files("krone", &assets);
        let find = |needle: &str| {
            files
                .iter()
                .find(|(name, _)| name.contains(needle))
                .map(|(_, content)| content.clone())
                .unwrap_or_default()
        };

        let chassis = find("trailer/trump_standin_krone_chassis.sii");
        assert!(chassis.contains("accessory_chassis_data : .trump_standin_krone_chassis"));
        assert!(chassis.contains("model: \"/vehicle/c.pmd\""));
        assert!(chassis.contains("collision: \"/vehicle/c.pmc\""));
        assert!(chassis.contains("lods[]: \"/vehicle/c_lod1.pmd\""));
        assert!(!chassis.contains("defaults[]"), "the defaults are dropped");

        let body = find("trailer/trump_standin_krone_body.sii");
        assert!(body.contains("accessory_trailer_body_data : .trump_standin_krone_body"));
        assert!(body.contains("model: \"/vehicle/b.pmd\""));

        let paint = find("trailer/trump_standin_krone_paint.sii");
        assert!(paint.contains("accessory_paint_job_data : .trump_standin_krone_paint"));

        let wheel = find("trailer/trump_standin_krone_wheel.sii");
        assert!(wheel.contains("accessory_wheel_data : .trump_standin_krone_wheel"));
        assert!(wheel.contains("model: \"/vehicle/w.pmd\""));

        let def = find("trailer_defs/trump_standin_krone.sii");
        assert!(def.contains("trailer_def : trailer_def.trump_standin.krone"));
        assert!(def.contains("chassis_mass: 11720"));

        let truck_chassis = find("truck/trump_standin_krone_chassis.sii");
        assert!(truck_chassis.contains("accessory_chassis_data : .trump_standin_krone_chassis"));

        let cab = find("truck/trump_standin_krone_cab.sii");
        assert!(cab.contains("accessory_cabin_data : .trump_standin_krone_cab"));

        let truck_paint = find("truck/trump_standin_krone_paint.sii");
        assert!(truck_paint.contains("accessory_paint_job_data : .trump_standin_krone_paint"));

        // Feldbinder selects the silo trailer_def profile (not curtainsider b-double).
        let feld_files = family_files("feldbinder", &assets);
        let feld_def = feld_files
            .iter()
            .find(|(n, _)| n.contains("trailer_defs/trump_standin_feldbinder.sii"))
            .map(|(_, c)| c.as_str())
            .unwrap_or("");
        assert!(feld_def.contains("body_type: silo"));

        // Heavy Cargo DLC selects lowbed profile + emits Tier 3 cargo proxy (`accessory_cargo_data`).
        let hc_files = family_files("heavy_cargo", &assets);
        let hc_def = hc_files
            .iter()
            .find(|(n, _)| n.contains("trailer_defs/trump_standin_heavy_cargo.sii"))
            .map(|(_, c)| c.as_str())
            .unwrap_or("");
        assert!(hc_def.contains("body_type: lowbed"));
        let hc_cargo = hc_files
            .iter()
            .find(|(n, _)| n.contains("cargo/trump_standin_heavy_cargo_cargo.sii"))
            .map(|(_, c)| c.as_str())
            .unwrap_or("");
        assert!(hc_cargo.contains("accessory_cargo_data : .trump_standin_heavy_cargo_cargo"));

        // Every file of the family is valid SII text.
        for (name, content) in files.iter().chain(feld_files.iter()).chain(hc_files.iter()) {
            parse_sii(content).unwrap_or_else(|e| panic!("{}: {}", name, e));
        }
    }

    /// The real game: the stand-in has to be buildable out of the assets that
    /// are really installed.
    #[test]
    fn test_the_stand_in_pack_is_built_out_of_the_real_game() {
        let candidates = [
            r"D:\Steam\steamapps\common\Euro Truck Simulator 2",
            r"C:\Program Files (x86)\Steam\steamapps\common\Euro Truck Simulator 2",
            r"D:\Steam\steamapps\common\American Truck Simulator",
            r"C:\Program Files (x86)\Steam\steamapps\common\American Truck Simulator",
        ];
        let Some(root) = candidates.iter().find(|p| Path::new(p).is_dir()) else {
            println!("  (oyun klasoru yok - test atlandi)");
            return;
        };

        let index = ArchiveIndex::build(Path::new(root));
        assert!(!index.paths.is_empty(), "the game folder is readable");

        let out = std::env::temp_dir().join("trmp_standin_pack_test");
        let _ = fs::remove_dir_all(&out);
        let files = generate_standin_pack_for(
            Path::new(root),
            &out,
            &["krone".to_string(), "schmitz".to_string()],
        )
        .expect("the pack is generated");

        assert!(files.iter().any(|f| f == "manifest.sii"));
        for family in ["krone", "schmitz"] {
            for kind in ["chassis", "body", "paint", "wheel"] {
                let name = format!(
                    "base/def/vehicle/trailer/trump_standin_{}_{}.sii",
                    family, kind
                );
                assert!(files.contains(&name), "{} is missing", name);
                let path = out.join(&name);
                assert!(path.exists(), "{} was not written", path.display());
                let text = fs::read_to_string(&path).expect("the definition is readable");
                assert!(text.starts_with("SiiNunit"));
                assert!(text.contains("trump_standin_"));
                parse_sii(&text).expect("the definition is valid SII text");
            }
            for kind in ["chassis", "cab", "paint"] {
                let name = format!(
                    "base/def/vehicle/truck/trump_standin_{}_{}.sii",
                    family, kind
                );
                assert!(files.contains(&name), "{} is missing", name);
                assert!(out.join(&name).exists(), "{} was not written", name);
            }
            let def = out.join(format!(
                "base/def/vehicle/trailer_defs/trump_standin_{}.sii",
                family
            ));
            assert!(def.exists());
        }

        // Every asset path that was written has to exist in the game - and it
        // must never be an asset of a DLC.
        for relative in &files {
            if !relative.ends_with(".sii") || relative == "manifest.sii" {
                continue;
            }
            let text = fs::read_to_string(out.join(relative)).expect("readable");
            for line in text.lines() {
                for value in asset_paths(line) {
                    assert!(
                        index.paths.contains(&value),
                        "{} names the asset {}, which is not installed",
                        relative,
                        value
                    );
                    assert!(
                        !index.is_dlc(&value),
                        "{} names the DLC asset {}",
                        relative,
                        value
                    );
                }
            }
        }

        // The pack is kept when the environment asks for it - that is how the
        // output of this generator is compared with the one of the reference
        // implementation (tools/build_standins.py).
        if std::env::var("TRMP_STANDIN_KEEP").is_err() {
            let _ = fs::remove_dir_all(&out);
        }
    }
}

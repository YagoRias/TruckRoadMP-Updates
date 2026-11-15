//! The SCS archive reader ("HashFS v2").
//!
//! The game data lives in `.scs` archives. The modern archives (the ones of
//! ETS2 and ATS) use the HashFS v2 container:
//!
//! ```text
//! 0x00  char[4]  "SCS#"
//! 0x04  u16      version (2)
//! 0x06  u16      salt (0)
//! 0x08  char[4]  "CITY"  -> CityHash64
//! 0x0C  u32      entry_count
//! 0x10  u32      entry_table_size     (the compressed length of index 1)
//! 0x14  u32      meta_word_count      (the words of index 2)
//! 0x18  u32      meta_table_size      (the compressed length of index 2)
//! 0x1C  u64      entry_table_offset
//! 0x24  u64      meta_table_offset
//! 0x2C  u64      security_offset
//! ```
//!
//! Index 1 is a zlib block of the entries, index 2 a zlib block of the meta
//! data. Both of them live at the END of the archive - the archive itself is
//! up to 10 GB and it must never be read into the memory.
//!
//! The archive does NOT store the paths of its members: every member is
//! keyed with the CityHash64 of its path. A directory member holds the
//! NAMES of its children:
//!
//! ```text
//! u32 child_count | child_count bytes of name lengths | the names together
//! ```
//!
//! A name that starts with "/" is a sub directory. So the full path of a
//! child is the path of its directory plus the name - and to find the entry
//! of a child the reader hashes that path and looks it up in the table.
//!
//! Reading the listings tells us EXACTLY which definitions are installed
//! locally. That is the basis of the "is this part really there?" check (a
//! definition that names a missing asset crashes the game) and of the
//! stand-in catalogue.

use std::collections::{HashMap, HashSet, VecDeque};
use std::fs::{self, File};
use std::io::{self, Read};
use std::path::Path;

use flate2::read::ZlibDecoder;

use crate::cityhash::cityhash64;

/// The size of the header of an archive.
const HEADER_SIZE: usize = 0x34;

/// The size of one entry of the index 1.
const ENTRY_SIZE: usize = 0x10;

/// The compression of a payload: the data is stored as it is.
const COMPRESSION_NONE: u8 = 0x00;

/// The compression of a payload: the data is a zlib block.
const COMPRESSION_ZLIB: u8 = 0x10;

/// The compression of a payload: the data is a GDeflate block (the textures).
const COMPRESSION_GDEFLATE: u8 = 0x30;

/// The names the top of an archive can have.
///
/// The archive does not store the path of its root, so the reader starts with
/// the names the game uses. Some archives are a subtree without a root
/// ("locale.scs" starts with "locale"), some hide a subtree under a root
/// that lists nothing ("core.scs").
const KNOWN_ROOTS: &[&str] = &[
    "",
    "asset",
    "automat",
    "contentbrowser",
    "custom",
    "def",
    "dlc",
    "effect",
    "font",
    "locale",
    "map",
    "material",
    "matrix",
    "model",
    "model2",
    "offline_radio",
    "prefab",
    "prefab2",
    "preview_config",
    "replay",
    "road_template",
    "sound",
    "system",
    "truck",
    "ui",
    "umatlib",
    "unit",
    "vehicle",
    "video",
    "world",
    "sky",
    "autoexec.cfg",
    "autoexec_ds.cfg",
    "manifest.sii",
    "version.txt",
    "mod_workshop_package.sii",
    "mod_description.txt",
    "mod_icon.jpg",
    "locale.sii",
];

/// The files the engine loads from a hard-coded path.
///
/// They are in NO directory listing, so they have to be added by hand.
const KNOWN_FILES: &[&str] = &[
    "def/online_data.sii",
    "def/mod_manager_data.sii",
    "def/online_economy_data.sii",
];

/// Reads at an offset without moving the cursor of the file.
#[cfg(windows)]
fn read_at(file: &File, offset: u64, buf: &mut [u8]) -> io::Result<usize> {
    use std::os::windows::fs::FileExt;
    file.seek_read(buf, offset)
}

/// Reads at an offset without moving the cursor of the file.
#[cfg(unix)]
fn read_at(file: &File, offset: u64, buf: &mut [u8]) -> io::Result<usize> {
    use std::os::unix::fs::FileExt;
    file.read_at(buf, offset)
}

/// Reads at an offset without moving the cursor of the file.
#[cfg(not(any(windows, unix)))]
fn read_at(file: &File, offset: u64, buf: &mut [u8]) -> io::Result<usize> {
    use std::io::Seek;
    let mut file = file.try_clone()?;
    file.seek(io::SeekFrom::Start(offset))?;
    file.read(buf)
}

/// Reads exactly `buf.len()` bytes at the offset.
fn read_exact_at(file: &File, offset: u64, buf: &mut [u8]) -> io::Result<()> {
    let mut done = 0usize;
    while done < buf.len() {
        let read = read_at(file, offset + done as u64, &mut buf[done..])?;
        if read == 0 {
            return Err(io::Error::new(
                io::ErrorKind::UnexpectedEof,
                "the archive ends in the middle of a block",
            ));
        }
        done += read;
    }
    Ok(())
}

/// Reads a zlib block of the archive and inflates it.
fn inflate_at(file: &File, offset: u64, size: usize) -> Option<Vec<u8>> {
    let mut raw = vec![0u8; size];
    read_exact_at(file, offset, &mut raw).ok()?;
    let mut out = Vec::new();
    ZlibDecoder::new(&raw[..]).read_to_end(&mut out).ok()?;
    Some(out)
}

/// A directory of an archive.
#[derive(Debug, Default)]
#[allow(dead_code)]
pub struct Dir {
    /// The files of the directory (without the sub directories).
    pub files: Vec<String>,
    /// The sub directories: (name, listing).
    pub subdirs: Vec<(String, Dir)>,
}

impl Dir {
    /// Collects every path of the tree (the paths are relative to the root).
    #[allow(dead_code)]
    pub fn collect_paths(&self, prefix: &str, out: &mut Vec<String>) {
        for name in &self.files {
            if prefix.is_empty() {
                out.push(name.clone());
            } else {
                out.push(format!("{}/{}", prefix, name));
            }
        }
        for (name, child) in &self.subdirs {
            let child_prefix = if prefix.is_empty() {
                name.clone()
            } else {
                format!("{}/{}", prefix, name)
            };
            child.collect_paths(&child_prefix, out);
        }
    }
}

/// One entry of the index 1: where the member is and what it is.
#[derive(Debug, Clone, Copy)]
struct Entry {
    /// The word of the index 2 where the parts of the member begin.
    meta_index: u32,
    /// The number of the parts of the member.
    part_count: u16,
    /// The flags of the member (bit 0: it is a directory, bit 2: preload).
    flags1: u16,
}

impl Entry {
    /// True when the member is a directory.
    fn is_dir(&self) -> bool {
        self.flags1 & 1 != 0
    }
}

/// The place of the payload of a member.
#[derive(Debug, Clone, Copy, Default)]
struct Payload {
    /// The offset of the compressed data in the archive.
    offset: u64,
    /// The length of the compressed data.
    zsize: u32,
    /// The length of the plain data.
    plain: u32,
    /// The compression of the data.
    compression: u8,
}

/// An open archive.
struct Archive {
    /// The file of the archive (the cursor is never used).
    file: File,
    /// The members of the archive: the hash of the path -> the entry.
    entries: HashMap<u64, Entry>,
    /// The inflated index 2 (the meta data of the members).
    meta: Vec<u8>,
    /// The name of the archive without its extension ("base_vehicle").
    stem: Option<String>,
}

impl Archive {
    /// Opens an archive and reads its two index tables.
    ///
    /// Only the head and the two index tables are read - the archive itself
    /// is up to 10 GB and it must never be read into the memory.
    fn open(path: &Path) -> Option<Archive> {
        let file = File::open(path).ok()?;

        let mut header = [0u8; HEADER_SIZE];
        read_exact_at(&file, 0, &mut header).ok()?;
        if &header[0..4] != b"SCS#" {
            return None;
        }
        let version = u16::from_le_bytes([header[4], header[5]]);
        if version != 2 {
            return None;
        }
        if &header[8..12] != b"CITY" {
            return None;
        }

        let entry_count = u32::from_le_bytes(header[0x0C..0x10].try_into().ok()?);
        let entry_table_size = u32::from_le_bytes(header[0x10..0x14].try_into().ok()?);
        let meta_word_count = u32::from_le_bytes(header[0x14..0x18].try_into().ok()?);
        let meta_table_size = u32::from_le_bytes(header[0x18..0x1C].try_into().ok()?);
        let entry_table_offset = u64::from_le_bytes(header[0x1C..0x24].try_into().ok()?);
        let meta_table_offset = u64::from_le_bytes(header[0x24..0x2C].try_into().ok()?);

        let index = inflate_at(&file, entry_table_offset, entry_table_size as usize)?;
        let meta = inflate_at(&file, meta_table_offset, meta_table_size as usize)?;
        if index.len() != entry_count as usize * ENTRY_SIZE {
            return None;
        }
        if meta.len() != meta_word_count as usize * 4 {
            return None;
        }

        let mut entries = HashMap::with_capacity(entry_count as usize);
        for slot in 0..entry_count as usize {
            let at = slot * ENTRY_SIZE;
            let hash = u64::from_le_bytes(index[at..at + 8].try_into().ok()?);
            let meta_index = u32::from_le_bytes(index[at + 8..at + 12].try_into().ok()?);
            let part_count = u16::from_le_bytes(index[at + 12..at + 14].try_into().ok()?);
            let flags1 = u16::from_le_bytes(index[at + 14..at + 16].try_into().ok()?);
            entries.insert(
                hash,
                Entry {
                    meta_index,
                    part_count,
                    flags1,
                },
            );
        }

        let stem = path.file_stem().map(|s| s.to_string_lossy().to_lowercase());

        Some(Archive {
            file,
            entries,
            meta,
            stem,
        })
    }

    /// The payload of a member (the hash of its path).
    fn payload(&self, hash: u64) -> Option<Payload> {
        let entry = self.entries.get(&hash)?;
        let mut payload: Option<Payload> = None;
        for part in 0..entry.part_count as usize {
            let at = (entry.meta_index as usize + part) * 4;
            if at + 4 > self.meta.len() {
                break;
            }
            let off_low = u16::from_le_bytes([self.meta[at], self.meta[at + 1]]) as u32;
            let off_high = self.meta[at + 2] as u32;
            let kind = self.meta[at + 3];
            if kind & 0x80 == 0 {
                // Not the data part (an image, an object or a sampler).
                continue;
            }
            let start = (off_low | (off_high << 16)) as usize * 4;
            if start + 16 > self.meta.len() {
                continue;
            }
            let header = &self.meta[start..start + 16];
            let zsize =
                u16::from_le_bytes([header[0], header[1]]) as u32 | ((header[2] as u32) << 16);
            let compression = header[3] & 0xF0;
            let plain =
                u16::from_le_bytes([header[4], header[5]]) as u32 | ((header[6] as u32) << 16);
            let block = u32::from_le_bytes([header[12], header[13], header[14], header[15]]);
            payload = Some(Payload {
                offset: block as u64 * 0x10,
                zsize,
                plain,
                compression,
            });
        }
        payload
    }

    /// Reads and decompresses a payload.
    fn read_payload(&self, payload: &Payload) -> Option<Vec<u8>> {
        if payload.zsize == 0 {
            return Some(Vec::new());
        }
        let mut raw = vec![0u8; payload.zsize as usize];
        read_exact_at(&self.file, payload.offset, &mut raw).ok()?;
        match payload.compression {
            COMPRESSION_NONE => Some(raw),
            COMPRESSION_ZLIB => {
                let mut out = Vec::with_capacity(payload.plain as usize);
                ZlibDecoder::new(&raw[..]).read_to_end(&mut out).ok()?;
                Some(out)
            }
            // The GDeflate of the textures needs a special decoder - the
            // definitions (the .sii files) are always zlib.
            COMPRESSION_GDEFLATE => None,
            _ => None,
        }
    }

    /// The content of a member (the path is relative to the root).
    fn read_member(&self, path: &str) -> Option<Vec<u8>> {
        let hash = cityhash64(path.as_bytes());
        let payload = self.payload(hash)?;
        self.read_payload(&payload)
    }

    /// The candidate names of the top of the archive.
    fn roots(&self) -> Vec<String> {
        let mut roots: Vec<String> = KNOWN_ROOTS.iter().map(|r| r.to_string()).collect();
        let Some(stem) = self.stem.as_deref() else {
            return roots;
        };
        if !stem.is_empty() && !roots.iter().any(|r| r == stem) {
            roots.push(stem.to_string());
        }
        // "base_vehicle.scs" -> "vehicle"
        if let Some((_, tail)) = stem.rsplit_once('_') {
            if !tail.is_empty() && !roots.iter().any(|r| r == tail) {
                roots.push(tail.to_string());
            }
        }
        roots
    }

    /// The full path of every file of the archive.
    ///
    /// The tree is rebuilt by walking the directory listings: the archive
    /// stores the names of the children, the reader adds the path of the
    /// parent and looks the child up with the hash of that path.
    fn list(&self) -> Vec<String> {
        let mut files: Vec<String> = Vec::new();
        let mut listed: HashSet<u64> = HashSet::new();
        let mut seen: HashSet<u64> = HashSet::new();
        let mut queue: VecDeque<String> = VecDeque::new();

        for root in self.roots() {
            let hash = cityhash64(root.as_bytes());
            if !seen.insert(hash) {
                continue;
            }
            match self.entries.get(&hash) {
                Some(entry) if entry.is_dir() => queue.push_back(root),
                _ => {}
            }
        }

        while let Some(dir) = queue.pop_front() {
            let Some(data) = self.read_member(&dir) else {
                continue;
            };
            let Some((subdirs, names)) = parse_listing(&data) else {
                continue;
            };
            let prefix = if dir.is_empty() {
                String::new()
            } else {
                format!("{}/", dir)
            };
            for sub in subdirs {
                let path = format!("{}{}", prefix, sub);
                let hash = cityhash64(path.as_bytes());
                if !seen.insert(hash) {
                    continue;
                }
                match self.entries.get(&hash) {
                    Some(entry) if entry.is_dir() => queue.push_back(path),
                    _ => {}
                }
            }
            for name in names {
                let path = format!("{}{}", prefix, name);
                listed.insert(cityhash64(path.as_bytes()));
                files.push(path);
            }
        }

        // The engine loads these files from a hard-coded path - they are in
        // no listing, so they have to be added by hand.
        for known in KNOWN_FILES {
            let hash = cityhash64(known.as_bytes());
            if self.entries.contains_key(&hash) && !listed.contains(&hash) {
                files.push(known.to_string());
            }
        }

        files
    }
}

/// Parses the listing of a directory.
///
/// Returns the sub directories and the files of the directory.
fn parse_listing(data: &[u8]) -> Option<(Vec<String>, Vec<String>)> {
    if data.len() < 4 {
        return None;
    }
    let count = u32::from_le_bytes([data[0], data[1], data[2], data[3]]) as usize;
    if count > 200_000 || 4 + count > data.len() {
        return None;
    }
    let sizes = &data[4..4 + count];
    let mut at = 4 + count;
    let mut subdirs = Vec::new();
    let mut files = Vec::new();
    for size in sizes {
        let end = at + *size as usize;
        if end > data.len() {
            return None;
        }
        let name = String::from_utf8_lossy(&data[at..end]).into_owned();
        at = end;
        match name.strip_prefix('/') {
            Some(sub) => subdirs.push(sub.to_string()),
            None => files.push(name),
        }
    }
    Some((subdirs, files))
}

/// Every path of an archive (relative to the archive root).
///
/// The paths are the FULL paths of the members - the parent chain is
/// rebuilt from the directory listings, so "def/vehicle/trailer_owned/scs.box/
/// body/curtain_78.sii" comes out as one path.
pub fn read_archive_paths(path: &Path) -> Vec<String> {
    let Some(archive) = Archive::open(path) else {
        return Vec::new();
    };
    archive.list()
}

/// The directory tree of an archive.
///
/// Returns `None` when the archive cannot be read - the caller then simply
/// does not know the exact content (the game keeps working, the mod falls
/// back to its heuristics).
#[allow(dead_code)]
pub fn read_archive_tree(path: &Path) -> Option<Dir> {
    let paths = read_archive_paths(path);
    if paths.is_empty() {
        return None;
    }
    let mut tree = Dir::default();
    for path in &paths {
        let parts: Vec<&str> = path.split('/').collect();
        insert_path(&mut tree, &parts);
    }
    Some(tree)
}

/// Puts a full path into the tree.
#[allow(dead_code)]
fn insert_path(dir: &mut Dir, parts: &[&str]) {
    let Some((name, rest)) = parts.split_first() else {
        return;
    };
    if rest.is_empty() {
        dir.files.push(name.to_string());
        return;
    }
    let index = match dir.subdirs.iter().position(|(n, _)| n == name) {
        Some(index) => index,
        None => {
            dir.subdirs.push((name.to_string(), Dir::default()));
            dir.subdirs.len() - 1
        }
    };
    insert_path(&mut dir.subdirs[index].1, rest);
}

/// The content of one member of an archive.
///
/// The member is addressed by its full path inside the archive ("def/vehicle/
/// trailer_owned/scs.box/chassis/ch_1.sii") - a leading slash is accepted.
/// This is what makes it possible to copy a definition out of an archive.
#[allow(dead_code)]
pub fn read_archive_file(path: &Path, member: &str) -> Option<Vec<u8>> {
    let archive = Archive::open(path)?;
    let member = member.trim_start_matches('/');
    if member.is_empty() {
        return None;
    }
    let hash = cityhash64(member.as_bytes());
    let entry = archive.entries.get(&hash)?;
    if entry.is_dir() {
        // A directory is not a file.
        return None;
    }
    let payload = archive.payload(hash)?;
    archive.read_payload(&payload)
}

/// The definitions that are installed locally.
///
/// Every `.scs` archive of the game folder is read. The result is the set of
/// the paths the game can actually load - a definition that is not in this set
/// must never be handed to the engine.
pub fn build_local_index(game_root: &Path) -> HashSet<String> {
    let mut index = HashSet::new();
    let Ok(entries) = fs::read_dir(game_root) else {
        return index;
    };
    for entry in entries.flatten() {
        let name = entry.file_name().to_string_lossy().to_lowercase();
        if !name.ends_with(".scs") {
            continue;
        }
        for path in read_archive_paths(&entry.path()) {
            // The paths of the archive are relative to its root ("def/vehicle/..."),
            // the game addresses them with a leading slash ("/def/vehicle/...").
            index.insert(path.clone());
            index.insert(format!("/{}", path));
        }
    }
    index
}

/// The DLC families the player owns.
///
/// A DLC is an archive of the game folder ("dlc_krone.scs"), and the family
/// is the name behind the prefix - the same name that appears in the
/// definition paths ("/def/vehicle/trailer/curtain_sider/krone/...").
pub fn owned_dlc_families(game_root: &Path) -> HashSet<String> {
    let mut families = HashSet::new();
    let Ok(entries) = fs::read_dir(game_root) else {
        return families;
    };
    for entry in entries.flatten() {
        let name = entry.file_name().to_string_lossy().to_lowercase();
        if !name.starts_with("dlc_") {
            continue;
        }
        let stem = name.trim_start_matches("dlc_");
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_the_listing_of_a_directory() {
        // u32 count | count bytes of lengths | the names
        let mut raw: Vec<u8> = Vec::new();
        raw.extend_from_slice(&2u32.to_le_bytes());
        raw.push(5);
        raw.push(4);
        raw.extend_from_slice(b"alpha");
        raw.extend_from_slice(b"beta");
        let (subdirs, files) = parse_listing(&raw).expect("the listing is parsed");
        assert!(subdirs.is_empty());
        assert_eq!(files, vec!["alpha".to_string(), "beta".to_string()]);
    }

    #[test]
    fn test_a_sub_directory_is_marked_with_a_slash() {
        let mut raw: Vec<u8> = Vec::new();
        raw.extend_from_slice(&2u32.to_le_bytes());
        raw.push(5);
        raw.push(5);
        raw.extend_from_slice(b"/sub_");
        raw.extend_from_slice(b"x.txt");
        let (subdirs, files) = parse_listing(&raw).expect("the listing is parsed");
        assert_eq!(subdirs, vec!["sub_".to_string()]);
        assert_eq!(files, vec!["x.txt".to_string()]);
    }

    #[test]
    fn test_a_broken_listing_is_refused() {
        assert!(parse_listing(&[0, 0, 0]).is_none());
        assert!(parse_listing(&[9, 0, 0, 0]).is_none());
    }

    #[test]
    fn test_the_dlc_families_are_read_from_the_game_folder() {
        let dir = std::env::temp_dir().join("trmp_scs_test");
        let _ = fs::create_dir_all(&dir);
        for name in ["dlc_krone.scs", "dlc_wielton.scs", "base.scs"] {
            fs::write(dir.join(name), b"x").unwrap();
        }
        let owned = owned_dlc_families(&dir);
        assert!(owned.contains("krone"));
        assert!(owned.contains("wielton"));
        assert!(!owned.contains("base"));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn test_an_archive_that_is_not_there() {
        let paths = read_archive_paths(Path::new("Z:\\does_not_exist.scs"));
        assert!(paths.is_empty());
        assert!(read_archive_file(Path::new("Z:\\does_not_exist.scs"), "def/x.sii").is_none());
    }

    /// The real game archives - the reader has to understand them, otherwise
    /// the asset index is empty and the crash guard falls back to guessing.
    #[test]
    fn test_the_real_game_archives() {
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
        println!("  oyun klasoru: {}", root);

        // The definitions: the full paths have to come out with their parents.
        let def = Path::new(root).join("def.scs");
        if def.is_file() {
            let paths = read_archive_paths(&def);
            println!("  def.scs: {} yol", paths.len());
            assert!(paths.len() > 1000, "def.scs has only {} paths", paths.len());
            assert!(
                paths
                    .iter()
                    .any(|p| p == "def/vehicle/trailer_defs/scs.box.bdouble_2_2.curtain.sii"),
                "the trailer definition is not in the listing"
            );

            // The content of a definition has to be readable.
            let bytes =
                read_archive_file(&def, "def/vehicle/trailer_owned/scs.box/chassis/ch_1.sii")
                    .expect("the definition is not readable");
            let text = String::from_utf8_lossy(&bytes);
            assert!(
                text.contains("model: \"/vehicle/trailer_owned/scs_box/chassis/ch_1.pmd\""),
                "the definition does not name its model"
            );
        }

        // The models of the vehicles.
        let base_vehicle = Path::new(root).join("base_vehicle.scs");
        if base_vehicle.is_file() {
            let start = std::time::Instant::now();
            let paths = read_archive_paths(&base_vehicle);
            let elapsed = start.elapsed();
            println!(
                "  base_vehicle.scs: {} yol ({} ms)",
                paths.len(),
                elapsed.as_millis()
            );
            assert!(
                paths.len() > 10_000,
                "base_vehicle.scs has only {} paths",
                paths.len()
            );
            assert!(
                paths
                    .iter()
                    .any(|p| p == "vehicle/trailer_owned/scs_box/chassis/ch_1.pmd"),
                "the chassis model is not in the listing"
            );
        }
    }
}

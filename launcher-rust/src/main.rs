// TruckRoadMP - Native Rust Ultra-Secure Auth & Steam Verification Engine
// Compiles to bin/truckroad-auth.exe
// Enforces native Steam verification, HWID hardware binding, anti-crack inspection, and HMAC-SHA256 session ticketing.

use std::fs;
use std::path::{Path, PathBuf};
use truckroad_shared::crypto;

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 2 {
        print_usage();
        std::process::exit(1);
    }

    match args[1].as_str() {
        "verify-steam" => handle_verify_steam(&args[2..]),
        "create-ticket" => handle_create_ticket(&args[2..]),
        "verify-ticket" => handle_verify_ticket(&args[2..]),
        "check-game" => handle_check_game(&args[2..]),
        "hwid" => handle_hwid(),
        "version" => {
            println!("TruckRoadMP Rust Security Core v0.3.11");
        }
        _ => {
            eprintln!("Unknown command: {}", args[1]);
            print_usage();
            std::process::exit(1);
        }
    }
}

fn print_usage() {
    eprintln!("Usage: truckroad-auth <command> [options]");
    eprintln!("Commands:");
    eprintln!("  verify-steam [--game-path <path>]");
    eprintln!("  create-ticket --steam-id <id> --username <name>");
    eprintln!("  verify-ticket --ticket <ticket> --steam-id <id> --username <name>");
    eprintln!("  check-game --game-path <path>");
    eprintln!("  hwid");
}

// -----------------------------------------------------------------------------
// 1. Steam Verification & Anti-Crack Engine
// -----------------------------------------------------------------------------
fn handle_verify_steam(args: &[String]) {
    let mut custom_game_path = None;
    let mut i = 0;
    while i < args.len() {
        if args[i] == "--game-path" && i + 1 < args.len() {
            custom_game_path = Some(args[i + 1].clone());
            i += 2;
        } else {
            i += 1;
        }
    }

    let hwid = get_machine_hwid();

    // 1. Check Steam Registry ActiveProcess
    let reg_active = query_registry_string(
        "HKCU\\Software\\Valve\\Steam\\ActiveProcess",
        "ActiveUser",
    );
    let steam_path_reg = query_registry_string("HKCU\\Software\\Valve\\Steam", "SteamPath");

    let mut id32: u64 = 0;
    if let Some(active_user_hex) = reg_active {
        // e.g. "0x199fa688" or decimal
        let clean = active_user_hex.trim_start_matches("0x").trim();
        if let Ok(val) = u64::from_str_radix(clean, 16) {
            id32 = val;
        } else if let Ok(val) = clean.parse::<u64>() {
            id32 = val;
        }
    }

    let mut steam_dir: Option<PathBuf> = steam_path_reg.map(|p| PathBuf::from(p.replace('/', "\\")));
    if steam_dir.is_none() {
        for candidate in &[
            "C:\\Program Files (x86)\\Steam",
            "D:\\Steam",
            "E:\\Steam",
            "C:\\Steam",
        ] {
            let p = Path::new(candidate);
            if p.exists() {
                steam_dir = Some(p.to_path_buf());
                break;
            }
        }
    }

    if id32 == 0 {
        // Fallback: check loginusers.vdf for most recent user
        if let Some(ref s_dir) = steam_dir {
            if let Some(most_recent_id64) = find_most_recent_steam_id(s_dir) {
                if most_recent_id64 >= 76561197960265728 {
                    id32 = most_recent_id64 - 76561197960265728;
                }
            }
        }
    }

    if id32 == 0 {
        println!(
            "{{\"detected\":false,\"reason\":\"Steam oturumu acik degil. Lutfen Steam istemcisinde oturum acin.\",\"hwid\":\"{}\"}}",
            hwid
        );
        return;
    }

    let steam_id64 = 76561197960265728u64 + id32;

    // Strict 64-bit Steam ID range validation
    if steam_id64 < 76561197960265728 || steam_id64 > 76561202255233023 {
        println!(
            "{{\"detected\":false,\"reason\":\"Gecersiz SteamID64 araligi tespit edildi.\",\"hwid\":\"{}\"}}",
            hwid
        );
        return;
    }

    let mut persona_name = format!("Steam_{}", id32 % 10000);
    let mut account_name = String::new();

    // Read loginusers.vdf for user info
    if let Some(ref s_dir) = steam_dir {
        let vdf_path = s_dir.join("config").join("loginusers.vdf");
        if vdf_path.exists() {
            if let Ok(content) = fs::read_to_string(&vdf_path) {
                if let Some((p, a)) = parse_loginusers_vdf(&content, steam_id64) {
                    persona_name = p;
                    account_name = a;
                }
            }
        }
    }

    // Check ETS2 (AppID 227300) ownership & libraries
    let mut ets2_owned = false;
    let mut ets2_installed = false;
    let mut ets2_playtime_minutes: u64 = 0;
    let mut ets2_game_dir: Option<PathBuf> = None;

    // Check registry AppID 227300
    if let Some(reg_installed) = query_registry_string("HKCU\\Software\\Valve\\Steam\\Apps\\227300", "Installed") {
        if reg_installed.contains("0x1") || reg_installed == "1" {
            ets2_owned = true;
            ets2_installed = true;
        }
    }

    // Check all Steam library folders
    if let Some(ref s_dir) = steam_dir {
        let libraries = get_all_steam_libraries(s_dir);
        for lib in &libraries {
            let acf = lib.join("steamapps").join("appmanifest_227300.acf");
            if acf.exists() {
                ets2_owned = true;
                ets2_installed = true;
                let game_candidate = lib.join("steamapps").join("common").join("Euro Truck Simulator 2");
                if game_candidate.exists() {
                    ets2_game_dir = Some(game_candidate);
                }
            }
        }

        // Playtime parsing
        let user_lcfg = s_dir
            .join("userdata")
            .join(id32.to_string())
            .join("config")
            .join("localconfig.vdf");
        ets2_playtime_minutes = check_playtime_in_vdf(&user_lcfg);

        // Fallback: search all userdata folders
        if ets2_playtime_minutes == 0 {
            let ud = s_dir.join("userdata");
            if let Ok(entries) = fs::read_dir(ud) {
                for entry in entries.flatten() {
                    let lcfg = entry.path().join("config").join("localconfig.vdf");
                    let pt = check_playtime_in_vdf(&lcfg);
                    if pt > ets2_playtime_minutes {
                        ets2_playtime_minutes = pt;
                    }
                }
            }
        }
    }

    if let Some(ref cg) = custom_game_path {
        let p = PathBuf::from(cg);
        if p.exists() {
            ets2_game_dir = Some(p);
            ets2_installed = true;
        }
    }

    // Anti-Crack & Emulator Detection Check
    let mut is_genuine = true;
    let mut crack_reason = String::new();
    if let Some(ref g_dir) = ets2_game_dir {
        let crack_check = scan_for_cracks(g_dir);
        if !crack_check.0 {
            is_genuine = false;
            crack_reason = crack_check.1;
        }
    }

    let ets2_playtime_hours = ((ets2_playtime_minutes as f64 / 60.0) * 10.0).round() / 10.0;
    let has_min_playtime = ets2_playtime_minutes >= 120; // 2 hours minimum

    println!(
        "{{\"detected\":true,\"steam_id\":\"{}\",\"persona_name\":\"{}\",\"account_name\":\"{}\",\"ets2_owned\":{},\"ets2_installed\":{},\"ets2_playtime_minutes\":{},\"ets2_playtime_hours\":{},\"has_min_playtime\":{},\"is_genuine\":{},\"crack_reason\":\"{}\",\"hwid\":\"{}\",\"steam_dir\":\"{}\"}}",
        steam_id64,
        escape_json(&persona_name),
        escape_json(&account_name),
        ets2_owned,
        ets2_installed,
        ets2_playtime_minutes,
        ets2_playtime_hours,
        has_min_playtime,
        is_genuine,
        escape_json(&crack_reason),
        hwid,
        escape_json(&steam_dir.map(|p| p.to_string_lossy().to_string()).unwrap_or_default())
    );
}

// -----------------------------------------------------------------------------
// 2. Cryptographic Session Ticket Creation & Verification
// -----------------------------------------------------------------------------
fn handle_create_ticket(args: &[String]) {
    let mut steam_id = 0u64;
    let mut username = String::new();

    let mut i = 0;
    while i < args.len() {
        if args[i] == "--steam-id" && i + 1 < args.len() {
            steam_id = args[i + 1].parse().unwrap_or(0);
            i += 2;
        } else if args[i] == "--username" && i + 1 < args.len() {
            username = args[i + 1].clone();
            i += 2;
        } else {
            i += 1;
        }
    }

    if steam_id == 0 || username.trim().is_empty() {
        println!("{{\"success\":false,\"error\":\"Missing --steam-id or --username\"}}");
        return;
    }

    // GÜVENLİK: Bu araç artık ticket ÜRETEZ. Ticket'ı sunucu imzalar ve
    // imzalama anahtarı sunucuda kalır. Eski davranış (istemci tarafında
    // global HMAC anahtarıyla imzalama) kaldırıldı: o anahtar binary'den
    // çıkarılabiliyordu ve herkes kurucu hesabı dahil herhangi bir
    // SteamID için geçerli ticket üretebiliyordu.
    //
    // `truckroad-auth.exe` launcher'dan AYRI bir binary'dir ve launcher'ın
    // DPAPI korumalı vault'una erişemez; bu yüzden hesabın kimlik sırrını
    // okuyamaz ve sunucuya geçerli bir istek gönderemez.
    //
    // Bu komut bu yüzden artık yalnızca SUNUCUNUN İMZALADIĞI bir ticket'ı
    // DOĞRULAR (public key ile) - üretmez. Ticket üretimi tamamen
    // launcher'ın görevidir (bkz. launcher-rust/src/game.rs).
    let key_path = std::env::var("TRMP_SERVER_PUBLIC_KEY_FILE")
        .unwrap_or_else(|_| "trump_server.pub".to_string());
    let verifying = match std::fs::read_to_string(&key_path) {
        Ok(content) => crypto::parse_verifying_key_hex(&content),
        Err(_) => None,
    };
    let verifying = match verifying {
        Some(v) => v,
        None => {
            println!("{{\"success\":false,\"error\":\"PUBLIC_KEY_UNAVAILABLE\"}}");
            return;
        }
    };

    // Ticket, istekten okunur (istemci bunu launcher'dan alır).
    let mut ticket = String::new();
    let mut i = 0;
    while i < args.len() {
        if args[i] == "--ticket" && i + 1 < args.len() {
            ticket = args[i + 1].clone();
            i += 2;
        } else {
            i += 1;
        }
    }

    match crypto::verify_ticket(&verifying, &ticket, steam_id, &username, 600) {
        Ok(()) => {
            println!(
                "{{\"success\":true,\"valid\":true,\"steam_id\":\"{}\",\"username\":\"{}\"}}",
                steam_id,
                escape_json(&username)
            );
        }
        Err(reason) => {
            println!("{{\"success\":false,\"valid\":false,\"reason\":\"{}\"}}", reason);
        }
    }
}

fn handle_verify_ticket(args: &[String]) {
    let mut ticket = String::new();
    let mut steam_id = 0u64;
    let mut username = String::new();

    let mut i = 0;
    while i < args.len() {
        if args[i] == "--ticket" && i + 1 < args.len() {
            ticket = args[i + 1].clone();
            i += 2;
        } else if args[i] == "--steam-id" && i + 1 < args.len() {
            steam_id = args[i + 1].parse().unwrap_or(0);
            i += 2;
        } else if args[i] == "--username" && i + 1 < args.len() {
            username = args[i + 1].clone();
            i += 2;
        } else {
            i += 1;
        }
    }

    // Doğrulama sunucunun PUBLIC anahtarıyla yapılır. Özel anahtar sunucuda
    // kalır; bu araç onu göremez ve ticket üretemez.
    let key_path = std::env::var("TRMP_SERVER_PUBLIC_KEY_FILE")
        .unwrap_or_else(|_| "trump_server.pub".to_string());
    let verifying = match std::fs::read_to_string(&key_path) {
        Ok(content) => crypto::parse_verifying_key_hex(&content),
        Err(_) => None,
    };
    let verifying = match verifying {
        Some(v) => v,
        None => {
            println!("{{\"valid\":false,\"reason\":\"PUBLIC_KEY_UNAVAILABLE\"}}");
            return;
        }
    };
    match crypto::verify_ticket(&verifying, &ticket, steam_id, &username, 600) {
        Ok(()) => {
            println!("{{\"valid\":true,\"steam_id\":\"{}\",\"username\":\"{}\"}}", steam_id, escape_json(&username));
        }
        Err(reason) => {
            println!("{{\"valid\":false,\"reason\":\"{}\"}}", reason);
        }
    }
}

fn handle_check_game(args: &[String]) {
    let mut game_path = String::new();
    let mut i = 0;
    while i < args.len() {
        if args[i] == "--game-path" && i + 1 < args.len() {
            game_path = args[i + 1].clone();
            i += 2;
        } else {
            i += 1;
        }
    }

    let p = Path::new(&game_path);
    if !p.exists() {
        println!("{{\"valid\":false,\"reason\":\"Game directory does not exist\"}}");
        return;
    }

    let (genuine, reason) = scan_for_cracks(p);
    println!("{{\"is_genuine\":{},\"reason\":\"{}\"}}", genuine, escape_json(&reason));
}

fn handle_hwid() {
    let hwid = get_machine_hwid();
    println!("{{\"hwid\":\"{}\"}}", hwid);
}

// -----------------------------------------------------------------------------
// Helper Routines (Registry, Anti-Crack, VDF, HWID)
// -----------------------------------------------------------------------------
#[cfg(windows)]
fn query_registry_string(key_path: &str, value_name: &str) -> Option<String> {
    use std::ffi::c_void;

    type HKEY = *mut c_void;
    const HKEY_CURRENT_USER: HKEY = 0x80000001u32 as isize as HKEY;
    const HKEY_LOCAL_MACHINE: HKEY = 0x80000002u32 as isize as HKEY;
    const KEY_READ: u32 = 0x20019;

    #[link(name = "advapi32")]
    extern "system" {
        fn RegOpenKeyExW(
            hKey: HKEY,
            lpSubKey: *const u16,
            ulOptions: u32,
            samDesired: u32,
            phkResult: *mut HKEY,
        ) -> i32;
        fn RegQueryValueExW(
            hKey: HKEY,
            lpValueName: *const u16,
            lpReserved: *mut u32,
            lpType: *mut u32,
            lpData: *mut u8,
            lpcbData: *mut u32,
        ) -> i32;
        fn RegCloseKey(hKey: HKEY) -> i32;
    }

    let (root_hkey, subkey_str) = if key_path.starts_with("HKCU\\") {
        (HKEY_CURRENT_USER, &key_path[5..])
    } else if key_path.starts_with("HKEY_CURRENT_USER\\") {
        (HKEY_CURRENT_USER, &key_path[18..])
    } else if key_path.starts_with("HKLM\\") {
        (HKEY_LOCAL_MACHINE, &key_path[5..])
    } else if key_path.starts_with("HKEY_LOCAL_MACHINE\\") {
        (HKEY_LOCAL_MACHINE, &key_path[19..])
    } else {
        return None;
    };

    let subkey_utf16: Vec<u16> = subkey_str.encode_utf16().chain(std::iter::once(0)).collect();
    let value_utf16: Vec<u16> = value_name.encode_utf16().chain(std::iter::once(0)).collect();

    let mut hsub: HKEY = std::ptr::null_mut();
    let res = unsafe { RegOpenKeyExW(root_hkey, subkey_utf16.as_ptr(), 0, KEY_READ, &mut hsub) };
    if res != 0 || hsub.is_null() {
        return None;
    }

    let mut val_type: u32 = 0;
    let mut data_len: u32 = 0;

    let res = unsafe {
        RegQueryValueExW(
            hsub,
            value_utf16.as_ptr(),
            std::ptr::null_mut(),
            &mut val_type,
            std::ptr::null_mut(),
            &mut data_len,
        )
    };
    if res != 0 || data_len == 0 {
        unsafe { RegCloseKey(hsub); }
        return None;
    }

    let mut buf = vec![0u8; data_len as usize + 2];
    let res = unsafe {
        RegQueryValueExW(
            hsub,
            value_utf16.as_ptr(),
            std::ptr::null_mut(),
            &mut val_type,
            buf.as_mut_ptr(),
            &mut data_len,
        )
    };

    unsafe { RegCloseKey(hsub); }

    if res != 0 {
        return None;
    }

    const REG_SZ: u32 = 1;
    const REG_EXPAND_SZ: u32 = 2;
    const REG_DWORD: u32 = 4;
    const REG_QWORD: u32 = 11;

    match val_type {
        REG_SZ | REG_EXPAND_SZ => {
            let u16_slice = unsafe {
                std::slice::from_raw_parts(buf.as_ptr() as *const u16, (data_len / 2) as usize)
            };
            let mut s = String::from_utf16_lossy(u16_slice);
            if let Some(pos) = s.find('\0') {
                s.truncate(pos);
            }
            Some(s)
        }
        REG_DWORD => {
            if data_len >= 4 {
                let val = u32::from_le_bytes([buf[0], buf[1], buf[2], buf[3]]);
                Some(format!("{:#x}", val))
            } else {
                None
            }
        }
        REG_QWORD => {
            if data_len >= 8 {
                let val = u64::from_le_bytes([
                    buf[0], buf[1], buf[2], buf[3],
                    buf[4], buf[5], buf[6], buf[7],
                ]);
                Some(format!("{:#x}", val))
            } else {
                None
            }
        }
        _ => None,
    }
}

#[cfg(not(windows))]
fn query_registry_string(_key_path: &str, _value_name: &str) -> Option<String> {
    None
}

#[cfg(windows)]
fn get_volume_serial() -> u32 {
    #[link(name = "kernel32")]
    extern "system" {
        fn GetVolumeInformationW(
            lpRootPathName: *const u16,
            lpVolumeNameBuffer: *mut u16,
            nVolumeNameSize: u32,
            lpVolumeSerialNumber: *mut u32,
            lpMaximumComponentLength: *mut u32,
            lpFileSystemFlags: *mut u32,
            lpFileSystemNameBuffer: *mut u16,
            nFileSystemNameSize: u32,
        ) -> i32;
    }

    let root: Vec<u16> = "C:\\\0".encode_utf16().collect();
    let mut serial: u32 = 0;
    unsafe {
        if GetVolumeInformationW(
            root.as_ptr(),
            std::ptr::null_mut(),
            0,
            &mut serial,
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            0,
        ) != 0
        {
            serial
        } else {
            0
        }
    }
}

#[cfg(not(windows))]
fn get_volume_serial() -> u32 {
    0
}

fn get_machine_hwid() -> String {
    let machine_guid = query_registry_string("HKLM\\SOFTWARE\\Microsoft\\Cryptography", "MachineGuid")
        .unwrap_or_else(|| "DEFAULT_GUID".to_string());
    let comp_name = std::env::var("COMPUTERNAME").unwrap_or_else(|_| "DESKTOP".to_string());
    let user_name = std::env::var("USERNAME").unwrap_or_else(|_| "USER".to_string());
    let cpu_name = query_registry_string(
        "HKLM\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
        "ProcessorNameString",
    ).or_else(|| std::env::var("PROCESSOR_IDENTIFIER").ok())
    .unwrap_or_else(|| "GENERIC_CPU".to_string());
    let vol_serial = get_volume_serial();

    let raw = format!("{}:{}:{:08X}:{}:{}", machine_guid, comp_name, vol_serial, cpu_name.trim(), user_name);
    let hash = crypto::sha256(raw.as_bytes());
    format!("TRMP-HWID-{}", &crypto::hex_encode(&hash)[..24].to_uppercase())
}

fn scan_for_cracks(game_root: &Path) -> (bool, String) {
    let win64_dir = if game_root.ends_with("win_x64") {
        game_root.to_path_buf()
    } else if game_root.join("bin").join("win_x64").exists() {
        game_root.join("bin").join("win_x64")
    } else {
        game_root.to_path_buf()
    };

    let forbidden_files = [
        ("steam_api64.cdx", "Codex crack emulator"),
        ("steam_api64.ini", "Cracked Steam API configuration file"),
        ("CreamAPI.ini", "CreamAPI DLC unlocker/cracker"),
        ("cream_api.ini", "CreamAPI DLC unlocker/cracker"),
        ("goldberg_steam_interfaces.txt", "Goldberg Steam emulator"),
        ("steam_interfaces.txt", "Steam interface crack hook"),
        ("SmartSteamEmu.ini", "SmartSteamEmu emulator"),
        ("skidrow.ini", "Skidrow crack file"),
        ("steam_appid.txt.bak", "Steam crack backup"),
        ("steam_api64_o.dll", "Cracked Steam API original backup"),
        ("steam_api64.orig", "Cracked Steam API backup file"),
        ("steam_api64.bak", "Cracked Steam API backup file"),
        ("local_save.txt", "Goldberg emulator save marker"),
        ("steam_settings", "Emulator configuration directory"),
    ];

    for (file_name, desc) in forbidden_files {
        let check_path = win64_dir.join(file_name);
        if check_path.exists() {
            return (false, format!("Yasakli dosya tespit edildi: {} ({})", file_name, desc));
        }
    }

    // Verify presence of eurotrucks2.exe or amtrucks.exe
    let exe = win64_dir.join("eurotrucks2.exe");
    let is_ets2 = exe.exists();
    let is_ats = win64_dir.join("amtrucks.exe").exists();
    if !is_ets2 && !is_ats {
        // If searching from parent
        let exe_sub = win64_dir.join("bin").join("win_x64").join("eurotrucks2.exe");
        if !exe_sub.exists() && !win64_dir.join("bin").join("win_x64").join("amtrucks.exe").exists() {
            return (false, "eurotrucks2.exe veya amtrucks.exe bulunamadi!".to_string());
        }
    }

    // Verify genuine steam_api64.dll exists
    let steam_api_dll = win64_dir.join("steam_api64.dll");
    let steam_api_sub = win64_dir.join("bin").join("win_x64").join("steam_api64.dll");
    if !steam_api_dll.exists() && !steam_api_sub.exists() {
        return (false, "Orijinal steam_api64.dll bulunamadi! Oyunun Steam uzerinden dogrulanmasi gerekir.".to_string());
    }

    (true, String::new())
}

fn get_all_steam_libraries(steam_dir: &Path) -> Vec<PathBuf> {
    let mut list = Vec::new();
    list.push(steam_dir.to_path_buf());

    let lf_path = steam_dir.join("steamapps").join("libraryfolders.vdf");
    if lf_path.exists() {
        if let Ok(content) = fs::read_to_string(&lf_path) {
            for line in content.lines() {
                let trimmed = line.trim();
                if trimmed.starts_with("\"path\"") {
                    let parts: Vec<&str> = trimmed.split('"').collect();
                    if parts.len() >= 4 {
                        let candidate = PathBuf::from(parts[3].replace("\\\\", "\\"));
                        if candidate.exists() && !list.contains(&candidate) {
                            list.push(candidate);
                        }
                    }
                }
            }
        }
    }

    for drive in &["C:", "D:", "E:", "F:", "G:"] {
        for sub in &["Steam", "SteamLibrary", "Program Files (x86)\\Steam"] {
            let p = PathBuf::from(format!("{}\\{}", drive, sub));
            if p.exists() && !list.contains(&p) {
                list.push(p);
            }
        }
    }

    list
}

fn check_playtime_in_vdf(vdf_path: &Path) -> u64 {
    if !vdf_path.exists() {
        return 0;
    }
    let content = match fs::read_to_string(vdf_path) {
        Ok(c) => c,
        Err(_) => return 0,
    };

    let mut idx = 0;
    while let Some(pos) = content[idx..].find("\"227300\"") {
        let abs_pos = idx + pos;
        let end_slice = (abs_pos + 600).min(content.len());
        let sub = &content[abs_pos..end_slice];

        if let Some(pt_idx) = sub.to_ascii_lowercase().find("\"playtime\"") {
            let after = &sub[pt_idx + 10..];
            let parts: Vec<&str> = after.split('"').collect();
            if parts.len() >= 2 {
                if let Ok(minutes) = parts[1].trim().parse::<u64>() {
                    return minutes;
                }
            }
        }
        idx = abs_pos + 8;
    }
    0
}

fn parse_loginusers_vdf(content: &str, target_steam_id: u64) -> Option<(String, String)> {
    let sid_str = target_steam_id.to_string();
    let mut in_target_user = false;
    let mut persona = None;
    let mut account = None;

    for line in content.lines() {
        let trimmed = line.trim();
        if trimmed.contains(&sid_str) {
            in_target_user = true;
            continue;
        }

        if in_target_user {
            if trimmed.starts_with('}') {
                break;
            }
            if trimmed.starts_with("\"PersonaName\"") {
                let parts: Vec<&str> = trimmed.split('"').collect();
                if parts.len() >= 4 {
                    persona = Some(parts[3].to_string());
                }
            }
            if trimmed.starts_with("\"AccountName\"") {
                let parts: Vec<&str> = trimmed.split('"').collect();
                if parts.len() >= 4 {
                    account = Some(parts[3].to_string());
                }
            }
        }
    }

    if let (Some(p), Some(a)) = (persona, account) {
        Some((p, a))
    } else {
        None
    }
}

struct VdfUserCandidate {
    steam_id: u64,
    most_recent: bool,
    auto_login: bool,
    timestamp: u64,
}

fn find_most_recent_steam_id(steam_dir: &Path) -> Option<u64> {
    let vdf = steam_dir.join("config").join("loginusers.vdf");
    if !vdf.exists() {
        return None;
    }
    let content = fs::read_to_string(&vdf).ok()?;

    let mut users: Vec<VdfUserCandidate> = Vec::new();
    let mut current_id: Option<u64> = None;
    let mut current_most_recent = false;
    let mut current_auto_login = false;
    let mut current_timestamp = 0u64;

    for line in content.lines() {
        let trimmed = line.trim();
        // Check for 64-bit Steam ID block key: "76561198..."
        if trimmed.starts_with('"') && trimmed.ends_with('"') {
            let key = trimmed.trim_matches('"');
            if let Ok(val) = key.parse::<u64>() {
                if val >= 76561197960265728 && val <= 76561202255233023 {
                    if let Some(prev_id) = current_id {
                        users.push(VdfUserCandidate {
                            steam_id: prev_id,
                            most_recent: current_most_recent,
                            auto_login: current_auto_login,
                            timestamp: current_timestamp,
                        });
                    }
                    current_id = Some(val);
                    current_most_recent = false;
                    current_auto_login = false;
                    current_timestamp = 0;
                }
            }
        } else if trimmed.contains("\"MostRecent\"") && trimmed.contains("\"1\"") {
            current_most_recent = true;
        } else if trimmed.contains("\"AutoLogin\"") && trimmed.contains("\"1\"") {
            current_auto_login = true;
        } else if trimmed.to_ascii_lowercase().contains("\"timestamp\"") {
            let parts: Vec<&str> = trimmed.split('"').collect();
            if parts.len() >= 4 {
                if let Ok(ts) = parts[3].parse::<u64>() {
                    current_timestamp = ts;
                }
            }
        }
    }

    if let Some(id) = current_id {
        users.push(VdfUserCandidate {
            steam_id: id,
            most_recent: current_most_recent,
            auto_login: current_auto_login,
            timestamp: current_timestamp,
        });
    }

    // 1. Check user explicitly marked MostRecent
    if let Some(u) = users.iter().find(|u| u.most_recent) {
        return Some(u.steam_id);
    }

    // 2. Check user with AutoLogin
    if let Some(u) = users.iter().find(|u| u.auto_login) {
        return Some(u.steam_id);
    }

    // 3. User with highest login timestamp
    users.sort_by_key(|u| u.timestamp);
    users.last().map(|u| u.steam_id)
}

fn escape_json(s: &str) -> String {
    s.replace('\\', "\\\\")
        .replace('"', "\\\"")
        .replace('\n', "\\n")
        .replace('\r', "")
        .replace('\t', "\\t")
}

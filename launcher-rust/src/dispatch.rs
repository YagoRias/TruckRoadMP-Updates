//! Gerçek SCS Prism3D Kargo ve Şirket Entegrasyon Motoru.
//!
//! 413 orijinal SCS kargosunu (`europe-cargoes.json`) ve 797 Avrupa lojistik şirket sahasını (`europe-companies.json`)
//! konvoy sevkiyat ve SII yük oluşturma sistemine bağlar.

use std::fs;
use std::path::PathBuf;
use std::sync::OnceLock;
use serde::{Deserialize, Serialize};

static CARGOES_JSON: &str = include_str!("../data/europe-cargoes.json");
static COMPANIES_JSON: &str = include_str!("../data/europe-companies.json");

#[derive(Serialize, Deserialize, Debug, Clone)]
#[serde(rename_all = "camelCase")]
pub struct CargoEntry {
    pub token: String,
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub adr_class: u8,
    #[serde(default)]
    pub mass: f64,
    #[serde(default)]
    pub volume: f64,
    #[serde(default)]
    pub unit_reward_per_km: f64,
    #[serde(default)]
    pub body_types: Vec<String>,
    #[serde(default)]
    pub fragility: f64,
    #[serde(default)]
    pub group: Vec<String>,
}

#[derive(Serialize, Deserialize, Debug, Clone)]
#[serde(rename_all = "camelCase")]
pub struct CompanyEntry {
    pub uid: String,
    pub token: String,
    pub city_token: String,
    pub x: f64,
    pub y: f64, // SCS Prism3D harita izdüşümünde y = 3B Dünya Z koordinatıdır!
    #[serde(default)]
    pub prefab_uid: String,
}

#[derive(Serialize, Deserialize, Debug, Clone)]
pub struct ConvoyContract {
    pub source_city: String,
    pub source_company: String,
    pub destination_city: String,
    pub destination_company: String,
    pub cargo_token: String,
    pub cargo_name: String,
    pub weight_tons: f64,
    pub urgency: u32,
    pub trailer_model: String,
    pub teleport_loading_bay: bool,
}

#[repr(C, packed)]
struct SharedMemoryJobData {
    magic: u32,        // 0x54524A42 ("TRJB")
    version: u32,      // 1
    source_city: [u8; 48],
    source_company: [u8; 48],
    dest_city: [u8; 48],
    dest_company: [u8; 48],
    cargo_name: [u8; 48],
    cargo_id: [u8; 32],
    weight_tons: f64,
    urgency: u32,
    trailer_model: [u8; 48],
    active: u32,
}

pub struct DispatchCatalog {
    cargoes: Vec<CargoEntry>,
    companies: Vec<CompanyEntry>,
    cities: Vec<String>,
}

static GLOBAL_CATALOG: OnceLock<DispatchCatalog> = OnceLock::new();

pub fn get_dispatch_catalog() -> &'static DispatchCatalog {
    GLOBAL_CATALOG.get_or_init(DispatchCatalog::load)
}

impl DispatchCatalog {
    pub fn load() -> Self {
        let cargoes: Vec<CargoEntry> = serde_json::from_str(CARGOES_JSON).unwrap_or_default();
        let companies: Vec<CompanyEntry> = serde_json::from_str(COMPANIES_JSON).unwrap_or_default();

        let mut city_set = std::collections::BTreeSet::new();
        for c in &companies {
            if !c.city_token.is_empty() {
                city_set.insert(c.city_token.clone());
            }
        }
        let cities = city_set.into_iter().collect();

        Self {
            cargoes,
            companies,
            cities,
        }
    }

    pub fn cargoes(&self) -> &[CargoEntry] {
        &self.cargoes
    }

    pub fn companies(&self) -> &[CompanyEntry] {
        &self.companies
    }

    pub fn cities(&self) -> &[String] {
        &self.cities
    }

    #[allow(dead_code)]
    pub fn find_cargo(&self, token: &str) -> Option<&CargoEntry> {
        let clean = token.trim().to_ascii_lowercase();
        self.cargoes.iter().find(|c| c.token.to_ascii_lowercase() == clean)
    }

    #[allow(dead_code)]
    pub fn find_company(&self, city: &str, comp: &str) -> Option<&CompanyEntry> {
        let c_clean = city.trim().to_ascii_lowercase();
        let comp_clean = comp.trim().to_ascii_lowercase();
        self.companies.iter().find(|c| {
            c.city_token.to_ascii_lowercase() == c_clean && c.token.to_ascii_lowercase() == comp_clean
        })
    }

    #[allow(dead_code)]
    pub fn companies_for_city(&self, city: &str) -> Vec<&CompanyEntry> {
        let c_clean = city.trim().to_ascii_lowercase();
        self.companies.iter().filter(|c| c.city_token.to_ascii_lowercase() == c_clean).collect()
    }

    #[allow(dead_code)]
    pub fn recommend_trailer_model(cargo: &CargoEntry) -> &'static str {
        if cargo.body_types.iter().any(|b| b.contains("chemtank") || b.contains("cistern")) ||
           cargo.group.iter().any(|g| g.contains("liquid")) {
            "scs.cistern"
        } else if cargo.body_types.iter().any(|b| b.contains("reefer") || b.contains("refrigerated")) {
            "scs.reefer"
        } else if cargo.body_types.iter().any(|b| b.contains("lowbed") || b.contains("flatbed")) ||
                  cargo.group.iter().any(|g| g.contains("heavy") || g.contains("machinery")) {
            "scs.lowbed"
        } else if cargo.body_types.iter().any(|b| b.contains("container")) {
            "scs.container"
        } else if cargo.body_types.iter().any(|b| b.contains("curtainside")) {
            "trailer.curtain_45"
        } else {
            "scs.box"
        }
    }

    pub fn generate_sii(&self, contract: &ConvoyContract) -> String {
        let clean_dst_comp = clean_sii_identifier(&contract.destination_company);
        let clean_dst_city = clean_sii_identifier(&contract.destination_city);
        let clean_cargo = clean_sii_identifier(&contract.cargo_token);
        let clean_trailer = clean_sii_identifier(&contract.trailer_model);

        format!(
            "SiiNunit\n{{\njob_offer_data : _nameless.truckroad.job {{\n target: \"company.volatile.{}.{}\"\n expiration_time: nil\n urgency: {}\n shortest_distance_km: 840\n ferry_time: 0\n ferry_price: 0\n cargo: \"cargo.{}\"\n company_truck: \"\"\n trailer_variant: \"default\"\n trailer_definition: \"trailer.{}\"\n units_count: {}\n fill_ratio: 1\n military_cargo: false\n}}\n}}\n",
            clean_dst_comp,
            clean_dst_city,
            contract.urgency,
            clean_cargo,
            clean_trailer,
            contract.weight_tons.round() as i32
        )
    }

    pub fn dispatch_contract(&self, contract: &ConvoyContract) -> Result<serde_json::Value, String> {
        let mut sii_written = false;

        // 1. Write active job JSON in launcher directory
        if let Ok(appdata) = std::env::var("APPDATA") {
            let launcher_dir = PathBuf::from(appdata).join("truckroad-launcher");
            let _ = fs::create_dir_all(&launcher_dir);
            let job_json_path = launcher_dir.join("active_job.json");
            let json_content = serde_json::to_string_pretty(contract)
                .map_err(|e| e.to_string())?;
            let _ = fs::write(job_json_path, json_content);
        }

        // 2. Write truckroad_job.sii in ETS2 Documents folder
        if let Ok(userprofile) = std::env::var("USERPROFILE") {
            let ets2_dir = PathBuf::from(userprofile).join("Documents").join("Euro Truck Simulator 2");
            if ets2_dir.exists() {
                let sii_path = ets2_dir.join("truckroad_job.sii");
                let sii_content = self.generate_sii(contract);
                if fs::write(sii_path, sii_content).is_ok() {
                    sii_written = true;
                }
            }
        }

        // 3. Write into Win32 Local\TruckRoad_JobDispatcher Shared Memory Buffer
        #[cfg(windows)]
        let shm_written = write_job_shared_memory(contract);
        #[cfg(not(windows))]
        let shm_written = false;

        let msg = format!(
            "Konvoy görevi başarıyla atandı! [Kargo: {} ({:.1} t) | {} ({}) -> {} ({})]",
            contract.cargo_name, contract.weight_tons,
            contract.source_city, contract.source_company,
            contract.destination_city, contract.destination_company
        );

        Ok(serde_json::json!({
            "success": true,
            "message": msg,
            "siiWritten": sii_written,
            "shmWritten": shm_written,
            "contract": contract
        }))
    }

    pub fn get_active_contract(&self) -> Option<ConvoyContract> {
        if let Ok(appdata) = std::env::var("APPDATA") {
            let job_json_path = PathBuf::from(appdata).join("truckroad-launcher").join("active_job.json");
            if job_json_path.exists() {
                if let Ok(raw) = fs::read_to_string(job_json_path) {
                    if let Ok(contract) = serde_json::from_str::<ConvoyContract>(&raw) {
                        return Some(contract);
                    }
                }
            }
        }
        None
    }

    pub fn clear_contract(&self) -> bool {
        let mut ok = false;
        if let Ok(appdata) = std::env::var("APPDATA") {
            let job_json_path = PathBuf::from(appdata).join("truckroad-launcher").join("active_job.json");
            if job_json_path.exists() {
                let _ = fs::remove_file(job_json_path);
                ok = true;
            }
        }
        #[cfg(windows)]
        {
            clear_job_shared_memory();
        }
        ok
    }
}

fn clean_sii_identifier(input: &str) -> String {
    let mut out = String::new();
    for c in input.chars() {
        if c.is_ascii_alphanumeric() || c == '_' || c == '.' {
            out.push(c.to_ascii_lowercase());
        } else if c == ' ' || c == '-' {
            out.push('_');
        }
    }
    if out.is_empty() {
        "default".to_string()
    } else {
        out
    }
}

fn str_to_fixed_bytes<const N: usize>(s: &str) -> [u8; N] {
    let mut arr = [0u8; N];
    let bytes = s.as_bytes();
    let copy_len = bytes.len().min(N - 1);
    arr[..copy_len].copy_from_slice(&bytes[..copy_len]);
    arr
}

#[cfg(windows)]
fn write_job_shared_memory(contract: &ConvoyContract) -> bool {
    use std::ptr;
    type HANDLE = *mut std::ffi::c_void;
    type LPVOID = *mut std::ffi::c_void;
    type DWORD = u32;
    type BOOL = i32;

    #[repr(C)]
    struct SecurityAttributes {
        n_length: DWORD,
        lp_security_descriptor: *mut std::ffi::c_void,
        b_inherit_handle: BOOL,
    }

    #[repr(C)]
    struct SecurityDescriptor {
        revision: u8,
        sbz1: u8,
        control: u16,
        owner: *mut std::ffi::c_void,
        group: *mut std::ffi::c_void,
        sacl: *mut std::ffi::c_void,
        dacl: *mut std::ffi::c_void,
    }

    #[link(name = "kernel32")]
    extern "system" {
        fn CreateFileMappingA(
            hFile: HANDLE,
            lpFileMappingAttributes: *mut SecurityAttributes,
            flProtect: DWORD,
            dwMaximumSizeHigh: DWORD,
            dwMaximumSizeLow: DWORD,
            lpName: *const i8,
        ) -> HANDLE;
        fn OpenFileMappingA(dwDesiredAccess: DWORD, bInheritHandle: BOOL, lpName: *const i8) -> HANDLE;
        fn MapViewOfFile(
            hFileMappingObject: HANDLE,
            dwDesiredAccess: DWORD,
            dwFileOffsetHigh: DWORD,
            dwFileOffsetLow: DWORD,
            dwNumberOfBytesToMap: usize,
        ) -> LPVOID;
        fn UnmapViewOfFile(lpBaseAddress: *const std::ffi::c_void) -> BOOL;
        fn CloseHandle(hObject: HANDLE) -> BOOL;
    }

    #[link(name = "advapi32")]
    extern "system" {
        fn InitializeSecurityDescriptor(pSecurityDescriptor: *mut SecurityDescriptor, dwRevision: DWORD) -> BOOL;
        fn SetSecurityDescriptorDacl(
            pSecurityDescriptor: *mut SecurityDescriptor,
            bDaclPresent: BOOL,
            pDacl: *mut std::ffi::c_void,
            bDaclDefaulted: BOOL,
        ) -> BOOL;
    }

    const INVALID_HANDLE_VALUE: HANDLE = -1isize as HANDLE;
    const PAGE_READWRITE: DWORD = 0x04;
    const FILE_MAP_WRITE: DWORD = 0x02;
    const SECURITY_DESCRIPTOR_REVISION: DWORD = 1;

    let map_names = [
        b"Local\\TruckRoad_JobDispatcher\0".as_ptr() as *const i8,
        b"Global\\TruckRoad_JobDispatcher\0".as_ptr() as *const i8,
    ];

    unsafe {
        let mut sd = SecurityDescriptor {
            revision: 0,
            sbz1: 0,
            control: 0,
            owner: ptr::null_mut(),
            group: ptr::null_mut(),
            sacl: ptr::null_mut(),
            dacl: ptr::null_mut(),
        };
        InitializeSecurityDescriptor(&mut sd, SECURITY_DESCRIPTOR_REVISION);
        SetSecurityDescriptorDacl(&mut sd, 1, ptr::null_mut(), 0);

        let mut sa = SecurityAttributes {
            n_length: std::mem::size_of::<SecurityAttributes>() as DWORD,
            lp_security_descriptor: &mut sd as *mut _ as *mut std::ffi::c_void,
            b_inherit_handle: 0,
        };

        let mut written_any = false;

        for &map_name in &map_names {
            let mut h_map = CreateFileMappingA(
                INVALID_HANDLE_VALUE,
                &mut sa,
                PAGE_READWRITE,
                0,
                std::mem::size_of::<SharedMemoryJobData>() as DWORD,
                map_name,
            );

            if h_map.is_null() {
                h_map = OpenFileMappingA(FILE_MAP_WRITE, 0, map_name);
            }

            if h_map.is_null() {
                continue;
            }

            let p_view = MapViewOfFile(
                h_map,
                FILE_MAP_WRITE,
                0,
                0,
                std::mem::size_of::<SharedMemoryJobData>(),
            );

            if p_view.is_null() {
                CloseHandle(h_map);
                continue;
            }

            let shm_ptr = p_view as *mut SharedMemoryJobData;
            let job = SharedMemoryJobData {
                magic: 0x54524A42, // "TRJB"
                version: 1,
                source_city: str_to_fixed_bytes(&contract.source_city),
                source_company: str_to_fixed_bytes(&contract.source_company),
                dest_city: str_to_fixed_bytes(&contract.destination_city),
                dest_company: str_to_fixed_bytes(&contract.destination_company),
                cargo_name: str_to_fixed_bytes(&contract.cargo_name),
                cargo_id: str_to_fixed_bytes(&contract.cargo_token),
                weight_tons: contract.weight_tons,
                urgency: contract.urgency,
                trailer_model: str_to_fixed_bytes(&contract.trailer_model),
                active: 1,
            };

            ptr::write(shm_ptr, job);
            UnmapViewOfFile(p_view);
            // h_map is deliberately kept open to preserve IPC mapping
            written_any = true;
        }

        written_any
    }
}

#[cfg(windows)]
fn clear_job_shared_memory() {
    type HANDLE = *mut std::ffi::c_void;
    type LPVOID = *mut std::ffi::c_void;
    type DWORD = u32;
    type BOOL = i32;

    #[link(name = "kernel32")]
    extern "system" {
        fn OpenFileMappingA(dwDesiredAccess: DWORD, bInheritHandle: BOOL, lpName: *const i8) -> HANDLE;
        fn MapViewOfFile(
            hFileMappingObject: HANDLE,
            dwDesiredAccess: DWORD,
            dwFileOffsetHigh: DWORD,
            dwFileOffsetLow: DWORD,
            dwNumberOfBytesToMap: usize,
        ) -> LPVOID;
        fn UnmapViewOfFile(lpBaseAddress: *const std::ffi::c_void) -> BOOL;
        fn CloseHandle(hObject: HANDLE) -> BOOL;
    }

    const FILE_MAP_WRITE: DWORD = 0x02;
    let map_names = [
        b"Local\\TruckRoad_JobDispatcher\0".as_ptr() as *const i8,
        b"Global\\TruckRoad_JobDispatcher\0".as_ptr() as *const i8,
    ];

    unsafe {
        for &map_name in &map_names {
            let h_map = OpenFileMappingA(FILE_MAP_WRITE, 0, map_name);
            if !h_map.is_null() {
                let p_view = MapViewOfFile(
                    h_map,
                    FILE_MAP_WRITE,
                    0,
                    0,
                    std::mem::size_of::<SharedMemoryJobData>(),
                );
                if !p_view.is_null() {
                    let shm_ptr = p_view as *mut SharedMemoryJobData;
                    (*shm_ptr).active = 0;
                    UnmapViewOfFile(p_view);
                }
                CloseHandle(h_map);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_catalog_loads_genuine_scs_data() {
        let catalog = DispatchCatalog::load();
        assert_eq!(catalog.cargoes().len(), 413, "Catalog must load exactly 413 SCS cargoes");
        assert_eq!(catalog.companies().len(), 797, "Catalog must load exactly 797 SCS companies");
        assert!(catalog.cities().len() >= 100, "Catalog must extract all European cities");

        // Verify specific known genuine SCS cargoes
        let acetylene = catalog.find_cargo("acetylene");
        assert!(acetylene.is_some());
        assert_eq!(acetylene.unwrap().adr_class, 2);

        let apples = catalog.find_cargo("apples");
        assert!(apples.is_some());

        // Verify known company
        let comp = catalog.find_company("nurnberg", "kathode");
        assert!(comp.is_some());
        assert!(comp.unwrap().x.is_finite() && comp.unwrap().y.is_finite());
    }

    #[test]
    fn test_trailer_recommendation_and_sii_generation() {
        let catalog = DispatchCatalog::load();
        let chem = catalog.find_cargo("acid").unwrap();
        assert_eq!(DispatchCatalog::recommend_trailer_model(chem), "scs.cistern");

        let contract = ConvoyContract {
            source_city: "Berlin".to_string(),
            source_company: "LKWLog".to_string(),
            destination_city: "Calais".to_string(),
            destination_company: "Tradeaux".to_string(),
            cargo_token: "acid".to_string(),
            cargo_name: "Acid ADR 8".to_string(),
            weight_tons: 22.0,
            urgency: 2,
            trailer_model: "scs.cistern".to_string(),
            teleport_loading_bay: false,
        };

        let sii = catalog.generate_sii(&contract);
        assert!(sii.contains("SiiNunit"));
        assert!(sii.contains("job_offer_data : _nameless.truckroad.job"));
        assert!(sii.contains("company.volatile.tradeaux.calais"));
        assert!(sii.contains("cargo.acid"));
        assert!(sii.contains("trailer.scs_cistern") || sii.contains("trailer.scs.cistern"));
        assert!(sii.contains("urgency: 2"));
    }

    #[test]
    fn test_shared_memory_struct_size_and_null_dacl_roundtrip() {
        assert_eq!(std::mem::size_of::<SharedMemoryJobData>(), 344, "SharedMemoryJobData must strictly be 344 bytes to match C++ struct layout");

        #[cfg(windows)]
        {
            let contract = ConvoyContract {
                source_city: "Berlin".to_string(),
                source_company: "LKWLog".to_string(),
                destination_city: "Calais".to_string(),
                destination_company: "Tradeaux".to_string(),
                cargo_token: "acid".to_string(),
                cargo_name: "Acid ADR 8".to_string(),
                weight_tons: 22.0,
                urgency: 2,
                trailer_model: "scs.cistern".to_string(),
                teleport_loading_bay: false,
            };

            let written = write_job_shared_memory(&contract);
            assert!(written, "Writing to named shared memory with NULL DACL must succeed");

            clear_job_shared_memory();
        }
    }
}

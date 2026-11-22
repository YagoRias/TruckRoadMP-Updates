// TruckRoadMP Shared Binary Packet Definitions
// Packed binary format compatible with C++ (#pragma pack(push, 1))

pub const MAGIC_HEADER: u32 = 0x504D5254; // "TRMP" in Little-Endian (0x54, 0x52, 0x4D, 0x50)
pub const PROTOCOL_VERSION: u16 = 1;

// Light and Vehicle Flags
pub const FLAG_BLINKER_LEFT: u32     = 1 << 0;
pub const FLAG_BLINKER_RIGHT: u32    = 1 << 1;
pub const FLAG_LIGHTS_PARKING: u32   = 1 << 2;
pub const FLAG_LIGHTS_BEAM_LOW: u32  = 1 << 3;
pub const FLAG_LIGHTS_BEAM_HIGH: u32 = 1 << 4;
pub const FLAG_LIGHTS_BEACON: u32    = 1 << 5;
pub const FLAG_LIGHTS_BRAKE: u32     = 1 << 6;
pub const FLAG_LIGHTS_REVERSE: u32   = 1 << 7;
pub const FLAG_LIGHTS_HAZARD: u32    = 1 << 8;
pub const FLAG_TRAILER_ATTACHED: u32 = 1 << 9;
pub const FLAG_HORN: u32             = 1 << 10;
pub const FLAG_AIR_HORN: u32         = 1 << 11;
pub const FLAG_WIPERS: u32           = 1 << 12;
pub const FLAG_IN_NCZ: u32           = 1 << 13; // Oyuncu NCZ (Çarpışmasız Bölge: Servis/Şirket/Liman) içinde
pub const FLAG_GHOST_MODE: u32       = 1 << 14; // Doğuş / Işınlanma sonrası 15 saniyelik hayalet koruması
// The player allows the other players to collide with his vehicle. The native
// (engine) path uses it - the same per player switch that TruckersMP offers.
// Like every client side flag it never influences a server side decision.
pub const FLAG_COLLISION_ALLOWED: u32 = 1 << 15;

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PacketType {
    HandshakeRequest  = 0x01,
    HandshakeResponse = 0x02,
    Ping              = 0x03,
    Pong              = 0x04,
    PlayerSync        = 0x05,
    PlayerSpawn       = 0x06,
    PlayerDespawn     = 0x07,
    ChatMessage       = 0x08,
    Disconnect        = 0x09,
    VoiceData         = 0x0A,
    AdminCommand      = 0x0B,
    WorldStateSync    = 0x0C,
    AiTrafficSync     = 0x0D,
    PlayerTuning      = 0x0E,
    WorldStateQuery   = 0x0F,
    VehicleCustomization = 0x10,
    ServerNotice      = 0x11,
    VehicleDefinition = 0x12,
    /// Ticket request (client -> server): the client asks the server to sign
    /// a session ticket. The server verifies the account identity proof
    /// BEFORE signing, so the client never needs a signing key.
    TicketRequest     = 0x13,
    RoadEventSync     = 0x14,
    RoadEventDespawn  = 0x15,
    RegionalWeatherSync = 0x16,
    /// Unauthenticated live server directory & map snapshot query (client/launcher -> server).
    LiveDirectoryQuery = 0x17,
    /// Compact UTF-8 JSON live server directory & map snapshot reply (server -> client/launcher).
    LiveDirectoryResponse = 0x18,
    Unknown           = 0xFF,
}

impl From<u8> for PacketType {
    fn from(val: u8) -> Self {
        match val {
            0x01 => PacketType::HandshakeRequest,
            0x02 => PacketType::HandshakeResponse,
            0x03 => PacketType::Ping,
            0x04 => PacketType::Pong,
            0x05 => PacketType::PlayerSync,
            0x06 => PacketType::PlayerSpawn,
            0x07 => PacketType::PlayerDespawn,
            0x08 => PacketType::ChatMessage,
            0x09 => PacketType::Disconnect,
            0x0A => PacketType::VoiceData,
            0x0B => PacketType::AdminCommand,
            0x0C => PacketType::WorldStateSync,
            0x0D => PacketType::AiTrafficSync,
            0x0E => PacketType::PlayerTuning,
            0x0F => PacketType::WorldStateQuery,
            // 0x10-0x12 EKSİKTİ! Sunucu gelen paketleri `PacketType::from()`
            // ile dağıtır; bu eşlemeler olmadan VehicleCustomization ve
            // VehicleDefinition paketleri sessizce `_ => {}` kovasına düşer ve
            // hiçbir zaman relay edilmez.
            0x10 => PacketType::VehicleCustomization,
            0x11 => PacketType::ServerNotice,
            0x12 => PacketType::VehicleDefinition,
            0x13 => PacketType::TicketRequest,
            0x14 => PacketType::RoadEventSync,
            0x15 => PacketType::RoadEventDespawn,
            0x16 => PacketType::RegionalWeatherSync,
            0x17 => PacketType::LiveDirectoryQuery,
            0x18 => PacketType::LiveDirectoryResponse,
            _ => PacketType::Unknown,
        }
    }
}

// --------------------------------------------------------------------------
// Handshake Request (Client -> Server)
// --------------------------------------------------------------------------
#[derive(Debug, Clone)]
pub struct HandshakeRequest {
    pub protocol_version: u16,
    pub player_name: String, // Max 32 chars
    pub steam_id: u64,
    pub session_ticket: String, // Max 128 chars (cryptographically signed)
}

impl HandshakeRequest {
    pub fn serialize(&self) -> Vec<u8> {
        let mut buf = Vec::with_capacity(175);
        buf.extend_from_slice(&MAGIC_HEADER.to_le_bytes());
        buf.push(PacketType::HandshakeRequest as u8);
        buf.extend_from_slice(&self.protocol_version.to_le_bytes());
        buf.extend_from_slice(&self.steam_id.to_le_bytes());
        
        let mut name_bytes = [0u8; 32];
        let bytes = self.player_name.as_bytes();
        let len = bytes.len().min(31);
        name_bytes[..len].copy_from_slice(&bytes[..len]);
        buf.extend_from_slice(&name_bytes);

        let mut ticket_bytes = [0u8; 128];
        let t_bytes = self.session_ticket.as_bytes();
        let t_len = t_bytes.len().min(127);
        ticket_bytes[..t_len].copy_from_slice(&t_bytes[..t_len]);
        buf.extend_from_slice(&ticket_bytes);

        buf
    }

    pub fn deserialize(data: &[u8]) -> Option<Self> {
        if data.len() < 4 + 1 + 2 + 8 + 32 {
            return None;
        }
        let magic = u32::from_le_bytes(data[0..4].try_into().ok()?);
        if magic != MAGIC_HEADER {
            return None;
        }
        let packet_type = data[4];
        if packet_type != PacketType::HandshakeRequest as u8 {
            return None;
        }
        let protocol_version = u16::from_le_bytes(data[5..7].try_into().ok()?);
        let steam_id = u64::from_le_bytes(data[7..15].try_into().ok()?);
        
        let name_slice = &data[15..47];
        let null_pos = name_slice.iter().position(|&c| c == 0).unwrap_or(32);
        let player_name = String::from_utf8_lossy(&name_slice[..null_pos]).trim().to_string();

        let session_ticket = if data.len() > 47 {
            let ticket_slice = if data.len() >= 47 + 128 {
                &data[47..175]
            } else {
                &data[47..]
            };
            let null_t = ticket_slice.iter().position(|&c| c == 0).unwrap_or(ticket_slice.len());
            String::from_utf8_lossy(&ticket_slice[..null_t]).trim().to_string()
        } else {
            String::new()
        };

        Some(Self {
            protocol_version,
            player_name,
            steam_id,
            session_ticket,
        })
    }
}

// --------------------------------------------------------------------------
// Handshake Response (Server -> Client)
// --------------------------------------------------------------------------
#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum HandshakeStatus {
    Ok = 0,
    VersionMismatch = 1,
    ServerFull = 2,
    Banned = 3,
    InvalidName = 4,
    InvalidTicket = 5,
    SteamMismatch = 6,
    AccountHijackBlocked = 7,
}

#[derive(Debug, Clone)]
pub struct HandshakeResponse {
    pub status: HandshakeStatus,
    pub assigned_player_id: u32,
    pub tick_rate: u8,
    pub aoi_radius_m: u16,
    pub server_name: String, // Max 48 chars
}

impl HandshakeResponse {
    pub fn serialize(&self) -> Vec<u8> {
        let mut buf = Vec::with_capacity(64);
        buf.extend_from_slice(&MAGIC_HEADER.to_le_bytes());
        buf.push(PacketType::HandshakeResponse as u8);
        buf.push(self.status as u8);
        buf.extend_from_slice(&self.assigned_player_id.to_le_bytes());
        buf.push(self.tick_rate);
        buf.extend_from_slice(&self.aoi_radius_m.to_le_bytes());

        let mut s_name = [0u8; 48];
        let bytes = self.server_name.as_bytes();
        let len = bytes.len().min(47);
        s_name[..len].copy_from_slice(&bytes[..len]);
        buf.extend_from_slice(&s_name);
        buf
    }

    pub fn deserialize(data: &[u8]) -> Option<Self> {
        if data.len() < 4 + 1 + 1 + 4 + 1 + 2 + 48 {
            return None;
        }
        let status = match data[5] {
            0 => HandshakeStatus::Ok,
            1 => HandshakeStatus::VersionMismatch,
            2 => HandshakeStatus::ServerFull,
            3 => HandshakeStatus::Banned,
            4 => HandshakeStatus::InvalidName,
            5 => HandshakeStatus::InvalidTicket,
            6 => HandshakeStatus::SteamMismatch,
            7 => HandshakeStatus::AccountHijackBlocked,
            _ => HandshakeStatus::InvalidName,
        };
        let assigned_player_id = u32::from_le_bytes(data[6..10].try_into().ok()?);
        let tick_rate = data[10];
        let aoi_radius_m = u16::from_le_bytes(data[11..13].try_into().ok()?);

        let name_slice = &data[13..61];
        let null_pos = name_slice.iter().position(|&c| c == 0).unwrap_or(48);
        let server_name = String::from_utf8_lossy(&name_slice[..null_pos]).trim().to_string();

        Some(Self {
            status,
            assigned_player_id,
            tick_rate,
            aoi_radius_m,
            server_name,
        })
    }
}

// --------------------------------------------------------------------------
// Player State Synchronization (Client -> Server -> Nearby Clients)
// --------------------------------------------------------------------------
#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct PlayerSyncPacket {
    pub magic: u32,             // 0x504D5254 ("TRMP")
    pub packet_type: u8,        // 0x05
    pub player_id: u32,         // Assigned by server
    pub sequence: u32,          // Frame/tick index
    pub timestamp_ms: u32,      // Local timestamp
    pub pos_x: f64,             // World X position
    pub pos_y: f64,             // World Y position (Height)
    pub pos_z: f64,             // World Z position
    pub heading: f32,           // Yaw (0..1 normalized or radians)
    pub pitch: f32,             // Pitch
    pub roll: f32,              // Roll
    pub speed_kph: f32,         // Speed in km/h
    pub steer_angle: f32,       // Steering angle (-1.0 .. 1.0)
    pub flags: u32,             // Bitflags (lights, blinkers, horn, trailer)
    pub truck_model_id: [u8; 16], // e.g. "scania_s", "volvo_fh16"
    // ── Extended visual state (exact remote replication) ──────────────────
    pub wheel_rotation: f32,    // Accumulated wheel spin angle (radians)
    pub trailer_yaw: f32,       // Trailer articulation vs truck heading (degrees)
    pub trailer_pitch: f32,     // Trailer pitch/roll (degrees)
    pub trailer_pos_x: f64,     // Trailer pivot position (world space)
    pub trailer_pos_y: f64,
    pub trailer_pos_z: f64,
    pub light_state: u32,       // LSTATE_* extended light bits
}

// Extended light state (LSTATE_*). The classic FLAG_* bitmask is kept unchanged
// for backwards compatibility; these bits carry the additional lamp states
// needed to reproduce a remote truck exactly.
pub const LSTATE_BEACON_ON: u32         = 1 << 0;
pub const LSTATE_BRAKE_LIGHT: u32       = 1 << 1;
pub const LSTATE_REVERSE: u32           = 1 << 2;
pub const LSTATE_BLINKER_LEFT_TRL: u32  = 1 << 3;
pub const LSTATE_BLINKER_RIGHT_TRL: u32 = 1 << 4;
pub const LSTATE_HEADLIGHT_LOW: u32     = 1 << 5;
pub const LSTATE_HEADLIGHT_HIGH: u32    = 1 << 6;
pub const LSTATE_PARKING: u32           = 1 << 7;
pub const LSTATE_HAZARD: u32            = 1 << 8;
pub const LSTATE_WIPERS: u32            = 1 << 9;
pub const LSTATE_HORN: u32              = 1 << 10;
pub const LSTATE_ENGINE_ON: u32         = 1 << 11;

// Compile-time guard: the C++ side (client/include/protocol.hpp) MUST declare
// the exact same layout. A mismatch is a wire-format break, so it fails the
// build here instead of silently corrupting the stream.
const _: () = assert!(
    std::mem::size_of::<PlayerSyncPacket>() == 121,
    "PlayerSyncPacket layout must match client/include/protocol.hpp"
);

impl PlayerSyncPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        let ptr = &mut pkt as *mut Self as *mut u8;
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), ptr, Self::SIZE);
        }
        if pkt.magic != MAGIC_HEADER || pkt.packet_type != (PacketType::PlayerSync as u8) {
            return None;
        }
        Some(pkt)
    }
}

// --------------------------------------------------------------------------
// Player Spawn (Server -> Client)
// --------------------------------------------------------------------------
#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct PlayerSpawnPacket {
    pub magic: u32,             // 0x504D5254 ("TRMP")
    pub packet_type: u8,        // 0x06
    pub player_id: u32,
    pub steam_id: u64,
    pub player_name: [u8; 32],
    pub truck_model: [u8; 32],
    pub trailer_model: [u8; 32],
    pub initial_pos_x: f64,
    pub initial_pos_y: f64,
    pub initial_pos_z: f64,
    pub initial_heading: f32,
}

impl PlayerSpawnPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        let ptr = &mut pkt as *mut Self as *mut u8;
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), ptr, Self::SIZE);
        }
        if pkt.magic != MAGIC_HEADER || pkt.packet_type != (PacketType::PlayerSpawn as u8) {
            return None;
        }
        Some(pkt)
    }
}

// --------------------------------------------------------------------------
// Player Despawn (Server -> Client)
// --------------------------------------------------------------------------
#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct PlayerDespawnPacket {
    pub magic: u32,             // 0x504D5254 ("TRMP")
    pub packet_type: u8,        // 0x07
    pub player_id: u32,
}

impl PlayerDespawnPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        let ptr = &mut pkt as *mut Self as *mut u8;
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), ptr, Self::SIZE);
        }
        if pkt.magic != MAGIC_HEADER || pkt.packet_type != (PacketType::PlayerDespawn as u8) {
            return None;
        }
        Some(pkt)
    }
}


// --------------------------------------------------------------------------
// Chat Message (Bidirectional)
// --------------------------------------------------------------------------
#[derive(Debug, Clone)]
pub struct ChatPacket {
    pub channel: u8, // 0 = Global, 1 = Local/Proximity, 2 = System/Notification
    pub sender_id: u32,
    pub sender_name: String, // Max 24 chars
    pub message: String,     // Max 128 chars
}

impl ChatPacket {
    pub fn serialize(&self) -> Vec<u8> {
        let mut buf = Vec::with_capacity(180);
        buf.extend_from_slice(&MAGIC_HEADER.to_le_bytes());
        buf.push(PacketType::ChatMessage as u8);
        buf.push(self.channel);
        buf.extend_from_slice(&self.sender_id.to_le_bytes());

        let mut name_bytes = [0u8; 24];
        let n_bytes = self.sender_name.as_bytes();
        let n_len = n_bytes.len().min(23);
        name_bytes[..n_len].copy_from_slice(&n_bytes[..n_len]);
        buf.extend_from_slice(&name_bytes);

        let mut msg_bytes = [0u8; 128];
        let m_bytes = self.message.as_bytes();
        let m_len = m_bytes.len().min(127);
        msg_bytes[..m_len].copy_from_slice(&m_bytes[..m_len]);
        buf.extend_from_slice(&msg_bytes);

        buf
    }

    pub fn deserialize(data: &[u8]) -> Option<Self> {
        if data.len() < 4 + 1 + 1 + 4 + 24 + 128 {
            return None;
        }
        let channel = data[5];
        let sender_id = u32::from_le_bytes(data[6..10].try_into().ok()?);

        let name_slice = &data[10..34];
        let n_null = name_slice.iter().position(|&c| c == 0).unwrap_or(24);
        let sender_name = String::from_utf8_lossy(&name_slice[..n_null]).trim().to_string();

        let msg_slice = &data[34..162];
        let m_null = msg_slice.iter().position(|&c| c == 0).unwrap_or(128);
        let message = String::from_utf8_lossy(&msg_slice[..m_null]).trim().to_string();

        Some(Self {
            channel,
            sender_id,
            sender_name,
            message,
        })
    }
}

// --------------------------------------------------------------------------
// Ping / Pong Latency Measurement
// --------------------------------------------------------------------------
#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct PingPongPacket {
    pub magic: u32,
    pub packet_type: u8,
    pub sequence: u32,
    pub timestamp_ms: u64,
}

impl PingPongPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8], expected_type: PacketType) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        let ptr = &mut pkt as *mut Self as *mut u8;
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), ptr, Self::SIZE);
        }
        if pkt.magic != MAGIC_HEADER || pkt.packet_type != (expected_type as u8) {
            return None;
        }
        Some(pkt)
    }
}

// --------------------------------------------------------------------------
// Voice Data (Bidirectional - CB Radio / Telsiz)
// --------------------------------------------------------------------------
#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct VoicePacket {
    pub magic: u32,             // 0x504D5254 ("TRMP")
    pub packet_type: u8,        // 0x0A
    pub sender_id: u32,
    pub sequence: u32,
    pub data_len: u16,
    pub audio_payload: [u8; 960],
}

impl VoicePacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < 15 {
            return None;
        }
        let magic = u32::from_le_bytes(data[0..4].try_into().ok()?);
        let packet_type = data[4];
        if magic != MAGIC_HEADER || packet_type != (PacketType::VoiceData as u8) {
            return None;
        }
        let sender_id = u32::from_le_bytes(data[5..9].try_into().ok()?);
        let sequence = u32::from_le_bytes(data[9..13].try_into().ok()?);
        let raw_data_len = u16::from_le_bytes(data[13..15].try_into().ok()?);
        let mut audio_payload = [0u8; 960];
        let copy_len = (raw_data_len as usize).min(960).min(data.len() - 15);
        audio_payload[..copy_len].copy_from_slice(&data[15..15 + copy_len]);

        Some(Self {
            magic,
            packet_type,
            sender_id,
            sequence,
            data_len: copy_len as u16,
            audio_payload,
        })
    }
}

// --------------------------------------------------------------------------
// Admin Command (Client -> Server)
// --------------------------------------------------------------------------
#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AdminAction {
    Kick = 1,
    Ban = 2,
    Tpr = 3,
    Tprk = 4,
}

impl From<u8> for AdminAction {
    fn from(val: u8) -> Self {
        match val {
            1 => AdminAction::Kick,
            2 => AdminAction::Ban,
            3 => AdminAction::Tpr,
            4 => AdminAction::Tprk,
            _ => AdminAction::Kick,
        }
    }
}

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct AdminCommandPacket {
    pub magic: u32,             // 0x504D5254 ("TRMP")
    pub packet_type: u8,        // 0x0B (AdminCommand)
    pub admin_steam_id: u64,
    pub action_type: u8,        // 1=Kick, 2=Ban, 3=TPR, 4=TPRK
    pub target_steam_id: u64,
    pub target_player_id: u32,
    pub duration_seconds: u32,  // 0 for perma, or duration in seconds
    pub reason: [u8; 64],
}

impl AdminCommandPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let magic = u32::from_le_bytes(data[0..4].try_into().ok()?);
        let packet_type = data[4];
        if magic != MAGIC_HEADER || packet_type != (PacketType::AdminCommand as u8) {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        unsafe {
            let dst = &mut pkt as *mut Self as *mut u8;
            std::ptr::copy_nonoverlapping(data.as_ptr(), dst, Self::SIZE);
        }
        Some(pkt)
    }

    pub fn reason_str(&self) -> String {
        let null_pos = self.reason.iter().position(|&c| c == 0).unwrap_or(64);
        String::from_utf8_lossy(&self.reason[..null_pos]).trim().to_string()
    }

    pub fn new(
        admin_steam_id: u64,
        action: AdminAction,
        target_steam_id: u64,
        target_player_id: u32,
        duration_seconds: u32,
        reason_str: &str,
    ) -> Self {
        let mut reason_buf = [0u8; 64];
        let rbytes = reason_str.as_bytes();
        let len = rbytes.len().min(63);
        reason_buf[..len].copy_from_slice(&rbytes[..len]);

        Self {
            magic: MAGIC_HEADER,
            packet_type: PacketType::AdminCommand as u8,
            admin_steam_id,
            action_type: action as u8,
            target_steam_id,
            target_player_id,
            duration_seconds,
            reason: reason_buf,
        }
    }
}

// --------------------------------------------------------------------------
// World State Synchronization (Server -> Client): Authoritative Game Time & Weather
// --------------------------------------------------------------------------
#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct WorldStateSyncPacket {
    pub magic: u32,               // 0x504D5254 ("TRMP")
    pub packet_type: u8,          // 0x0C (WorldStateSync)
    pub server_tick: u32,
    pub game_time_minutes: u32,   // Minutes since midnight (0..1439)
    pub time_scale: f32,          // Game time speed multiplier (e.g. 6.0x)
    pub weather_id: u8,           // 0 = Clear, 1 = Cloudy, 2 = Rain, 3 = Storm/Thunderstorm
    pub rain_intensity: f32,      // 0.0 .. 1.0
    pub fog_intensity: f32,       // 0.0 .. 1.0
    pub temperature_c: i8,        // Celsius (-15 .. 40)
    pub ai_traffic_enabled: u8,   // 1 = Server AI active, 0 = disabled
}

impl WorldStateSyncPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        let ptr = &mut pkt as *mut Self as *mut u8;
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), ptr, Self::SIZE);
        }
        if pkt.magic != MAGIC_HEADER || pkt.packet_type != (PacketType::WorldStateSync as u8) {
            return None;
        }
        Some(pkt)
    }
}

// --------------------------------------------------------------------------
// AI Traffic Synchronization (Server -> Client): Server-Authoritative AI Vehicles
// --------------------------------------------------------------------------
pub const MAX_AI_TRAFFIC_PER_PACKET: usize = 16;

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct AiTrafficVehicleEntry {
    pub ai_id: u32,               // Server AI ID (e.g. 900_000 + index)
    pub vehicle_type: u8,         // 0 = Car, 1 = Truck, 2 = Bus, 3 = Van
    pub flags: u8,                // Bit 0: headlights, Bit 1: brake, Bit 2: blinker_l, Bit 3: blinker_r
    pub pos_x: f64,
    pub pos_y: f64,
    pub pos_z: f64,
    pub heading: f32,             // Degrees 0..360
    pub speed_kph: f32,           // Speed in km/h
}

impl AiTrafficVehicleEntry {
    pub const SIZE: usize = std::mem::size_of::<Self>();
}

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct AiTrafficSyncPacket {
    pub magic: u32,               // 0x504D5254 ("TRMP")
    pub packet_type: u8,          // 0x0D (AiTrafficSync)
    pub server_tick: u32,
    pub count: u8,                // Number of valid vehicles in `vehicles` (0..=16)
    pub vehicles: [AiTrafficVehicleEntry; MAX_AI_TRAFFIC_PER_PACKET],
}

impl AiTrafficSyncPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < 10 {
            return None;
        }
        let magic = u32::from_le_bytes(data[0..4].try_into().ok()?);
        let packet_type = data[4];
        if magic != MAGIC_HEADER || packet_type != (PacketType::AiTrafficSync as u8) {
            return None;
        }
        let server_tick = u32::from_le_bytes(data[5..9].try_into().ok()?);
        let raw_count = (data[9] as usize).min(MAX_AI_TRAFFIC_PER_PACKET);
        let avail_entries = (data.len() - 10) / AiTrafficVehicleEntry::SIZE;
        let count = raw_count.min(avail_entries);

        let mut vehicles: [AiTrafficVehicleEntry; MAX_AI_TRAFFIC_PER_PACKET] = unsafe { std::mem::zeroed() };
        if count > 0 {
            unsafe {
                let dst = vehicles.as_mut_ptr() as *mut u8;
                std::ptr::copy_nonoverlapping(data[10..].as_ptr(), dst, count * AiTrafficVehicleEntry::SIZE);
            }
        }

        Some(Self {
            magic,
            packet_type,
            server_tick,
            count: count as u8,
            vehicles,
        })
    }
}

// --------------------------------------------------------------------------
// Player Tuning Packet (0x0E - Prism3D Chassis, Cabin, Paint, Accessories)
// --------------------------------------------------------------------------
pub const MAX_TUNING_ACCESSORIES: usize = 32;

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct PlayerTuningPacket {
    pub magic: u32,             // 0x504D5254 ("TRMP")
    pub packet_type: u8,        // 0x0E (PlayerTuning)
    pub player_id: u32,
    pub chassis_type: u8,       // 0=4x2, 1=6x2, 2=6x4, 3=8x4
    pub cabin_type: u8,         // 0=Normal/Day, 1=Highline/Sleeper, 2=Topline/XXL
    pub color_r: u8,            // RGB Paint tint
    pub color_g: u8,
    pub color_b: u8,
    pub accessory_count: u8,    // Clamped <= 32 for Anti-Crash safety
    pub accessory_ids: [u32; MAX_TUNING_ACCESSORIES],
    pub truck_brand: [u8; 16],  // e.g. "scania", "volvo", "mercedes"
}

impl PlayerTuningPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let magic = u32::from_le_bytes(data[0..4].try_into().ok()?);
        let packet_type = data[4];
        if magic != MAGIC_HEADER || packet_type != (PacketType::PlayerTuning as u8) {
            return None;
        }

        let mut pkt: Self = unsafe { std::mem::zeroed() };
        unsafe {
            let dst = &mut pkt as *mut Self as *mut u8;
            std::ptr::copy_nonoverlapping(data.as_ptr(), dst, Self::SIZE);
        }
        // Anti-Crash sanitization: clamp accessory count to MAX_TUNING_ACCESSORIES
        if pkt.accessory_count as usize > MAX_TUNING_ACCESSORIES {
            pkt.accessory_count = MAX_TUNING_ACCESSORIES as u8;
        }
        Some(pkt)
    }
}

// --------------------------------------------------------------------------
// Vehicle Definition Packet (0x12)
// --------------------------------------------------------------------------
// The complete vehicle definition (.sii) of a remote player - the same file the
// game writes with "cheat export_truck" / "cheat export_trailer". It carries
// every selected modification (bumper, led bars, wheels, paint, plate, cabin
// equipment and the whole trailer), so the engine can recreate the vehicle in
// its original shape.
pub const VEHICLE_DEFINITION_CHUNK_SIZE: usize = 1000;
pub const VEHICLE_DEFINITION_MAX_CHUNKS: usize = 96;
pub const VEHICLE_DEFINITION_STREAM_TRUCK: u8 = 0;
pub const VEHICLE_DEFINITION_STREAM_TRAILER: u8 = 1;

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct VehicleDefinitionPacket {
    pub magic: u32,       // 0x504D5254 ("TRMP")
    pub packet_type: u8,  // 0x12 (VehicleDefinition)
    pub stream_id: u8,    // 0 = truck definition, 1 = trailer definition
    pub chunk_index: u8,  // 0..chunk_count-1
    pub chunk_count: u8,  // total chunk count
    pub payload_len: u16, // valid bytes inside payload
    pub player_id: u32,   // authoritative id (server rewrites it)
    pub payload: [u8; VEHICLE_DEFINITION_CHUNK_SIZE],
}

impl VehicleDefinitionPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        unsafe {
            let ptr = data.as_ptr();
            let dst = &mut pkt as *mut Self as *mut u8;
            std::ptr::copy_nonoverlapping(ptr, dst, Self::SIZE);
        }
        if pkt.magic != MAGIC_HEADER || pkt.packet_type != (PacketType::VehicleDefinition as u8) {
            return None;
        }
        if pkt.chunk_count == 0 || pkt.chunk_count as usize > VEHICLE_DEFINITION_MAX_CHUNKS {
            return None;
        }
        if pkt.chunk_index >= pkt.chunk_count {
            return None;
        }
        let len = pkt.payload_len as usize;
        if len > VEHICLE_DEFINITION_CHUNK_SIZE {
            return None;
        }
        unsafe {
            let base = (&mut pkt.payload as *mut [u8; VEHICLE_DEFINITION_CHUNK_SIZE]) as *mut u8;
            for i in len..VEHICLE_DEFINITION_CHUNK_SIZE {
                *base.add(i) = 0;
            }
        }
        Some(pkt)
    }
}

// --------------------------------------------------------------------------
// World State Query (Client -> Server): Request authoritative world state
// --------------------------------------------------------------------------
#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct WorldStateQueryPacket {
    pub magic: u32,        // 0x504D5254 ("TRMP")
    pub packet_type: u8,   // 0x0F (WorldStateQuery)
    pub sequence: u32,
    pub timestamp_ms: u64,
}

impl WorldStateQueryPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        let ptr = &mut pkt as *mut Self as *mut u8;
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), ptr, Self::SIZE);
        }
        if pkt.magic != MAGIC_HEADER || pkt.packet_type != (PacketType::WorldStateQuery as u8) {
            return None;
        }
        Some(pkt)
    }
}

// --------------------------------------------------------------------------
// Vehicle Customization Packet (0x10)
// --------------------------------------------------------------------------
// The complete local vehicle configuration (truck + trailer) is serialized into
// a compact text blob and transferred in UDP sized chunks. The blob is built
// from the game's own "cheat export_truck" / "cheat export_trailer" output, so
// it contains the original definition paths of every selected part (bumpers,
// led bars, wheels, paint, plate, cabin accessories, trailer body, ...).
//
// Definition paths are transmitted and applied verbatim: there is no DLC
// ownership check and no fallback/proxy model, therefore a Krone or
// Schwarzmueller trailer appears in its original shape on clients that do not
// own the DLC (the asset is already present in their game archives).
pub const VEHICLE_CUSTOMIZATION_CHUNK_SIZE: usize = 1000;
pub const VEHICLE_CUSTOMIZATION_MAX_CHUNKS: usize = 16;

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct VehicleCustomizationPacket {
    pub magic: u32,             // 0x504D5254 ("TRMP")
    pub packet_type: u8,        // 0x10 (VehicleCustomization)
    pub chunk_index: u8,        // 0..chunk_count-1
    pub chunk_count: u8,        // total chunk count
    pub payload_len: u16,       // valid bytes inside payload
    pub player_id: u32,         // authoritative id (server rewrites it)
    pub config_hash: u32,       // FNV-1a hash of the whole blob
    pub payload: [u8; VEHICLE_CUSTOMIZATION_CHUNK_SIZE],
}

impl VehicleCustomizationPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        unsafe {
            let ptr = data.as_ptr();
            let dst = &mut pkt as *mut Self as *mut u8;
            std::ptr::copy_nonoverlapping(ptr, dst, Self::SIZE);
        }
        if pkt.magic != MAGIC_HEADER || pkt.packet_type != (PacketType::VehicleCustomization as u8) {
            return None;
        }
        // Anti-crash sanitization
        if pkt.chunk_count == 0 || pkt.chunk_count as usize > VEHICLE_CUSTOMIZATION_MAX_CHUNKS {
            return None;
        }
        if pkt.chunk_index >= pkt.chunk_count {
            return None;
        }
        let len = pkt.payload_len as usize;
        if len > VEHICLE_CUSTOMIZATION_CHUNK_SIZE {
            return None;
        }
        // Zero the bytes behind payload_len so the blob never leaks stale data.
        unsafe {
            let base = (&mut pkt.payload as *mut [u8; VEHICLE_CUSTOMIZATION_CHUNK_SIZE]) as *mut u8;
            for i in len..VEHICLE_CUSTOMIZATION_CHUNK_SIZE {
                *base.add(i) = 0;
            }
        }
        Some(pkt)
    }
}

// --------------------------------------------------------------------------
// Server Notice Packet (0x11) - kick / ban information
// --------------------------------------------------------------------------
#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct ServerNoticePacket {
    pub magic: u32,          // 0x504D5254 ("TRMP")
    pub packet_type: u8,     // 0x11 (ServerNotice)
    pub notice_type: u8,     // 1=Kick, 2=Ban
    pub reason_len: u16,     // length of the reason text
    pub duration_seconds: u32, // ban duration (0 = permanent)
    pub reason: [u8; 128],
}

impl ServerNoticePacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        unsafe {
            let ptr = data.as_ptr();
            let dst = &mut pkt as *mut Self as *mut u8;
            std::ptr::copy_nonoverlapping(ptr, dst, Self::SIZE);
        }
        if pkt.magic != MAGIC_HEADER || pkt.packet_type != (PacketType::ServerNotice as u8) {
            return None;
        }
        Some(pkt)
    }

    pub fn reason_str(&self) -> String {
        let len = (self.reason_len as usize).min(128);
        let bytes = &self.reason[..len];
        let end = bytes.iter().position(|&b| b == 0).unwrap_or(len);
        String::from_utf8_lossy(&bytes[..end]).to_string()
    }
}

// --------------------------------------------------------------------------
// Server-Authoritative Dynamic Road Events (0x14, 0x15) & Regional Weather (0x16)
// --------------------------------------------------------------------------
pub const MAX_CUTSCENE_TOKENS_PER_EVENT: usize = 8;
pub const MAX_CUTSCENE_TOKEN_LEN: usize = 32;
pub const MAX_ACTIVE_STORM_CELLS: usize = 8;

pub const ROAD_EVENT_CLASS_ROADWORK: u8   = 0;
pub const ROAD_EVENT_CLASS_BREAKDOWN: u8  = 1;
pub const ROAD_EVENT_CLASS_POLICE_STOP: u8 = 2;
pub const ROAD_EVENT_CLASS_ACCIDENT: u8   = 3;
pub const ROAD_EVENT_CLASS_FULL_DETOUR: u8 = 4;

pub const ROAD_EVENT_STATE_ANNOUNCED: u8  = 0;
pub const ROAD_EVENT_STATE_ACTIVE: u8     = 1;
pub const ROAD_EVENT_STATE_CLEARING: u8   = 2;

pub const ROAD_EVENT_SEVERITY_SHOULDER_ONLY: u8 = 0;
pub const ROAD_EVENT_SEVERITY_SINGLE_LANE: u8   = 1;
pub const ROAD_EVENT_SEVERITY_MULTI_LANE: u8    = 2;
pub const ROAD_EVENT_SEVERITY_FULL_CLOSURE: u8  = 3;

pub const ROAD_EVENT_FLAG_EMERGENCY_LIGHTS: u16 = 1 << 0;
pub const ROAD_EVENT_FLAG_SPEED_LIMIT_50: u16   = 1 << 1;
pub const ROAD_EVENT_FLAG_NCZ_OVERRIDE: u16     = 1 << 2;

pub const ROAD_EVENT_DESPAWN_EXPIRED: u8       = 0;
pub const ROAD_EVENT_DESPAWN_LEFT_AOI: u8      = 1;
pub const ROAD_EVENT_DESPAWN_ADMIN_CLEARED: u8 = 2;
pub const ROAD_EVENT_DESPAWN_SUPERSEDED: u8    = 3;

pub const REGIONAL_WEATHER_FLAG_ACTIVE: u8 = 1 << 0;

/// Validates a NUL-padded ASCII road-event cutscene token strictly against `[a-z0-9_]`
/// (blocking path traversal and SII injection per ROAD_EVENTS_DESIGN.md §8).
pub fn is_valid_cutscene_token_bytes(raw: &[u8; MAX_CUTSCENE_TOKEN_LEN]) -> bool {
    let mut len = 0usize;
    for &b in raw.iter() {
        if b == 0 {
            break;
        }
        let ok = matches!(b, b'a'..=b'z' | b'0'..=b'9' | b'_');
        if !ok {
            return false;
        }
        len += 1;
    }
    len > 0
}

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct RoadEventSyncPacket {
    pub magic: u32,               // 0x504D5254 ("TRMP")
    pub packet_type: u8,          // 0x14 (RoadEventSync)
    pub sequence: u32,
    pub event_uid: u64,
    pub road_node_uid: u64,
    pub world_pos: [f64; 3],
    pub yaw: f32,
    pub blocked_lane_mask: u16,
    pub event_class: u8,          // 0=Roadwork, 1=Breakdown, 2=PoliceStop, 3=Accident, 4=FullDetour
    pub event_state: u8,          // 0=Announced, 1=Active, 2=Clearing
    pub severity: u8,             // 0=ShoulderOnly, 1=SingleLane, 2=MultiLane, 3=FullClosure
    pub token_count: u8,          // 0..=8
    pub spawn_ts_ms: u64,
    pub expire_ts_ms: u64,
    pub warning_distance_m: u16,
    pub flags: u16,               // bit0=emergency_lights, bit1=speed_limit_50, bit2=ncz_override
    pub cutscene_token_list: [[u8; MAX_CUTSCENE_TOKEN_LEN]; MAX_CUTSCENE_TOKENS_PER_EVENT],
}

const _: () = assert!(
    std::mem::size_of::<RoadEventSyncPacket>() == 335,
    "RoadEventSyncPacket layout must match client/include/protocol.hpp (335 bytes)"
);

impl RoadEventSyncPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), &mut pkt as *mut Self as *mut u8, Self::SIZE);
        }
        let magic = pkt.magic;
        let ptype = pkt.packet_type;
        if magic != MAGIC_HEADER || ptype != (PacketType::RoadEventSync as u8) {
            return None;
        }
        let token_count = pkt.token_count as usize;
        let event_class = pkt.event_class;
        let event_state = pkt.event_state;
        let severity = pkt.severity;
        let world_pos = pkt.world_pos;
        let yaw = pkt.yaw;
        if token_count > MAX_CUTSCENE_TOKENS_PER_EVENT
            || event_class > ROAD_EVENT_CLASS_FULL_DETOUR
            || event_state > ROAD_EVENT_STATE_CLEARING
            || severity > ROAD_EVENT_SEVERITY_FULL_CLOSURE
            || !yaw.is_finite()
        {
            return None;
        }
        for coord in world_pos {
            if !coord.is_finite() || coord.abs() > 2_000_000.0 {
                return None;
            }
        }
        let tokens = pkt.cutscene_token_list;
        for tok in tokens.iter().take(token_count) {
            if !is_valid_cutscene_token_bytes(tok) {
                return None;
            }
        }
        Some(pkt)
    }
}

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct RoadEventDespawnPacket {
    pub magic: u32,               // 0x504D5254 ("TRMP")
    pub packet_type: u8,          // 0x15 (RoadEventDespawn)
    pub sequence: u32,
    pub event_uid: u64,
    pub reason: u8,               // 0=Expired, 1=LeftAoi, 2=AdminCleared, 3=Superseded
    pub _reserved: [u8; 3],
}

const _: () = assert!(
    std::mem::size_of::<RoadEventDespawnPacket>() == 21,
    "RoadEventDespawnPacket layout must match client/include/protocol.hpp (21 bytes)"
);

impl RoadEventDespawnPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), &mut pkt as *mut Self as *mut u8, Self::SIZE);
        }
        let magic = pkt.magic;
        let ptype = pkt.packet_type;
        if magic != MAGIC_HEADER || ptype != (PacketType::RoadEventDespawn as u8) {
            return None;
        }
        Some(pkt)
    }
}

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct StormCellNet {
    pub cell_id: u32,
    pub origin_x: f64,
    pub origin_z: f64,
    pub vel_x_mps: f32,
    pub vel_z_mps: f32,
    pub radius_m: f32,
    pub core_radius_m: f32,
    pub peak_intensity: f32,
    pub spawn_epoch_ms: u64,
    pub lifetime_ms: u32,
    pub prng_seed: u32,
}

const _: () = assert!(
    std::mem::size_of::<StormCellNet>() == 56,
    "StormCellNet layout must match client/include/protocol.hpp (56 bytes)"
);

impl StormCellNet {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn zeroed() -> Self {
        Self {
            cell_id: 0,
            origin_x: 0.0,
            origin_z: 0.0,
            vel_x_mps: 0.0,
            vel_z_mps: 0.0,
            radius_m: 0.0,
            core_radius_m: 0.0,
            peak_intensity: 0.0,
            spawn_epoch_ms: 0,
            lifetime_ms: 0,
            prng_seed: 0,
        }
    }

    pub fn is_valid(&self) -> bool {
        let ox = self.origin_x;
        let oz = self.origin_z;
        let vx = self.vel_x_mps;
        let vz = self.vel_z_mps;
        let r = self.radius_m;
        let rc = self.core_radius_m;
        let peak = self.peak_intensity;
        let life = self.lifetime_ms;

        ox.is_finite()
            && oz.is_finite()
            && ox.abs() <= 2_000_000.0
            && oz.abs() <= 2_000_000.0
            && vx.is_finite()
            && vz.is_finite()
            && vx.abs() <= 500.0
            && vz.abs() <= 500.0
            && r.is_finite()
            && rc.is_finite()
            && r > 0.0
            && rc > 0.0
            && rc <= r
            && peak.is_finite()
            && (0.0..=1.0).contains(&peak)
            && life > 0
    }
}

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct RegionalWeatherSyncPacket {
    pub magic: u32,               // 0x504D5254 ("TRMP")
    pub packet_type: u8,          // 0x16 (RegionalWeatherSync)
    pub sequence: u32,
    pub server_epoch_ms: u64,
    pub ambient_temp_c: i8,
    pub cell_count: u8,           // 0..=8
    pub wet_grip_floor: u8,       // minimum grip % (default 68)
    pub flags: u8,                // bit 0 = regional_weather_active
    pub cells: [StormCellNet; MAX_ACTIVE_STORM_CELLS],
}

const _: () = assert!(
    std::mem::size_of::<RegionalWeatherSyncPacket>() == 469,
    "RegionalWeatherSyncPacket layout must match client/include/protocol.hpp (469 bytes)"
);

impl RegionalWeatherSyncPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), &mut pkt as *mut Self as *mut u8, Self::SIZE);
        }
        let magic = pkt.magic;
        let ptype = pkt.packet_type;
        if magic != MAGIC_HEADER || ptype != (PacketType::RegionalWeatherSync as u8) {
            return None;
        }
        let cell_count = pkt.cell_count as usize;
        let wet_grip_floor = pkt.wet_grip_floor;
        if cell_count > MAX_ACTIVE_STORM_CELLS || wet_grip_floor > 100 {
            return None;
        }
        let cells = pkt.cells;
        for cell in cells.iter().take(cell_count) {
            if !cell.is_valid() {
                return None;
            }
        }
        Some(pkt)
    }
}

// --------------------------------------------------------------------------
// Live Directory Query (0x17) & Response (0x18) — Live Map & Server Status
// --------------------------------------------------------------------------
/// Maximum wire byte length of a `LiveDirectoryResponse (0x18)` UDP datagram
/// (5-byte TRMP header + compact UTF-8 JSON payload).
pub const LIVE_DIRECTORY_MAX_UDP_BYTES: usize = 12_000;
/// Fixed 5-byte TRMP packet header length (`[MAGIC_HEADER LE][packet_type]`).
pub const LIVE_DIRECTORY_HEADER_LEN: usize = 5;

#[repr(C, packed)]
#[derive(Debug, Clone, Copy)]
pub struct LiveDirectoryQueryPacket {
    pub magic: u32,        // 0x504D5254 ("TRMP")
    pub packet_type: u8,   // 0x17 (LiveDirectoryQuery)
    pub sequence: u32,
    pub timestamp_ms: u64,
}

const _: () = assert!(
    std::mem::size_of::<LiveDirectoryQueryPacket>() == 17,
    "LiveDirectoryQueryPacket layout must be exactly 17 bytes"
);

impl LiveDirectoryQueryPacket {
    pub const SIZE: usize = std::mem::size_of::<Self>();

    pub fn new(sequence: u32, timestamp_ms: u64) -> Self {
        Self {
            magic: MAGIC_HEADER,
            packet_type: PacketType::LiveDirectoryQuery as u8,
            sequence,
            timestamp_ms,
        }
    }

    pub fn to_bytes(&self) -> [u8; Self::SIZE] {
        let mut bytes = [0u8; Self::SIZE];
        let ptr = self as *const Self as *const u8;
        unsafe {
            std::ptr::copy_nonoverlapping(ptr, bytes.as_mut_ptr(), Self::SIZE);
        }
        bytes
    }

    pub fn from_bytes(data: &[u8]) -> Option<Self> {
        if data.len() < Self::SIZE {
            return None;
        }
        let mut pkt: Self = unsafe { std::mem::zeroed() };
        let ptr = &mut pkt as *mut Self as *mut u8;
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), ptr, Self::SIZE);
        }
        let magic = pkt.magic;
        let ptype = pkt.packet_type;
        if magic != MAGIC_HEADER || ptype != (PacketType::LiveDirectoryQuery as u8) {
            return None;
        }
        Some(pkt)
    }
}

/// Maps `WorldStateSyncPacket.weather_id` (`0..=3`) to its LiveDirectory JSON label.
pub fn weather_id_to_label(weather_id: u8) -> &'static str {
    match weather_id {
        0 => "clear",
        1 => "cloudy",
        2 => "rain",
        3 => "storm",
        _ => "clear",
    }
}

/// Maps `ROAD_EVENT_CLASS_*` (`0..=4`) to its compact LiveDirectory JSON `kind` label.
pub fn road_event_class_to_kind(event_class: u8) -> &'static str {
    match event_class {
        ROAD_EVENT_CLASS_ROADWORK => "roadwork",
        ROAD_EVENT_CLASS_BREAKDOWN => "breakdown",
        ROAD_EVENT_CLASS_POLICE_STOP => "police",
        ROAD_EVENT_CLASS_ACCIDENT => "accident",
        ROAD_EVENT_CLASS_FULL_DETOUR => "detour",
        _ => "roadwork",
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct LiveDirectoryPlayer {
    pub id: u32,
    pub name: String,
    pub x: f64,
    pub z: f64,
    pub yaw: f32,
    pub speed: u16,
    pub ncz: bool,
}

#[derive(Debug, Clone, PartialEq)]
pub struct LiveDirectoryEvent {
    pub id: u64,
    pub kind: String,
    pub x: f64,
    pub z: f64,
    pub ttl: u32,
}

#[derive(Debug, Clone, PartialEq)]
pub struct LiveDirectorySnapshot {
    pub name: String,
    pub version: String,
    pub players_online: usize,
    pub max_players: usize,
    pub ai_traffic: bool,
    pub speed_limit_kph: u16,
    pub game_time_minutes: u32,
    pub weather: String,
    pub weather_id: u8,
    pub rain: f32,
    pub players: Vec<LiveDirectoryPlayer>,
    pub events: Vec<LiveDirectoryEvent>,
}

fn push_json_escaped(out: &mut String, s: &str) {
    out.push('"');
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\x08' => out.push_str("\\b"),
            '\x0c' => out.push_str("\\f"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                use std::fmt::Write as _;
                let _ = write!(out, "\\u{:04x}", c as u32);
            }
            c => out.push(c),
        }
    }
    out.push('"');
}

#[inline]
fn clean_f64_1dec(v: f64) -> f64 {
    if !v.is_finite() {
        return 0.0;
    }
    let rounded = (v * 10.0).round() / 10.0;
    if rounded == 0.0 { 0.0 } else { rounded }
}

#[inline]
fn clean_f32_2dec(v: f32) -> f32 {
    if !v.is_finite() {
        return 0.0;
    }
    let rounded = (v * 100.0).round() / 100.0;
    if rounded == 0.0 { 0.0 } else { rounded }
}

fn push_rain_value(out: &mut String, rain: f32) {
    use std::fmt::Write as _;
    let clamped = if rain.is_finite() {
        rain.clamp(0.0, 1.0)
    } else {
        0.0
    };
    let r = clean_f32_2dec(clamped);
    let tenths = (r * 10.0).round();
    if (r * 10.0 - tenths).abs() < 1e-4 {
        let _ = write!(out, "{:.1}", tenths / 10.0);
    } else {
        let _ = write!(out, "{:.2}", r);
    }
}

fn format_player_json(p: &LiveDirectoryPlayer) -> String {
    use std::fmt::Write as _;
    let mut s = String::with_capacity(96);
    let _ = write!(s, "{{\"id\":{},\"name\":", p.id);
    push_json_escaped(&mut s, &p.name);
    let _ = write!(
        s,
        ",\"x\":{:.1},\"z\":{:.1},\"yaw\":{:.2},\"speed\":{},\"ncz\":{}}}",
        clean_f64_1dec(p.x),
        clean_f64_1dec(p.z),
        clean_f32_2dec(p.yaw),
        p.speed,
        if p.ncz { "true" } else { "false" }
    );
    s
}

fn format_event_json(ev: &LiveDirectoryEvent) -> String {
    use std::fmt::Write as _;
    let mut s = String::with_capacity(80);
    let _ = write!(s, "{{\"id\":{},\"kind\":", ev.id);
    push_json_escaped(&mut s, &ev.kind);
    let _ = write!(
        s,
        ",\"x\":{:.1},\"z\":{:.1},\"ttl\":{}}}",
        clean_f64_1dec(ev.x),
        clean_f64_1dec(ev.z),
        ev.ttl
    );
    s
}

impl LiveDirectorySnapshot {
    /// Serializes the snapshot to compact UTF-8 JSON, safely bounded to `max_bytes`.
    ///
    /// If the full player list would exceed `max_bytes`, the `players` array is truncated
    /// cleanly at entry boundaries while preserving the exact `players_online` total and
    /// producing guaranteed valid JSON.
    pub fn to_json_bounded(&self, max_bytes: usize) -> String {
        use std::fmt::Write as _;

        let mut prefix = String::with_capacity(256);
        prefix.push_str("{\"name\":");
        push_json_escaped(&mut prefix, &self.name);
        prefix.push_str(",\"version\":");
        push_json_escaped(&mut prefix, &self.version);
        let _ = write!(
            prefix,
            ",\"players_online\":{},\"max_players\":{},\"ai_traffic\":{},\"speed_limit_kph\":{},\"game_time_minutes\":{},\"weather\":",
            self.players_online,
            self.max_players,
            if self.ai_traffic { "true" } else { "false" },
            self.speed_limit_kph,
            self.game_time_minutes
        );
        push_json_escaped(&mut prefix, &self.weather);
        let _ = write!(prefix, ",\"weather_id\":{},\"rain\":", self.weather_id);
        push_rain_value(&mut prefix, self.rain);
        prefix.push_str(",\"players\":[");

        let events_open = "],\"events\":[";
        let events_close = "]}";
        let fixed_len = prefix.len() + events_open.len() + events_close.len();

        // Build bounded events block first (max 32 active road events -> small footprint)
        let mut events_body = String::new();
        let events_budget = max_bytes.saturating_sub(fixed_len);
        for ev in &self.events {
            let entry = format_event_json(ev);
            let sep = usize::from(!events_body.is_empty());
            if events_body.len() + sep + entry.len() > events_budget {
                break;
            }
            if sep == 1 {
                events_body.push(',');
            }
            events_body.push_str(&entry);
        }

        let player_budget = max_bytes.saturating_sub(fixed_len + events_body.len());
        let mut out = String::with_capacity(
            (fixed_len + events_body.len() + self.players.len().saturating_mul(88))
                .min(max_bytes.max(fixed_len)),
        );
        out.push_str(&prefix);

        let mut players_written_bytes = 0usize;
        for p in &self.players {
            let entry = format_player_json(p);
            let sep = usize::from(players_written_bytes > 0);
            if players_written_bytes + sep + entry.len() > player_budget {
                break;
            }
            if sep == 1 {
                out.push(',');
            }
            out.push_str(&entry);
            players_written_bytes += sep + entry.len();
        }

        out.push_str(events_open);
        out.push_str(&events_body);
        out.push_str(events_close);
        out
    }

    /// Serializes to a framed `LiveDirectoryResponse (0x18)` UDP datagram:
    /// `[MAGIC_HEADER LE (4B)][0x18 (1B)][compact UTF-8 JSON]`, capped at
    /// `LIVE_DIRECTORY_MAX_UDP_BYTES` (12,000 bytes).
    pub fn to_packet_bytes(&self) -> Vec<u8> {
        self.to_packet_bytes_bounded(LIVE_DIRECTORY_MAX_UDP_BYTES)
    }

    /// Serializes to a framed `LiveDirectoryResponse (0x18)` UDP datagram capped at `max_udp_bytes`.
    pub fn to_packet_bytes_bounded(&self, max_udp_bytes: usize) -> Vec<u8> {
        let max_json_bytes = max_udp_bytes.saturating_sub(LIVE_DIRECTORY_HEADER_LEN);
        let json = self.to_json_bounded(max_json_bytes);
        let mut buf = Vec::with_capacity(LIVE_DIRECTORY_HEADER_LEN + json.len());
        buf.extend_from_slice(&MAGIC_HEADER.to_le_bytes());
        buf.push(PacketType::LiveDirectoryResponse as u8);
        buf.extend_from_slice(json.as_bytes());
        buf
    }
}

/// Validates a `LiveDirectoryResponse (0x18)` UDP datagram header and returns its UTF-8 JSON payload.
pub fn parse_live_directory_response_packet(data: &[u8]) -> Option<&str> {
    if data.len() <= LIVE_DIRECTORY_HEADER_LEN {
        return None;
    }
    let magic = u32::from_le_bytes(data[0..4].try_into().ok()?);
    if magic != MAGIC_HEADER || data[4] != (PacketType::LiveDirectoryResponse as u8) {
        return None;
    }
    let json = std::str::from_utf8(&data[LIVE_DIRECTORY_HEADER_LEN..]).ok()?;
    let trimmed = json.trim();
    if trimmed.starts_with('{') && trimmed.ends_with('}') {
        Some(json)
    } else {
        None
    }
}

/// Extracts the underlying driver username by stripping any leading custom tag like "[TRMP] Driver" -> "Driver"./// If no brackets exist or the name is only a tag, returns the trimmed original string.
pub fn extract_base_username(full_name: &str) -> &str {
    let mut curr = full_name.trim();
    while curr.starts_with('[') {
        if let Some(close_idx) = curr.find(']') {
            let after = curr[close_idx + 1..].trim();
            if !after.is_empty() {
                curr = after;
            } else {
                break;
            }
        } else {
            break;
        }
    }
    curr
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_packet_type_voice_data() {
        assert_eq!(PacketType::VoiceData as u8, 0x0A);
        assert_eq!(PacketType::from(0x0A), PacketType::VoiceData);
    }

    #[test]
    fn test_voice_packet_size() {
        assert_eq!(VoicePacket::SIZE, 975);
        assert_eq!(std::mem::size_of::<VoicePacket>(), 975);
    }

    #[test]
    fn test_voice_packet_roundtrip() {
        let mut payload = [0u8; 960];
        for i in 0..960 {
            payload[i] = (i % 256) as u8;
        }

        let pkt = VoicePacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::VoiceData as u8,
            sender_id: 42,
            sequence: 1001,
            data_len: 960,
            audio_payload: payload,
        };

        let bytes = pkt.to_bytes();
        assert_eq!(bytes.len(), 975);

        let parsed = VoicePacket::from_bytes(&bytes).expect("Should deserialize VoicePacket successfully");
        let magic = parsed.magic;
        let ptype = parsed.packet_type;
        let sender_id = parsed.sender_id;
        let sequence = parsed.sequence;
        let data_len = parsed.data_len;
        let payload = parsed.audio_payload;

        assert_eq!(magic, MAGIC_HEADER);
        assert_eq!(ptype, 0x0A);
        assert_eq!(sender_id, 42);
        assert_eq!(sequence, 1001);
        assert_eq!(data_len, 960);
        assert_eq!(payload, payload);
    }

    #[test]
    fn test_voice_packet_invalid_magic() {
        let pkt = VoicePacket {
            magic: 0xDEADBEEF,
            packet_type: PacketType::VoiceData as u8,
            sender_id: 1,
            sequence: 1,
            data_len: 10,
            audio_payload: [0u8; 960],
        };
        let bytes = pkt.to_bytes();
        assert!(VoicePacket::from_bytes(&bytes).is_none());
    }

    #[test]
    fn test_voice_packet_truncated() {
        let bytes = [0u8; 14]; // Less than 15 bytes header
        assert!(VoicePacket::from_bytes(&bytes).is_none());
    }

    #[test]
    fn test_admin_command_packet_size_and_roundtrip() {
        assert_eq!(PacketType::AdminCommand as u8, 0x0B);
        assert_eq!(PacketType::from(0x0B), PacketType::AdminCommand);
        assert_eq!(AdminCommandPacket::SIZE, 94);
        assert_eq!(std::mem::size_of::<AdminCommandPacket>(), 94);

        let admin_pkt = AdminCommandPacket::new(
            76561198000000001u64,
            AdminAction::Ban,
            76561198000000099u64,
            42,
            86400 * 7,
            "Ters yon ve kafa kafaya carpisma",
        );

        let bytes = admin_pkt.to_bytes();
        assert_eq!(bytes.len(), 94);

        let deserialized = AdminCommandPacket::from_bytes(&bytes).expect("Should deserialize AdminCommandPacket");
        let magic = deserialized.magic;
        let ptype = deserialized.packet_type;
        let admin_steam_id = deserialized.admin_steam_id;
        let action_type = deserialized.action_type;
        let target_steam_id = deserialized.target_steam_id;
        let target_player_id = deserialized.target_player_id;
        let duration_seconds = deserialized.duration_seconds;

        assert_eq!(magic, MAGIC_HEADER);
        assert_eq!(ptype, 0x0B);
        assert_eq!(admin_steam_id, 76561198000000001u64);
        assert_eq!(action_type, AdminAction::Ban as u8);
        assert_eq!(target_steam_id, 76561198000000099u64);
        assert_eq!(target_player_id, 42);
        assert_eq!(duration_seconds, 86400 * 7);
        assert_eq!(deserialized.reason_str(), "Ters yon ve kafa kafaya carpisma");
    }

    #[test]
    fn test_admin_command_invalid_magic_or_truncated() {
        let bytes = [0u8; 93]; // Less than 94 bytes
        assert!(AdminCommandPacket::from_bytes(&bytes).is_none());

        let mut pkt = AdminCommandPacket::new(1, AdminAction::Kick, 2, 3, 0, "test");
        pkt.magic = 0x12345678;
        let b = pkt.to_bytes();
        assert!(AdminCommandPacket::from_bytes(&b).is_none());
    }

    #[test]
    fn test_world_state_and_ai_traffic_packets() {
        assert_eq!(PacketType::WorldStateSync as u8, 0x0C);
        assert_eq!(PacketType::AiTrafficSync as u8, 0x0D);
        assert_eq!(WorldStateSyncPacket::SIZE, 28);
        assert_eq!(AiTrafficVehicleEntry::SIZE, 38);
        assert_eq!(AiTrafficSyncPacket::SIZE, 618);

        let ws = WorldStateSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::WorldStateSync as u8,
            server_tick: 120,
            game_time_minutes: 840, // 14:00
            time_scale: 6.0,
            weather_id: 2, // Rain
            rain_intensity: 0.75,
            fog_intensity: 0.25,
            temperature_c: 16,
            ai_traffic_enabled: 1,
        };
        let ws_bytes = ws.to_bytes();
        let ws_parsed = WorldStateSyncPacket::from_bytes(&ws_bytes).expect("Should parse WorldStateSyncPacket");
        let gtime = ws_parsed.game_time_minutes;
        let wid = ws_parsed.weather_id;
        let rain = ws_parsed.rain_intensity;
        assert_eq!(gtime, 840);
        assert_eq!(wid, 2);
        assert!((rain - 0.75).abs() < 1e-5);

        let mut vehicles: [AiTrafficVehicleEntry; MAX_AI_TRAFFIC_PER_PACKET] = unsafe { std::mem::zeroed() };
        vehicles[0] = AiTrafficVehicleEntry {
            ai_id: 900_001,
            vehicle_type: 1,
            flags: 1,
            pos_x: 12500.0,
            pos_y: 45.0,
            pos_z: -38850.0,
            heading: 90.0,
            speed_kph: 80.0,
        };
        let ai_pkt = AiTrafficSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::AiTrafficSync as u8,
            server_tick: 120,
            count: 1,
            vehicles,
        };
        let ai_bytes = ai_pkt.to_bytes();
        let ai_parsed = AiTrafficSyncPacket::from_bytes(&ai_bytes[..10 + 38]).expect("Should parse truncated/compact AiTrafficSyncPacket");
        assert_eq!(ai_parsed.count, 1);
        let aid = ai_parsed.vehicles[0].ai_id;
        let ax = ai_parsed.vehicles[0].pos_x;
        assert_eq!(aid, 900_001);
        assert!((ax - 12500.0).abs() < 1e-5);
    }

    #[test]
    fn test_handshake_request_roundtrip_and_compat() {
        let req = HandshakeRequest {
            protocol_version: 1,
            player_name: "YAGOME".to_string(),
            steam_id: 76561198888313060,
            session_ticket: "TRMP-V3-RUST-TICKET-TEST-12345".to_string(),
        };

        let bytes = req.serialize();
        assert_eq!(bytes.len(), 175);

        let parsed = HandshakeRequest::deserialize(&bytes).expect("Should deserialize full handshake request");
        assert_eq!(parsed.protocol_version, 1);
        assert_eq!(parsed.player_name, "YAGOME");
        assert_eq!(parsed.steam_id, 76561198888313060);
        assert_eq!(parsed.session_ticket, "TRMP-V3-RUST-TICKET-TEST-12345");

        // Backward compatibility with legacy 47-byte handshake (bots/tests)
        let legacy_bytes = &bytes[..47];
        let legacy_parsed = HandshakeRequest::deserialize(legacy_bytes).expect("Should deserialize legacy 47-byte handshake");
        assert_eq!(legacy_parsed.protocol_version, 1);
        assert_eq!(legacy_parsed.player_name, "YAGOME");
        assert_eq!(legacy_parsed.steam_id, 76561198888313060);
        assert_eq!(legacy_parsed.session_ticket, "");
    }

    #[test]
    fn test_player_tuning_packet_roundtrip_and_anticrash() {
        assert_eq!(PacketType::PlayerTuning as u8, 0x0E);
        assert_eq!(PacketType::from(0x0E), PacketType::PlayerTuning);
        assert_eq!(PlayerTuningPacket::SIZE, 159);

        let mut brand = [0u8; 16];
        brand[..6].copy_from_slice(b"scania");

        let mut accs = [0u32; MAX_TUNING_ACCESSORIES];
        accs[0] = 101; // Bullbar
        accs[1] = 205; // Roof Light Bar

        let pkt = PlayerTuningPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::PlayerTuning as u8,
            player_id: 42,
            chassis_type: 2, // 6x4
            cabin_type: 1,   // Highline
            color_r: 220,
            color_g: 38,
            color_b: 38,
            accessory_count: 2,
            accessory_ids: accs,
            truck_brand: brand,
        };

        let bytes = pkt.to_bytes();
        let parsed = PlayerTuningPacket::from_bytes(&bytes).expect("Should deserialize tuning packet");
        let pid = parsed.player_id;
        let ctype = parsed.chassis_type;
        let cabtype = parsed.cabin_type;
        let r = parsed.color_r;
        let g = parsed.color_g;
        let b = parsed.color_b;
        let acount = parsed.accessory_count;
        let a0 = parsed.accessory_ids[0];
        let a1 = parsed.accessory_ids[1];
        let brand_slice = parsed.truck_brand;

        assert_eq!(pid, 42);
        assert_eq!(ctype, 2);
        assert_eq!(cabtype, 1);
        assert_eq!(r, 220);
        assert_eq!(g, 38);
        assert_eq!(b, 38);
        assert_eq!(acount, 2);
        assert_eq!(a0, 101);
        assert_eq!(a1, 205);
        assert_eq!(&brand_slice[..6], b"scania");
    }

    #[test]
    fn test_world_state_query_packet() {
        assert_eq!(PacketType::WorldStateQuery as u8, 0x0F);
        assert_eq!(PacketType::from(0x0F), PacketType::WorldStateQuery);
        assert_eq!(WorldStateQueryPacket::SIZE, 17);
        assert_eq!(std::mem::size_of::<WorldStateQueryPacket>(), 17);

        let pkt = WorldStateQueryPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::WorldStateQuery as u8,
            sequence: 7,
            timestamp_ms: 1_700_000_000_000,
        };

        let bytes = pkt.to_bytes();
        assert_eq!(bytes.len(), 17);
        assert_eq!(&bytes[0..4], b"TRMP");
        assert_eq!(bytes[4], 0x0F);

        let parsed = WorldStateQueryPacket::from_bytes(&bytes).expect("Should parse WorldStateQueryPacket");
        let magic = parsed.magic;
        let ptype = parsed.packet_type;
        let sequence = parsed.sequence;
        let timestamp = parsed.timestamp_ms;
        assert_eq!(magic, MAGIC_HEADER);
        assert_eq!(ptype, 0x0F);
        assert_eq!(sequence, 7);
        assert_eq!(timestamp, 1_700_000_000_000);

        // Wrong magic must be rejected
        let mut bad = pkt;
        bad.magic = 0xDEADBEEF;
        assert!(WorldStateQueryPacket::from_bytes(&bad.to_bytes()).is_none());

        // Wrong packet type must be rejected
        let mut bad_type = pkt;
        bad_type.packet_type = PacketType::WorldStateSync as u8;
        assert!(WorldStateQueryPacket::from_bytes(&bad_type.to_bytes()).is_none());

        // Truncated buffer must be rejected
        assert!(WorldStateQueryPacket::from_bytes(&bytes[..16]).is_none());
    }

    #[test]
    fn test_extract_base_username() {
        assert_eq!(extract_base_username("[TRMP] Demir"), "Demir");
        assert_eq!(extract_base_username("[KAPLAN] YAGOME"), "YAGOME");
        assert_eq!(extract_base_username("  [TR]   [VTC]  Ahmet  "), "Ahmet");
        assert_eq!(extract_base_username("Mehmet"), "Mehmet");
        assert_eq!(extract_base_username("[SOLO]"), "[SOLO]");
        assert_eq!(extract_base_username(""), "");
    }

    #[test]
    fn test_road_event_sync_packet_size_roundtrip_and_sanitization() {
        assert_eq!(PacketType::RoadEventSync as u8, 0x14);
        assert_eq!(PacketType::from(0x14), PacketType::RoadEventSync);
        assert_eq!(RoadEventSyncPacket::SIZE, 335);
        assert_eq!(std::mem::size_of::<RoadEventSyncPacket>(), 335);

        let mut tokens = [[0u8; MAX_CUTSCENE_TOKEN_LEN]; MAX_CUTSCENE_TOKENS_PER_EVENT];
        tokens[0][..18].copy_from_slice(b"trmp_cones_merge_r");
        tokens[1][..16].copy_from_slice(b"trmp_arrow_board");

        let pkt = RoadEventSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::RoadEventSync as u8,
            sequence: 42,
            event_uid: 1001,
            road_node_uid: 0x1234_5678_9ABC_DEF0,
            world_pos: [12500.5, 45.25, -38850.75],
            yaw: 1.5707963,
            blocked_lane_mask: 0x0041,
            event_class: ROAD_EVENT_CLASS_ROADWORK,
            event_state: ROAD_EVENT_STATE_ACTIVE,
            severity: ROAD_EVENT_SEVERITY_SINGLE_LANE,
            token_count: 2,
            spawn_ts_ms: 10_000,
            expire_ts_ms: 610_000,
            warning_distance_m: 800,
            flags: ROAD_EVENT_FLAG_EMERGENCY_LIGHTS | ROAD_EVENT_FLAG_SPEED_LIMIT_50,
            cutscene_token_list: tokens,
        };

        let bytes = pkt.to_bytes();
        assert_eq!(bytes.len(), 335);
        assert_eq!(&bytes[0..4], b"TRMP");
        assert_eq!(bytes[4], 0x14);

        let parsed = RoadEventSyncPacket::from_bytes(&bytes).expect("valid 0x14 must parse");
        let uid = parsed.event_uid;
        let node = parsed.road_node_uid;
        let pos = parsed.world_pos;
        let mask = parsed.blocked_lane_mask;
        let tok_cnt = parsed.token_count;
        let warn = parsed.warning_distance_m;
        assert_eq!(uid, 1001);
        assert_eq!(node, 0x1234_5678_9ABC_DEF0);
        assert!((pos[0] - 12500.5).abs() < 1e-6);
        assert!((pos[2] - (-38850.75)).abs() < 1e-6);
        assert_eq!(mask, 0x0041);
        assert_eq!(tok_cnt, 2);
        assert_eq!(warn, 800);

        // Truncated rejected
        assert!(RoadEventSyncPacket::from_bytes(&bytes[..334]).is_none());

        // Bad magic rejected
        let mut bad_magic = pkt;
        bad_magic.magic = 0xBAD0_C0DE;
        assert!(RoadEventSyncPacket::from_bytes(&bad_magic.to_bytes()).is_none());

        // token_count > 8 rejected
        let mut bad_cnt = pkt;
        bad_cnt.token_count = 9;
        assert!(RoadEventSyncPacket::from_bytes(&bad_cnt.to_bytes()).is_none());

        // Path traversal / injection token rejected
        let mut bad_tok = pkt;
        bad_tok.cutscene_token_list[0][..10].copy_from_slice(b"../evil.si");
        assert!(RoadEventSyncPacket::from_bytes(&bad_tok.to_bytes()).is_none());

        // Out-of-bounds or NaN world_pos rejected
        let mut bad_pos = pkt;
        bad_pos.world_pos[0] = 2_500_000.0;
        assert!(RoadEventSyncPacket::from_bytes(&bad_pos.to_bytes()).is_none());
        bad_pos.world_pos[0] = f64::NAN;
        assert!(RoadEventSyncPacket::from_bytes(&bad_pos.to_bytes()).is_none());
    }

    #[test]
    fn test_road_event_despawn_packet_size_and_roundtrip() {
        assert_eq!(PacketType::RoadEventDespawn as u8, 0x15);
        assert_eq!(PacketType::from(0x15), PacketType::RoadEventDespawn);
        assert_eq!(RoadEventDespawnPacket::SIZE, 21);
        assert_eq!(std::mem::size_of::<RoadEventDespawnPacket>(), 21);

        let pkt = RoadEventDespawnPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::RoadEventDespawn as u8,
            sequence: 99,
            event_uid: 7777,
            reason: ROAD_EVENT_DESPAWN_LEFT_AOI,
            _reserved: [0; 3],
        };
        let bytes = pkt.to_bytes();
        assert_eq!(bytes.len(), 21);
        let parsed = RoadEventDespawnPacket::from_bytes(&bytes).expect("valid 0x15 must parse");
        let uid = parsed.event_uid;
        let reason = parsed.reason;
        let seq = parsed.sequence;
        assert_eq!(uid, 7777);
        assert_eq!(reason, ROAD_EVENT_DESPAWN_LEFT_AOI);
        assert_eq!(seq, 99);

        assert!(RoadEventDespawnPacket::from_bytes(&bytes[..20]).is_none());
        let mut bad = pkt;
        bad.packet_type = 0x14;
        assert!(RoadEventDespawnPacket::from_bytes(&bad.to_bytes()).is_none());
    }

    #[test]
    fn test_regional_weather_sync_packet_size_roundtrip_and_sanitization() {
        assert_eq!(PacketType::RegionalWeatherSync as u8, 0x16);
        assert_eq!(PacketType::from(0x16), PacketType::RegionalWeatherSync);
        assert_eq!(StormCellNet::SIZE, 56);
        assert_eq!(std::mem::size_of::<StormCellNet>(), 56);
        assert_eq!(RegionalWeatherSyncPacket::SIZE, 469);
        assert_eq!(std::mem::size_of::<RegionalWeatherSyncPacket>(), 469);

        let mut cells = [StormCellNet::zeroed(); MAX_ACTIVE_STORM_CELLS];
        cells[0] = StormCellNet {
            cell_id: 1,
            origin_x: 12000.0,
            origin_z: -38000.0,
            vel_x_mps: 8.5,
            vel_z_mps: -3.2,
            radius_m: 15000.0,
            core_radius_m: 6000.0,
            peak_intensity: 0.9,
            spawn_epoch_ms: 50_000,
            lifetime_ms: 900_000,
            prng_seed: 0xCAFE_BABE,
        };

        let pkt = RegionalWeatherSyncPacket {
            magic: MAGIC_HEADER,
            packet_type: PacketType::RegionalWeatherSync as u8,
            sequence: 12,
            server_epoch_ms: 120_000,
            ambient_temp_c: 14,
            cell_count: 1,
            wet_grip_floor: 68,
            flags: REGIONAL_WEATHER_FLAG_ACTIVE,
            cells,
        };
        let bytes = pkt.to_bytes();
        assert_eq!(bytes.len(), 469);
        let parsed = RegionalWeatherSyncPacket::from_bytes(&bytes).expect("valid 0x16 must parse");
        let epoch = parsed.server_epoch_ms;
        let cnt = parsed.cell_count;
        let c0_id = parsed.cells[0].cell_id;
        let c0_ox = parsed.cells[0].origin_x;
        assert_eq!(epoch, 120_000);
        assert_eq!(cnt, 1);
        assert_eq!(c0_id, 1);
        assert!((c0_ox - 12000.0).abs() < 1e-6);

        // Truncated rejected
        assert!(RegionalWeatherSyncPacket::from_bytes(&bytes[..468]).is_none());

        // cell_count > 8 rejected
        let mut bad_cnt = pkt;
        bad_cnt.cell_count = 9;
        assert!(RegionalWeatherSyncPacket::from_bytes(&bad_cnt.to_bytes()).is_none());

        // core_radius > radius rejected
        let mut bad_rad = pkt;
        bad_rad.cells[0].core_radius_m = 16000.0;
        assert!(RegionalWeatherSyncPacket::from_bytes(&bad_rad.to_bytes()).is_none());

        // radius <= 0 rejected
        let mut zero_rad = pkt;
        zero_rad.cells[0].radius_m = 0.0;
        assert!(RegionalWeatherSyncPacket::from_bytes(&zero_rad.to_bytes()).is_none());
    }

    /// Minimal structural JSON validator used in tests (no external `serde_json` dependency).
    fn is_structurally_valid_json_object(json: &str) -> bool {
        let bytes = json.as_bytes();
        if bytes.first() != Some(&b'{') || bytes.last() != Some(&b'}') {
            return false;
        }
        let mut stack: Vec<u8> = Vec::new();
        let mut in_str = false;
        let mut escape = false;
        for &b in bytes {
            if in_str {
                if escape {
                    escape = false;
                } else if b == b'\\' {
                    escape = true;
                } else if b == b'"' {
                    in_str = false;
                } else if b < 0x20 {
                    // Unescaped control characters are invalid in JSON strings.
                    return false;
                }
                continue;
            }
            match b {
                b'"' => in_str = true,
                b'{' => stack.push(b'}'),
                b'[' => stack.push(b']'),
                b'}' | b']' => {
                    if stack.pop() != Some(b) {
                        return false;
                    }
                }
                _ => {}
            }
        }
        !in_str && !escape && stack.is_empty()
    }

    #[test]
    fn test_live_directory_query_packet_size_and_roundtrip() {
        assert_eq!(PacketType::LiveDirectoryQuery as u8, 0x17);
        assert_eq!(PacketType::from(0x17), PacketType::LiveDirectoryQuery);
        assert_eq!(PacketType::LiveDirectoryResponse as u8, 0x18);
        assert_eq!(PacketType::from(0x18), PacketType::LiveDirectoryResponse);
        assert_eq!(LiveDirectoryQueryPacket::SIZE, 17);
        assert_eq!(std::mem::size_of::<LiveDirectoryQueryPacket>(), 17);

        let pkt = LiveDirectoryQueryPacket::new(99, 1_710_000_000_123);
        let bytes = pkt.to_bytes();
        assert_eq!(bytes.len(), 17);
        assert_eq!(&bytes[0..4], b"TRMP");
        assert_eq!(bytes[4], 0x17);

        let parsed = LiveDirectoryQueryPacket::from_bytes(&bytes)
            .expect("valid LiveDirectoryQueryPacket must deserialize");
        let magic = parsed.magic;
        let ptype = parsed.packet_type;
        let seq = parsed.sequence;
        let ts = parsed.timestamp_ms;
        assert_eq!(magic, MAGIC_HEADER);
        assert_eq!(ptype, 0x17);
        assert_eq!(seq, 99);
        assert_eq!(ts, 1_710_000_000_123);

        // Truncated rejected
        assert!(LiveDirectoryQueryPacket::from_bytes(&bytes[..16]).is_none());

        // Bad magic rejected
        let mut bad_magic = pkt;
        bad_magic.magic = 0xDEADBEEF;
        assert!(LiveDirectoryQueryPacket::from_bytes(&bad_magic.to_bytes()).is_none());

        // Wrong packet type rejected
        let mut bad_type = pkt;
        bad_type.packet_type = PacketType::WorldStateQuery as u8;
        assert!(LiveDirectoryQueryPacket::from_bytes(&bad_type.to_bytes()).is_none());
    }

    #[test]
    fn test_live_directory_snapshot_json_contract_and_escaping() {
        assert_eq!(weather_id_to_label(0), "clear");
        assert_eq!(weather_id_to_label(1), "cloudy");
        assert_eq!(weather_id_to_label(2), "rain");
        assert_eq!(weather_id_to_label(3), "storm");
        assert_eq!(weather_id_to_label(99), "clear");

        assert_eq!(road_event_class_to_kind(ROAD_EVENT_CLASS_ROADWORK), "roadwork");
        assert_eq!(road_event_class_to_kind(ROAD_EVENT_CLASS_BREAKDOWN), "breakdown");
        assert_eq!(road_event_class_to_kind(ROAD_EVENT_CLASS_POLICE_STOP), "police");
        assert_eq!(road_event_class_to_kind(ROAD_EVENT_CLASS_ACCIDENT), "accident");
        assert_eq!(road_event_class_to_kind(ROAD_EVENT_CLASS_FULL_DETOUR), "detour");

        let snapshot = LiveDirectorySnapshot {
            name: "TruckRoad Europe 1".to_string(),
            version: "v0.3.13".to_string(),
            players_online: 2,
            max_players: 128,
            ai_traffic: true,
            speed_limit_kph: 130,
            game_time_minutes: 750,
            weather: "clear".to_string(),
            weather_id: 0,
            rain: 0.0,
            players: vec![
                LiveDirectoryPlayer {
                    id: 1,
                    name: "Driver1".to_string(),
                    x: -1234.54,
                    z: 5678.89,
                    yaw: 1.5708,
                    speed: 85,
                    ncz: false,
                },
                LiveDirectoryPlayer {
                    id: 2,
                    name: "[TR] Şoför \"A\"\\B\n".to_string(),
                    x: f64::NAN,
                    z: -0.001,
                    yaw: f32::INFINITY,
                    speed: 0,
                    ncz: true,
                },
            ],
            events: vec![LiveDirectoryEvent {
                id: 1001,
                kind: "accident".to_string(),
                x: 1200.04,
                z: -3400.02,
                ttl: 420,
            }],
        };

        let pkt = snapshot.to_packet_bytes();
        assert!(pkt.len() <= LIVE_DIRECTORY_MAX_UDP_BYTES);
        assert_eq!(&pkt[0..4], b"TRMP");
        assert_eq!(pkt[4], PacketType::LiveDirectoryResponse as u8);

        let json = parse_live_directory_response_packet(&pkt)
            .expect("valid LiveDirectoryResponse packet must parse");
        assert!(is_structurally_valid_json_object(json), "invalid json: {}", json);
        assert!(json.contains("\"name\":\"TruckRoad Europe 1\""));
        assert!(json.contains("\"version\":\"v0.3.13\""));
        assert!(json.contains("\"players_online\":2"));
        assert!(json.contains("\"max_players\":128"));
        assert!(json.contains("\"ai_traffic\":true"));
        assert!(json.contains("\"speed_limit_kph\":130"));
        assert!(json.contains("\"game_time_minutes\":750"));
        assert!(json.contains("\"weather\":\"clear\""));
        assert!(json.contains("\"weather_id\":0"));
        assert!(json.contains("\"rain\":0.0"));
        assert!(json.contains(
            "{\"id\":1,\"name\":\"Driver1\",\"x\":-1234.5,\"z\":5678.9,\"yaw\":1.57,\"speed\":85,\"ncz\":false}"
        ));
        assert!(json.contains(
            "{\"id\":2,\"name\":\"[TR] Şoför \\\"A\\\"\\\\B\\n\",\"x\":0.0,\"z\":0.0,\"yaw\":0.00,\"speed\":0,\"ncz\":true}"
        ));
        assert!(json.contains(
            "{\"id\":1001,\"kind\":\"accident\",\"x\":1200.0,\"z\":-3400.0,\"ttl\":420}"
        ));

        // Corrupt header or wrong type must fail parser
        let mut bad = pkt.clone();
        bad[4] = 0x17;
        assert!(parse_live_directory_response_packet(&bad).is_none());
        assert!(parse_live_directory_response_packet(&pkt[..5]).is_none());
    }

    #[test]
    fn test_live_directory_snapshot_udp_size_cap_truncates_gracefully() {
        let mut players = Vec::new();
        for i in 1..=300u32 {
            players.push(LiveDirectoryPlayer {
                id: i,
                name: format!("[CONVOY] EuropeanDriver_{:03}", i),
                x: (i as f64) * 12.34,
                z: -(i as f64) * 45.67,
                yaw: 1.57,
                speed: 90,
                ncz: i % 5 == 0,
            });
        }
        let snapshot = LiveDirectorySnapshot {
            name: "TruckRoad Europe 1".to_string(),
            version: "v0.3.13".to_string(),
            players_online: 300,
            max_players: 500,
            ai_traffic: true,
            speed_limit_kph: 130,
            game_time_minutes: 900,
            weather: "rain".to_string(),
            weather_id: 2,
            rain: 0.65,
            players,
            events: vec![LiveDirectoryEvent {
                id: 77,
                kind: "police".to_string(),
                x: 500.0,
                z: -800.0,
                ttl: 120,
            }],
        };

        let pkt = snapshot.to_packet_bytes();
        assert!(
            pkt.len() <= LIVE_DIRECTORY_MAX_UDP_BYTES,
            "packet length {} exceeded UDP cap {}",
            pkt.len(),
            LIVE_DIRECTORY_MAX_UDP_BYTES
        );
        let json = parse_live_directory_response_packet(&pkt)
            .expect("truncated response must still be valid framed JSON");
        assert!(
            is_structurally_valid_json_object(json),
            "truncated JSON must remain structurally valid"
        );
        // Total online count must stay accurate even though players array was truncated
        assert!(json.contains("\"players_online\":300"));
        assert!(json.contains("\"rain\":0.65"));
        // First player included, last player truncated, events preserved!
        assert!(json.contains("EuropeanDriver_001"));
        assert!(!json.contains("EuropeanDriver_300"));
        assert!(json.contains("\"id\":77,\"kind\":\"police\""));

        // Also test a very tight cap (e.g. 512 bytes)
        let tight = snapshot.to_packet_bytes_bounded(512);
        assert!(tight.len() <= 512, "tight cap violated: {}", tight.len());
        let tight_json = parse_live_directory_response_packet(&tight)
            .expect("tight-capped response must still be valid framed JSON");
        assert!(is_structurally_valid_json_object(tight_json));
        assert!(tight_json.contains("\"players_online\":300"));
    }
}



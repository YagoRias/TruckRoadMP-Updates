# TruckRoadMP: Server-Authoritative Dynamic Road Events (DOS), Deterministic Regional Weather & Traffic Signal Synchronization

**Status:** Architectural Design Document (Hat D)  
**Target Engine:** Euro Truck Simulator 2 / American Truck Simulator (Prism3D, verified against ETS2 `1.62.3.3s` Win64)  
**Target Protocol:** TruckRoadMP Binary UDP (`TRMP`, `PROTOCOL_VERSION = 1` + additive packet extensions `0x14`–`0x17`)  
**Server Target:** 60 Hz fixed-timestep authoritative loop (`server/src/main.rs`)

---

## 1. Motivation & Design Goals

In single-player ETS2/ATS, Prism3D's native random road events (`g_road_events`) and route detours (`g_detours`) are evaluated locally using an unseeded per-client PRNG. In multiplayer, leaving them enabled causes severe visual and physical desynchronization:
- Driver A encounters a roadwork lane closure or police stop on an open highway while Driver B sees an empty road and drives straight through the obstacle (or rams Driver A who braked suddenly).
- Driver A hits a local detour barrier and is forced off the highway while Driver B continues straight through.
- Similarly, local weather RNG (`0.0 < g_bad_weather_factor < 1.0`), local timezone shifts (`g_time_zones != 0`), and unsynchronized intersection traffic lights cause players sharing the same road to experience mismatched grip, lighting, and right-of-way.

### Core Objectives
1. **Hard-Lock Native Randomness Off:** Permanently lock `g_road_events = 0.0`, `g_detours = 0.0`, and `g_time_zones = 0` on all clients (both in profile-scoped `config_local.cfg` and live via `ConsoleCommand`), replacing local RNG with server-authoritative state.
2. **Server-Authoritative Dynamic Road Events (DOS):** Spawn, replicate, update, and expire shared roadwork, shoulder breakdowns, police stops, and lane closures across all nearby clients using a **1000 m Road-Event AOI** (2× the 500 m vehicle AOI) for safe braking and early warning.
3. **Deterministic Regional Weather (2D Storm Cells):** Upgrade global homogeneous weather into spatially varying, moving 2D storm cells with deterministic client evaluation, smooth Prism3D transitions (`g_set_weather <0|1> i`), FPS-friendly reflection presets, and fair `wet_grip` parity.
4. **Zero-Bandwidth Steady-State Traffic Light Sync:** Synchronize intersection semaphores across all clients using a deterministic modular phase formula derived from `T_server` and `prefab_uid`.
5. **Preserve 60 Hz Stability:** Keep server tick overhead strictly `< 0.3 ms` per tick (out of `16.67 ms`) and ensure zero Prism3D engine crashes via vanilla-only prop kits and phased rollout.

---

## 2. Client Cvar Locks & Engine Ground Truth (ETS2 v1.62.3.3s)

Reverse engineering of `eurotrucks2.exe` (`v1.62.3.3s`, ImageBase `0x140000000`) established exact cvar scopes and weather/time handler behavior that underpin this design:

| Cvar / Command | Binary VA / Object | Scope (`+0xA4`) | Config File | Locked Value / Usage |
| :--- | :--- | :--- | :--- | :--- |
| `g_road_events` | `0x142DA3CE0` | `2` (Profile) | `config_local.cfg` | `"0.0"` (always disabled) |
| `g_detours` | `0x142DA3A60` | `2` (Profile) | `config_local.cfg` | `"0.0"` (always disabled) |
| `g_time_zones` | `0x1436A9A80` | `2` (Profile) | `config_local.cfg` | `"0"` (single unified server clock) |
| `g_bad_weather_factor` | `0x142D9A540` | `2` (Profile) | `config_local.cfg` | `"0.0"` (dry lock) or `"1.0"` (rain lock) — **never fractional** |
| `g_traffic` | Global cvar | `0` (Global) | `config.cfg` | Controlled by server AI mode (`0.0` when server AI active) |
| `g_set_weather` | Node `0x142DB94B0`, fn `0x1405007D0` | Console cmd | Runtime only | `g_set_weather <0\|1> i` (interpolated) or `f` (forced on initial join) |
| `g_set_time` | Node `0x142D96AC8`, fn `0x1403FDCC0` | Console cmd | Runtime only | `g_set_time <h> <m> 0` (forward-only; guarded against +24h wrap) |

> **Why `config_local.cfg` + Session-Entry Enforcement Is Mandatory:**  
> Because `g_road_events`, `g_detours`, `g_time_zones`, and `g_bad_weather_factor` are all profile-scoped (`+0xA4 = 2`), writing them solely to global `config.cfg` is silently ignored once the player loads a profile. Both the Rust launcher (`launcher-rust/src/game.rs`) and the in-game client (`client/src/sii_injector.cpp`) write them to the active profile's `config_local.cfg`, and `client/src/hook.cpp` re-enqueues them via `ConsoleCommand` on startup, on every drive-session entry, and on a periodic 30 s audit tick.

> **Why `g_bad_weather_factor` Must Be Strictly Binary (`0.0` or `1.0`):**  
> Disassembly of `compute_weather_dur` (`0x1404EDCE0`) and `start_auto_weather` (`0x1404F45B0`) proves:
> - When `g_bad_weather_factor == 0.0`, dry weather duration is `31,536,000 s` (1 year), while rain duration is `0.0 s` (immediately reverts to dry on the next tick!).
> - When `g_bad_weather_factor == 1.0`, rain duration is `31,536,000 s` (1 year), while dry duration is `0.0 s`.
> - When `0.0 < g_bad_weather_factor < 1.0`, Prism3D draws a random local duration (`2400..4800 s` scaled by factor), causing clients to randomly desync!
> Therefore, entering rain MUST execute `uset g_bad_weather_factor "1.0"` followed by `g_set_weather 1 i`, and returning to dry MUST execute `uset g_bad_weather_factor "0.0"` followed by `g_set_weather 0 i`.

---

## 3. Existing UDP Protocol Audit & Collision-Free Extensions

TruckRoadMP uses a tightly packed little-endian binary UDP protocol (`shared/src/packet.rs`, `client/include/protocol.hpp`) with magic `0x504D5254` (`"TRMP"`), `PROTOCOL_VERSION = 1`, and a 21-byte `"TRMS"` Session Token Echo trailer on C→S packets.

### 3.1 Existing PacketType Registry (`shared/src/packet.rs`)

| Packet ID | Name | Direction | Current Cadence / Notes |
| :--- | :--- | :--- | :--- |
| `0x01`–`0x04` | `HandshakeRequest`, `HandshakeResponse`, `Ping`, `Pong` | Bidirectional | Connection & RTT / clock offset |
| `0x05`–`0x07` | `PlayerSync` (121 B), `PlayerSpawn`, `PlayerDespawn` | Bidirectional / S→C | Vehicle AOI (`500 m`), 20–60 Hz |
| `0x08`–`0x0B` | `ChatMessage`, `Disconnect`, `VoiceData`, `AdminCommand` | Bidirectional | Chat, voice, admin tools |
| `0x0C` | `WorldStateSync` (28 B) | S→C | Global clock, base weather, 2 Hz |
| `0x0D` | `AiTrafficSync` (618 B) | S→C | Server AI vehicles, 20 Hz |
| `0x0E`–`0x13` | `PlayerTuning`, `WorldStateQuery`, `VehicleCustomization`, `ServerNotice`, `VehicleDefinition`, `TicketRequest` | Bidirectional | Customization, notices, launcher query |
| `0xFF` | `Unknown` | — | Sentinel |

### 3.2 New Collision-Free Packet Types (`0x14`–`0x17`)

All new structs use `#[repr(C, packed)]` (Rust) and `#pragma pack(push, 1)` (C++), share the standard 10-byte `PacketHeader` (`magic: u32`, `version: u8`, `packet_type: u8`, `sequence: u32`), and stay strictly under the **1200-byte** safe UDP MTU limit (avoiding IP fragmentation).

#### `0x14` — `RoadEventSync` (S→C)
Sent immediately when a road event enters a client's 1000 m Road-Event AOI, when its state or `blocked_lane_mask` changes, and as a low-rate reconciliation heartbeat (every 5 s while in AOI).

```rust
pub const MAX_CUTSCENE_TOKENS_PER_EVENT: usize = 8;
pub const MAX_CUTSCENE_TOKEN_LEN: usize = 32;

#[repr(C, packed)]
pub struct RoadEventSyncPacket {
    pub header: PacketHeader,          // 10 B (packet_type = 0x14)
    pub event_uid: u64,                //  8 B — monotonic unique server event ID
    pub road_node_uid: u64,            //  8 B — ETS2 .mbd road node UID
    pub world_pos: [f64; 3],           // 24 B — authoritative [x, y, z] in ETS2 world meters
    pub yaw: f32,                      //  4 B — radians, aligned to road tangent
    pub blocked_lane_mask: u16,        //  2 B — closed lane bitmask (see §5.2)
    pub event_class: u8,               //  1 B — 0=Roadwork, 1=Breakdown, 2=PoliceStop, 3=Accident, 4=FullDetour
    pub event_state: u8,               //  1 B — 0=Announced, 1=Active, 2=Clearing
    pub severity: u8,                  //  1 B — 0=ShoulderOnly, 1=SingleLane, 2=MultiLane, 3=FullClosure
    pub token_count: u8,               //  1 B — 0..=8 valid entries in cutscene_token_list
    pub spawn_ts_ms: u64,              //  8 B — server epoch ms when event became Active
    pub expire_ts_ms: u64,             //  8 B — server epoch ms when event expires
    pub warning_distance_m: u16,       //  2 B — distance ahead for signage/HUD alert (default 800 m)
    pub flags: u16,                    //  2 B — bit 0: emergency_lights, bit 1: speed_limit_50, bit 2: ncz_override
    pub cutscene_token_list: [[u8; MAX_CUTSCENE_TOKEN_LEN]; MAX_CUTSCENE_TOKENS_PER_EVENT], // 256 B (UTF-8, NUL-padded)
}
// Total size: 336 bytes (fits comfortably inside single 1200 B UDP datagram)
```

#### `0x15` — `RoadEventDespawn` (S→C)
Sent when an event expires, is cleared by an admin, or leaves the client's 1150 m despawn hysteresis radius.

```rust
#[repr(C, packed)]
pub struct RoadEventDespawnPacket {
    pub header: PacketHeader,          // 10 B (packet_type = 0x15)
    pub event_uid: u64,                //  8 B
    pub reason: u8,                    //  1 B — 0=Expired, 1=LeftAoi, 2=AdminCleared, 3=Superseded
    pub _reserved: [u8; 3],            //  3 B
}
// Total size: 22 bytes
```

#### `0x16` — `RegionalWeatherSync` (S→C)
Broadcast at **0.5 Hz** (every 2 seconds) or immediately when a storm cell spawns/expires. Clients evaluate storm cell positions continuously between packets using `T_server`, ensuring 0-jitter regional weather transitions.

```rust
pub const MAX_ACTIVE_STORM_CELLS: usize = 8;

#[repr(C, packed)]
pub struct StormCellNet {
    pub cell_id: u32,                  //  4 B — unique storm cell ID
    pub origin_x: f32,                 //  4 B — world X at spawn_epoch_ms
    pub origin_z: f32,                 //  4 B — world Z at spawn_epoch_ms
    pub vel_x_mps: f32,                //  4 B — advection velocity X (m/s, typical 3..15 m/s)
    pub vel_z_mps: f32,                //  4 B — advection velocity Z (m/s)
    pub radius_m: f32,                 //  4 B — outer envelope radius (e.g. 6000..25000 m)
    pub core_radius_m: f32,            //  4 B — peak-intensity core radius (< radius_m)
    pub peak_intensity: f32,           //  4 B — 0.0..1.0 rain intensity at core
    pub spawn_epoch_ms: u64,           //  8 B — server simulation epoch ms
    pub lifetime_ms: u32,              //  4 B — total duration before smooth dissipation
    pub prng_seed: u32,                //  4 B — deterministic seed for lightning/gust visuals
}                                      // 48 B per cell

#[repr(C, packed)]
pub struct RegionalWeatherSyncPacket {
    pub header: PacketHeader,          // 10 B (packet_type = 0x16)
    pub server_epoch_ms: u64,          //  8 B — authoritative server clock ms
    pub ambient_temp_c: i8,            //  1 B — baseline regional temperature
    pub cell_count: u8,                //  1 B — 0..=8 active cells
    pub wet_grip_floor: u8,            //  1 B — minimum grip % (default 68 => 0.68)
    pub flags: u8,                     //  1 B — bit 0: regional_weather_active
    pub cells: [StormCellNet; MAX_ACTIVE_STORM_CELLS], // 384 B
}
// Total size: 406 bytes
```

#### `0x17` — `TrafficSignalEpochSync` (S→C)
Sent once on handshake completion and whenever an admin or nearby road event applies an intersection override (e.g., flashing amber near a collision).

```rust
#[repr(C, packed)]
pub struct TrafficSignalEpochSyncPacket {
    pub header: PacketHeader,          // 10 B (packet_type = 0x17)
    pub server_epoch_ms: u64,          //  8 B — monotonic T_server epoch at send time
    pub default_cycle_ms: u32,         //  4 B — fallback D_cycle (60000 ms)
    pub hash_salt: u32,                //  4 B — session salt mixed into Hash(prefab_uid)
    pub override_prefab_uid: u64,      //  8 B — 0 = no override; nonzero = targeted prefab
    pub override_mode: u8,             //  1 B — 0=Normal, 1=FlashingAmber, 2=AllRedHold
    pub _reserved: [u8; 3],            //  3 B
}
// Total size: 38 bytes
```

### 3.3 Backwards Compatibility
- Existing clients that do not understand `0x14`–`0x17` ignore unknown packet types in `net_client.cpp` without disconnecting.
- `WorldStateSync` (`0x0C`, 28 B) remains intact for launcher queries (`0x0F`), global `game_time_minutes`, and fallback global `weather_id`.
- A feature bitmask can be negotiated via `HandshakeRequest` / `HandshakeResponse` so the server only streams `0x14`–`0x17` to capable clients (zero wasted bandwidth for older clients).

---

## 4. Dual-Radius Spatial AOI Architecture

TruckRoadMP's existing spatial index (`server/src/spatial.rs`, `SpatialGrid`) partitions players using a fixed `cell_size = 500.0 m` (`server/src/config.rs`, `aoi_radius_m = 500.0`). While 500 m is ideal for high-frequency `PlayerSync` (20–60 Hz) and `AiTrafficSync` (20 Hz), it is **too short for road events**:
- At highway speeds of `90–130 km/h` (`25.0–36.1 m/s`), a 500 m AOI leaves only `13.8–20.0 seconds` from initial discovery to impact — leaving barely enough time for pre-warning signage (placed 500–800 m upstream of the blockage), safe lane merging for 40-ton combinations, and asynchronous prop/asset staging.

### 4.1 Dual-Tier AOI Partitioning

| Entity Class | Spatial Grid | Enter AOI Radius | Exit Hysteresis Radius | Sync Cadence |
| :--- | :--- | :--- | :--- | :--- |
| Remote Players & AI Traffic | `player_grid` (`cell_size = 500 m`) | **500 m** | 550 m | 20–60 Hz (`0x05`, `0x0D`) |
| Dynamic Road Events (DOS) | `event_grid` (`cell_size = 1000 m`) | **1000 m** | **1150 m** | On enter/change + 0.2 Hz heartbeat (`0x14`, `0x15`) |
| Moving Storm Cells | Global small list (`≤ 8` cells) | Global (`O(8)` scan) | N/A | 0.5 Hz (`0x16`) |

### 4.2 Per-Client Event Subscription Tracking
Each `ConnectedPlayer` maintains a lightweight `HashSet<u64>` (`known_road_events`, capped at 16 entries):
1. Once per second (1 Hz, staggered across clients by `player_id % 60` ticks so 60 Hz frame times remain completely flat), the server queries `event_grid.query_radius(player.pos, 1000.0)`.
2. For any `event_uid` in range not yet in `known_road_events`: insert and enqueue `RoadEventSync` (`0x14`).
3. For any `event_uid` in `known_road_events` whose distance exceeds **1150 m** (hysteresis prevents thrashing on cell boundaries) or whose record no longer exists: remove and enqueue `RoadEventDespawn` (`0x15`).
4. When an event changes `event_state` or `blocked_lane_mask`, push `0x14` immediately to subscribers within `1150 m`.

```
Player Truck (36 m/s @ 130 km/h)
  |---- 1000 m (Road Event AOI Enter: 27.7 s warning) ---->|
  |         |-- 800 m Warning Sign --|                     |
  |                |-- 500 m Vehicle AOI -->|              |
  |                                         |   [EVENT]    |
  |<---- 1150 m (Road Event AOI Exit Hysteresis) --------->|
```

---

## 5. Road Graph Ingestion & Authoritative Event Schema

### 5.1 Extending TruckRoadMP's Existing `road_network.hpp` / `roads.bin`

TruckRoadMP already includes a client-side road network index (`client/include/road_network.hpp`, `client/src/road_network.cpp`) that reads a binary `roads.bin` file (`magic = 0x524F4144` `"ROAD"`, up to 500,000 `RoadSegment{x1, z1, x2, z2}` records indexed in a `1000 m` spatial grid, with a Calais–Duisburg corridor fallback).

However, `roads.bin` v1 lacks the semantic attributes required for safe server-side road event placement and traffic light synchronization (no `road_node_uid`, no elevation `y`, no lane counts, no shoulder flags, no tunnel/bridge/toll exclusions, and no `prefab_uid` semaphore metadata).

#### Offline Map Extractor Pipeline (`tools/build_road_graph`)
Using **TruckLib** (C#) or **ts-map** (ETS2/ATS map format **v907** `.mbd` / `.base` sector parser + `.ppd` prefab descriptor reader + `def/world/road_look.sii` & `def/world/semaphore_profile.sii`), an offline build tool compiles the base map (and optional DLC map sectors) into **two synchronized artifacts**:
1. **`road_graph_v2.bin`** (magic `0x52475632` `"RGV2"`, loaded by the Rust server and optionally by clients):
   - **Section 1 — Road Nodes (`RoadNodeRecord`, 48 B each):**
     - `road_node_uid: u64` (canonical `.mbd` node UID)
     - `pos: [f64; 3]` (`x, y, z` in ETS2 meters)
     - `yaw: f32` (road forward tangent in radians)
     - `length_m: f32` (segment length to next node)
     - `right_lanes: u8`, `left_lanes: u8` (from `road_look.sii`)
     - `road_flags: u16` (`BIT0=DividedHighway`, `BIT1=HasRightShoulder`, `BIT2=HasLeftShoulder`, `BIT3=Tunnel`, `BIT4=Bridge`, `BIT5=Tollgate`, `BIT6=CityZone`, `BIT7=PrefabApproach`, `BIT8=FerryOrDepot`)
     - `speed_limit_kph: u8`, `dlc_region_id: u8`, `_pad: u16`
   - **Section 2 — Semaphore Prefabs (`PrefabSignalRecord`, 48 B each):**
     - `prefab_uid: u64` (canonical `.mbd` prefab item UID)
     - `pos: [f64; 3]`
     - `semaphore_profile_hash: u32` (FNV-1a of `def/world/semaphore_profile.sii` unit)
     - `cycle_duration_ms: u32` (`D_cycle`)
     - `phase_group_count: u8`, `signal_flags: u8`, `_pad: [u8; 6]`
   - **Section 3 — Compatibility Header:** Also exports legacy `roads.bin` (`0x524F4144`) so `client/src/road_network.cpp` continues working without regression during incremental rollout.

### 5.2 Authoritative Event Schema & Lane Mask Semantics

Each active server event is stored in `ServerWorld::road_events: HashMap<u64, RoadEvent>` with the canonical schema:

| Field | Type | Description |
| :--- | :--- | :--- |
| `event_uid` | `u64` | Strictly monotonic server-assigned event ID (`next_event_uid += 1`). |
| `road_node_uid` | `u64` | Anchor `.mbd` road node UID from `road_graph_v2.bin`. |
| `world_pos` | `[f64; 3]` | Exact `[x, y, z]` world placement (`f64` eliminates precision drift at `±100,000 m`). |
| `yaw` | `f32` | Heading in radians matched to the road segment tangent (flipped `+π` for reverse carriageway). |
| `cutscene_token_list` | `Vec<String>` (`≤ 8`, each `≤ 32` ASCII) | Ordered list of ETS2 `journey_events` / `cutscene` prop tokens (e.g., `"trmp_cones_merge_r"`, `"trmp_arrow_board"`, `"trmp_van_hazard"`, `"trmp_police_car"`). **All tokens MUST resolve exclusively to base-game `def.scs`/`base.scs` models** so missing DLCs can never crash any client. |
| `blocked_lane_mask` | `u16` | Bitmask of obstructed lanes:<br>• Bits `0..5`: Forward lanes `0..5` (rightmost driving lane = bit `0`).<br>• Bit `6`: Forward hard shoulder.<br>• Bit `7`: Forward merge/auxiliary lane.<br>• Bits `8..13`: Reverse lanes `0..5`.<br>• Bit `14`: Reverse hard shoulder.<br>• Bit `15`: Reverse merge/auxiliary lane. |
| `expire_ts` | `u64` | Server epoch timestamp (ms) at which the event transitions to `Clearing` → despawn. |

### 5.3 Placement Invariants & Lifecycle State Machine

```
  [Candidate Node Selected]
             |
             v
  (Validate Placement Rules) ---> reject if tunnel/bridge/toll/NCZ/player<900m
             |
             v
       [Announced]  (duration: 10 s; HUD/GPS warning active; no hard barrier yet)
             |
             v
        [Active]    (duration: 600..1800 s; cones/vehicles/lights active; AI lane-masked)
             |
             v
       [Clearing]   (duration: 15 s; fade-out/amber beacons; collision soft-disabled)
             |
             v
       [Expired]    ---> broadcast 0x15 RoadEventDespawn, remove from event_grid
```

**Mandatory Safety & Gameplay Invariants:**
1. **No Pop-In On Top of Players:** An event MAY NOT be placed on any `road_node_uid` within **900 m** of any connected player (nor within **1500 m** along a player's forward heading vector).
2. **Passability Guarantee:** Except for explicit admin-triggered `FullDetour` events on junctions with a verified alternate route, `(open_lanes & !blocked_lane_mask)` MUST leave **at least 1 drivable lane** open in the affected direction (e.g., on 1-lane rural roads like Calais–Duisburg, only `Bit 6` shoulder events are allowed so traffic is never gridlocked!).
3. **Exclusion Zones:** Never spawn on nodes with `BIT3=Tunnel`, `BIT4=Bridge`, `BIT5=Tollgate`, `BIT7=PrefabApproach`, `BIT8=FerryOrDepot`, or inside server No-Collision Zones (`NCZ`).
4. **Spatial Separation:** Minimum **2500 m** between any two active events on the same corridor; global cap configurable in `server/src/config.rs` (default `max_active_road_events = 32`, scaled by active player clusters).
5. **Server AI Interaction (`server/src/world.rs`):** AI corridor vehicles query `event_grid` within `150 m` ahead; if their lane bit is set in `blocked_lane_mask`, they smoothly shift to an adjacent unmasked lane and drop target speed to `50 km/h` (or yield before merging).

---

## 6. Deterministic Regional Weather (2D Moving Storm Cells)

### 6.1 Continuous 2D Advection Field

Instead of flipping the entire continent between sunny and rainy simultaneously, `ServerWorld` maintains up to `MAX_ACTIVE_STORM_CELLS = 8` moving 2D storm cells (`StormCellNet`, §3.2).

At any synchronized server time $t = T_{\text{server}}$ (ms), both server and client deterministically compute a cell's instantaneous center:

$$\Delta t = \frac{t - t_{\text{spawn}}}{1000.0}, \qquad \mathbf{c}_i(t) = \bigl(x_{0,i} + v_{x,i}\,\Delta t,\; z_{0,i} + v_{z,i}\,\Delta t\bigr)$$

For a vehicle at world position $\mathbf{p} = (p_x, p_z)$, the radial intensity contribution of cell $i$ with distance $d_i = \|\mathbf{p} - \mathbf{c}_i(t)\|_2$ is a $C^1$-smooth raised-cosine kernel multiplied by a temporal fade-in/fade-out envelope $E_i(t) \in [0, 1]$ (60 s ramp at spawn and before `lifetime_ms`):

$$K_i(d_i) = \begin{cases}
1, & d_i \le r_{\text{core},i} \\
\tfrac{1}{2}\!\left(1 + \cos\!\left(\pi\,\frac{d_i - r_{\text{core},i}}{r_{\text{outer},i} - r_{\text{core},i}}\right)\right), & r_{\text{core},i} < d_i < r_{\text{outer},i} \\
0, & d_i \ge r_{\text{outer},i}
\end{cases}$$

$$I(\mathbf{p}, t) = \operatorname{clamp}\!\left(\sum_{i=1}^{N} I_{\text{peak},i} \cdot E_i(t) \cdot K_i(d_i),\; 0.0,\; 1.0\right)$$

Because the formula uses only deterministic arithmetic on packet fields broadcasted in `0x16 RegionalWeatherSync`, **two trucks driving side-by-side enter and exit the exact same rain front within 1 second of each other**, while trucks 300 km away enjoy clear skies.

### 6.2 Hysteresis Mapping to Prism3D Weather Engine

Prism3D's `weather_ctrl::set_weather` (`0x1404FC280`) supports only two discrete runtime indices (`0` = dry/nice, `1` = bad/rain) and logs `"Restarting environment transition"` (`0x1404FC37C`) if interrupted mid-blend (`[weather_ctrl + 0x457C] == 1`).

To guarantee smooth skies and zero oscillation at storm edges:
- **Enter Rain (`0 -> 1`):** Triggered when $I(\mathbf{p}, t) \ge 0.35$ AND dwell timer $\ge 45\text{ s}$ AND `[weather_ctrl + 0x457C] == 0`.
  - Executes in order:
    1. `uset g_bad_weather_factor "1.0"`
    2. `g_set_weather 1 i`
- **Exit Rain (`1 -> 0`):** Triggered when $I(\mathbf{p}, t) \le 0.20$ AND dwell timer $\ge 45\text{ s}$ AND `[weather_ctrl + 0x457C] == 0`.
  - Executes in order:
    1. `uset g_bad_weather_factor "0.0"`
    2. `g_set_weather 0 i`
- **Initial Session Join:** If already inside a storm cell ($I \ge 0.35$) on first frame in world, issue `uset g_bad_weather_factor "1.0"` + `g_set_weather 1 f` (instant snap before driving begins); otherwise `uset g_bad_weather_factor "0.0"` + `g_set_weather 0 f`.

### 6.3 FPS-Friendly Reflection Cvars vs. Fair `wet_grip` Physics Parity

Rain rendering in ETS2 can halve frame rates on mid-range GPUs due to planar wet-road reflection passes (`g_rain_reflection`, `g_rain_reflect_*`). Conversely, letting players disable rain altogether to keep dry braking traction would create an unfair physics exploit. TruckRoadMP strictly separates **visual cost** from **physical traction**:

| Category | Mechanism / Verified ETS2 Cvars (`v1.62.3.3s`) | Policy |
| :--- | :--- | :--- |
| **Visual FPS Controls** (Client Opt-In Presets in Overlay/Launcher) | `g_rain_reflection` (`0..3`), `g_rain_reflect_actor` (`0\|1`), `g_rain_reflect_traffic` (`0\|1`), `g_rain_reflect_hookups` (`0\|1`), `g_rain_reflect_cache` (`0\|1`), `g_reflection` (`0..3`), `g_reflection_scale`, `r_mirror_view_distance`, `r_cloud_shadows` | **Freely tunable by player** ("Performance Rain" preset sets `g_rain_reflect_traffic 0`, `g_rain_reflect_hookups 0`, `g_rain_reflect_actor 0` while preserving rain droplets and wet physics!). |
| **Authoritative Wet Grip (`wet_grip`)** | Forced Prism3D weather state `1` inside storm envelope + server-computed `wet_grip(p, t) = clamp(1.0 - 0.32 * W(p, t), wet_grip_floor, 1.0)` where surface wetness $W$ rises instantly with $I(\mathbf{p}, t)$ and decays exponentially ($\tau = 180\text{ s}$) after leaving the cell. | **Server-enforced parity:** Client MUST run `g_set_weather 1` whenever $I \ge 0.35$ (enabling Prism3D's native wet tire friction model identically for all players regardless of reflection quality). Telemetry reports local rain/wiper/traction compliance; HUD displays live `% Wet Grip` advisory. |

---

## 7. Deterministic Traffic Light Phase Synchronization

Synchronizing hundreds of map intersections via per-intersection network packets would waste bandwidth and CPU. Instead, because ETS2 intersection semaphores operate on fixed periodic cycles (`semaphore_profile.sii`), TruckRoadMP synchronizes **all intersections globally in O(1) bandwidth** using a deterministic modular phase equation:

$$\text{Phase}(t) = \bigl(T_{\text{server}} + \operatorname{Hash}(\text{prefab\_uid})\bigr) \bmod D_{\text{cycle}}$$

### 7.1 Parameter Definitions

1. **$T_{\text{server}}$ (`u64`, milliseconds):** Monotonic server simulation timestamp, tracked on the client via an exponentially weighted moving average (EWMA) of `Ping`/`Pong` (`0x03`/`0x04`) RTT samples:
   $$\hat{T}_{\text{server}} = T_{\text{local}} + \text{offset}_{\text{EMA}}, \qquad |\hat{T}_{\text{server}} - T_{\text{server}}| \le 25\text{ ms}$$
2. **$\operatorname{Hash}(\text{prefab\_uid})$ (`u64`):** Cross-platform deterministic **64-bit FNV-1a** mixed with session `hash_salt` from `0x17 TrafficSignalEpochSync` (explicitly NOT Rust's randomized `DefaultHasher`), guaranteeing bit-identical phase offsets between the Rust server and C++ client:
   ```cpp
   inline uint64_t hash_prefab_uid(uint64_t prefab_uid, uint32_t salt) {
       uint64_t h = 14695981039346656037ULL ^ static_cast<uint64_t>(salt);
       for (int i = 0; i < 8; ++i) {
           h ^= (prefab_uid >> (i * 8)) & 0xFFu;
           h *= 1099511628211ULL;
       }
       return h;
   }
   ```
3. **$D_{\text{cycle}}$ (`u32`, milliseconds):** Total intersection cycle duration from `road_graph_v2.bin` (default `60,000 ms` for 2-phase 4-way, `45,000 ms` for 3-way T-junction, `90,000 ms` for major multi-phase junctions).

### 7.2 Phase Breakdown & Latency Clearance Buffer

For a standard 2-group intersection (`D_cycle = 60,000 ms`), $\phi = \text{Phase}(t) \in [0, 60000)$ maps deterministically to:

| Interval $\phi$ (ms) | Group A (N/S) | Group B (E/W) | Purpose |
| :--- | :--- | :--- | :--- |
| `[0, 25000)` | **GREEN** | RED | Group A flow (`25 s`) |
| `[25000, 28000)` | **AMBER** | RED | Group A stopping window (`3 s`) |
| `[28000, 30000)` | **ALL-RED** | **ALL-RED** | `2.0 s` network-jitter & trailer-clearance buffer |
| `[30000, 55000)` | RED | **GREEN** | Group B flow (`25 s`) |
| `[55000, 58000)` | RED | **AMBER** | Group B stopping window (`3 s`) |
| `[58000, 60000)` | **ALL-RED** | **ALL-RED** | `2.0 s` network-jitter & trailer-clearance buffer |

The mandatory **2,000 ms All-Red interval** absorbs up to `±500 ms` of client clock jitter or packet loss without two opposing players ever seeing green simultaneously. When an active road event is within `150 m` of a prefab, the server may transmit `0x17 TrafficSignalEpochSync` with `override_mode = 1` (`FlashingAmber`) to prevent traffic from trapping players inside the work zone.

---

## 8. Security, Validation & Anti-Exploit Controls

1. **Strict Server Authority:** Clients can **never** create, move, or despawn road events or storm cells. `0x14`–`0x17` are strictly S→C; manual event management is restricted to authenticated admin sessions via existing `0x0B AdminCommand` (signed/verified by server admin ACL).
2. **Untrusted Packet & Token Sanitization (Client-Side):**
   - Reject any `RoadEventSync` (`0x14`) with `token_count > 8`, non-finite `world_pos`/`yaw`, `|world_pos| > 2_000_000.0`, or any token containing characters outside `[a-z0-9_]` (blocking path traversal or SII injection).
   - Cap local rendered road events to `16` simultaneous instances (evicting farthest if exceeded).
   - Reject any `RegionalWeatherSync` (`0x16`) with `cell_count > 8`, `radius_m <= 0`, `core_radius_m > radius_m`, or non-finite values.
3. **Anti-Tamper Cvar Compliance:**
   - The client enforces `g_road_events "0.0"`, `g_detours "0.0"`, and `g_time_zones "0"` on startup, drive-session entry, and periodic 30 s re-application.
   - Because `g_bad_weather_factor` and `g_set_weather` govern wet traction, clients inside an active storm cell ($I \ge 0.35$) cannot suppress rain state `1`; only visual reflection cvars are player-adjustable.
4. **NCZ & Blocked-Lane Policy:**
   - Road events never spawn inside designated No-Collision Zones (`NCZ`).
   - During Phase 1–2 (overlay/signage), driving through a `blocked_lane_mask` triggers a server-side work-zone speed/lane warning notice (`0x11 ServerNotice`), avoiding sudden physics launches.
   - During Phase 3 (native props), work-zone barriers use soft-clearance (`Clearing` state disables collisions 15 s before despawn, and `Announced` state delays solid collision until no player occupies the bounding box).

---

## 9. Performance Budget & Incremental Rollout Plan

### 9.1 60 Hz Server Budget (`16.67 ms` tick budget)

| Subsystem | Execution Frequency | Algorithmic Complexity | Expected Cost (500 Players) |
| :--- | :--- | :--- | :--- |
| Existing Player Sync & Spatial Grid | 60 Hz / 20 Hz | `O(P)` + 3×3 grid | Baseline (`~2–4 ms`) |
| Road Event Scheduler & Lifecycle | **1 Hz** (1 tick per 60) | `O(E)` (`E ≤ 32`) | `< 0.05 ms` |
| Staggered 1000 m Event AOI Diff | **1 Hz staggered** (`P / 60` per tick) | `O((P/60) * 9)` | `< 0.04 ms` per tick |
| Storm Cell Advection & `0x16` Broadcast | **0.5 Hz** (every 120 ticks) | `O(8)` + broadcast | `< 0.08 ms` |
| Traffic Light Phase (`0x17`) | **On join / override only** | `O(1)` | `~0.00 ms` steady state |
| **Total Added Overhead** | — | — | **`< 0.20 ms` / tick (< 1.2% of budget)** |

### 9.2 Phased Rollout Roadmap

#### Phase 0 — Cvar Locks & Core Time/Weather Hygiene *(Hat D — Immediate)*
- Lock `g_road_events "0.0"`, `g_detours "0.0"`, and `g_time_zones "0"` in profile-scoped `config_local.cfg` (`launcher-rust/src/game.rs`, `client/src/sii_injector.cpp`) and live `ConsoleCommand` (`client/src/hook.cpp`).
- Fix `telemetry.cpp` (`time_abs % 1440`) and add `+24h` backward-jump guard to `g_set_time`.
- Switch `g_bad_weather_factor` to strictly binary `"0.0"` / `"1.0"` paired with interpolated `g_set_weather <0|1> i`.
- **Risk:** Near zero; immediately eliminates single-player random road events, phantom detours, timezone desync, +24h job-expiring clock jumps, and random weather drift.

#### Phase 1 — Dual-AOI Protocol MVP & Client Overlay Warnings
- Add `0x14 RoadEventSync` and `0x15 RoadEventDespawn` to `shared/src/packet.rs` and `client/include/protocol.hpp`.
- Add secondary `event_grid` (`cell_size = 1000.0 m`, exit hysteresis `1150.0 m`) in `server/src/spatial.rs` and staggered 1 Hz AOI diffing in `server/src/main.rs`.
- Curate an initial set of verified highway coordinates (e.g., Calais–Duisburg & main autobahn corridors) with admin spawn/clear commands via `0x0B AdminCommand`.
- Client renders 3D world-space warning beacons, lane-closure chevrons, and HUD/minimap distance alerts via existing DX11 ImGui overlay (zero Prism3D internal memory mutation).

#### Phase 2 — Road Graph v2 Ingestion & Deterministic Regional Weather
- Build offline `tools/build_road_graph` extractor (TruckLib / ts-map v907 `.mbd`/`.ppd`) producing `road_graph_v2.bin` (`RGV2`) alongside backwards-compatible `roads.bin`.
- Enable procedural server-side DOS scheduling across the full road graph with placement invariants (§5.3) and AI corridor lane-mask avoidance (`server/src/world.rs`).
- Add `0x16 RegionalWeatherSync` with 2D moving storm cells (§6.1), client hysteresis controller (§6.2), and launcher/overlay "Performance Rain" reflection presets (§6.3).

#### Phase 3 — Native Prism3D Event Props & Semaphore Phase Hook
- Map validated vanilla-only `cutscene_token_list` entries to Prism3D native prop actors (cones, arrow trailers, hazard vans) using the 4-tier asset safety pipeline (`is_part_available` + vanilla fallback guarantee).
- Add `0x17 TrafficSignalEpochSync` and integrate deterministic `Phase(t) = (T_server + Hash(prefab_uid)) mod D_cycle` into the Prism3D semaphore controller (validated via binary RE on the active ETS2 build, with graceful fallback to HUD signal indicators if game offsets change after a patch).

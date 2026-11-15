# Project: TruckRoadMP System Integrity & Hardening

## Architecture
- **Launcher Backend (`launcher-rust`)**: Native Rust desktop client manager, secure credential vault, mod verification pipeline (`mods.rs`), process launcher.
- **Shared Library (`shared`)**: Cryptographic primitives (`crypto.rs`), protocol packet structures (`packet.rs`), configuration and network models.
- **Dedicated Game Server (`server`)**: High-performance asynchronous multiplayer server, player session lifecycle, tag synchronization, anticheat validation, cross-platform signal management.
- **Client Native Hook (`client`)**: DirectX 11 overlay (`gui.cpp`), telemetry memory bridge (`telemetry.cpp`), window message dispatcher hook (`hook.cpp`).
- **Web UI (`src/`, `launcher-gui/src/`)**: Frontend varlıkları. Electron shell kalıcı olarak kaldırıldı; tek canlı launcher native Rust'tur (wry + WebView2). `launcher-gui/server.js` ise Edge/WebView2 tabanlı "app mode" için ayrı bir HTTP sunucusudur.

## Remote Vehicle Replication
The remote vehicles are replicated in four layers. Each layer is usable on its
own, so a missing layer degrades the view instead of breaking the session.

1. **Measured state (`client/src/telemetry.cpp`)** — The SCS telemetry map
   carries a trailer zone (zone 14, offset 6000, 1560 bytes per entry) with the
   REAL world position and rotation of the coupled trailer. The articulation
   angle is therefore the difference between the truck's yaw and the trailer's
   yaw — a measured value, not a derivation. The zone also delivers the
   trailer's body type, its definition id, the wheel count and the wheel
   radius. Layouts without that zone fall back to the steering angle.
2. **Appearance (`client/include/vehicle_appearance.hpp`)** — The
   configuration the owner sent (cabin variant, chassis, wheel type, paint and
   the definition path of every accessory) is turned into a compact
   description. The accessories are recognised from their definition path, so
   an accessory of a DLC that is not installed locally is still drawn. The
   cabin variant, the chassis, the rim and the paint are read from the paths as
   well, because the numeric values of the exported .sii only exist when the
   export worked - and the retail game does not register the export command
   (the save file is the fallback source).
   A part whose DLC is missing locally is drawn as a **stand-in** in a neutral
   grey: the definition path names the DLC family ("/krone/...") and the family
   is the name of the archive in the game root ("dlc_krone.scs"), so the
   ownership is decided without unpacking the archives.
3. **3D renderer (`client/include/vehicle_render_math.hpp`)** — The geometry
   follows the appearance: the roof height of the cabin variant, the number of
   axles of the chassis, the rim of the wheel type, a two tone stripe on the
   paint and every accessory as its own part. The trailer silhouette follows
   its body family (curtain sider, tipper, flatbed, tank, container, car
   carrier, lowboy, bus).
4. **Game vehicle path (`client/include/sii_sanitize.hpp`)** — The definition
   of a remote vehicle is sanitised (it is untrusted input that the ENGINE
   parses) and written into a mod folder in the game root, so the game's own
   vehicle loader sees the truck of the other driver.

The **native (engine) path** — spawning a real actor with the game's mesh and
letting the game's physics move it — is prepared but stays OFF: the engine
entry points are resolved by their mangled names (`mp_client_t`, `mp_object_t`,
`remote_vehicle_base_u`, `physics_soft_actor_bullet_t::_set_placement` in
`client/src/engine_probe.cpp`) but the calling convention is not verified, and
calling an unverified engine function corrupts the game's memory. The mod's
own renderer draws the vehicles until that is done.

## Feature Inventory
| # | Feature | Description | Milestone | Source |
|---|---------|-------------|-----------|--------|
| 1 | Dynamic Founder Password | Replace static `"TruckRoadFounder2026!"` in `launcher-rust/src/vault.rs` with dynamic secure generation / environment variable | M1 | R1 (vault.rs) |
| 2 | Genuine RFC 1321 MD5 | Replace `md5_dummy` (truncated SHA-256) in `launcher-rust/src/mods.rs` with authentic streaming MD5 in `shared/src/crypto.rs` | M1 | R1 (mods.rs) |
| 3 | `/updatetag` Sender Restriction | Restrict ChatPacket `sender_name` on `/updatetag` to verified `base_username` stored in `PlayerSession` | M1 | R1 (server/main.rs) |
| 4 | Linux Signal Handler Compatibility | Implement working signal handling across both Linux (`POSIX_HANDLER`) and Windows (`HANDLER`) | M1 | R1 (server/main.rs) |
| 5 | Electron Shell Retirement | Remove the legacy Electron launcher (`launcher-gui/main.js`, `preload.js`, npm manifests). It embedded the ticket signing secret, logged tickets in cleartext and exposed the ticket over IPC. The native Rust launcher (wry + WebView2) is the only supported path | M1 | Security Audit |
| 6 | Convoy Real Data Stream | Remove static `"Medical Vaccines"` demo cargo in `client/src/gui.cpp` and bind to `SiiInjector::get().get_active_job()` | M2 | R2 (gui.cpp) |
| 7 | Admin Mock Data & Ticks Removal | Eliminate fake admin reports and synthetic 60s demo scrubber in `client/src/gui.cpp`, replacing with live vehicle telemetry inspection | M2 | R2 (gui.cpp) |
| 8 | Telemetry Exception Logging | Replace 4 bare `catch (...)` blocks in `client/src/telemetry.cpp` with `LogTelemetry` and typed exception logging | M2 | R2 (telemetry.cpp) |
| 9 | F11 Hotkey Interception | Intercept and swallow `VK_F11` in `client/src/hook.cpp` ensuring F11 opens no windows/widgets, keeping controls in TAB menu | M2 | R2 (F11/TAB) |
| 10 | Dual-Source UI Synchronization | Maintain 100% SHA-256 parity between `src/` and `launcher-gui/src/` | M2 | R2 (dual-source) |
| 11 | Full Workspace Verification & Walkthrough | Pass `cargo test --workspace`, Linux cross-compile, Client Release build, and update `walkthrough.md` | M3 | R3 & Acceptance Criteria |
| 12 | Measured Trailer State | Read the real trailer position / rotation out of the telemetry map (zone 14) instead of deriving the articulation from the steering angle, so every client sees the same trailer | M4 | R4 (telemetry.cpp) |
| 13 | Configuration Driven Vehicle Look | Turn the sent configuration into a visible description (cabin, chassis, wheels, paint, accessories, trailer family) and let the 3D renderer build the vehicle from it - a DLC that is not installed locally does not hide the accessories | M4 | R4 (vehicle_appearance.hpp, vehicle_render_math.hpp) |
| 14 | Game Vehicle Path Staging | Sanitise the untrusted vehicle definition and write it into a mod folder in the game root, so the engine's own vehicle loader can offer the truck of the other driver | M4 | R4 (sii_sanitize.hpp, vehicle_customization.cpp) |
| 15 | Render Path Allocation Free | Collect the remote vehicles into a POD snapshot and reuse the geometry buffers, so the render path does not allocate every frame | M4 | R4 (vehicle_manager.cpp) |
| 16 | DLC Stand-In | A part of a DLC that is not installed locally is drawn as a stand-in in a neutral grey instead of being dropped, so the vehicle keeps its silhouette and the viewer sees that the part is a placeholder | M4 | R4 (vehicle_appearance.hpp, vehicle_render_math.hpp) |
| 17 | Cheat Bridge | The retail game does NOT register the "cheat" command family in the console table, so `cheat export_truck` was answered with "unknown command" and the vehicle definition was never exported. The cheat node IS in the game image (name pointer + handler in a 0x30 stride node table) and its handler takes the command holder in RCX - so the mod finds the node at runtime and calls the handler directly. The scan only accepts a node that is found EXACTLY ONCE, and only the commands of a whitelist may run | M5 | R5 (cheat_bridge.hpp, cheat_command.cpp) |
| 18 | Own Model Pack | Every trailer family gets its own silhouette instead of a shared box: the curtain sider has its side curtains, roof rail and rear doors, the tipper a sloping body, the flatbed the deck and the headboard, the tanker a ROUND body (octagonal prism), the container its corner castings, the car carrier two decks with a ramp, the lowboy its gooseneck and the bus a window band. The DLC assets of SCS are never redistributed - the mod ships its OWN models, so a client without the Krone DLC still sees a curtain sider. An accessory of a DLC that is missing locally is drawn exactly like the original one (the remote truck has to look COMPLETE for everybody); the optional "honest" mode in the settings marks it in neutral grey | M5 | R5 (vehicle_render_math.hpp, gui.cpp) |
| 19 | DLC Model Table | The game reports the trailer MODEL id ("krone.profiliner"), not the body type, so the family has to be read out of the model name. A table maps every trailer model of every DLC to its family - Krone (profiliner / ebi / trailainer / coolliner / multi / pto), Schwarzmüller, Kassbohrer, Kögel, Schmitz, HS-Schoch, Wielton and the "Trailers" pack (Nore, Stoka, Zawiesie, Grote, Synagro, Eurostar, Synergy, Sun-Roll, Trebm, Fassi, Euler, König, Vulcan, Agroliner, Zorse). The EBI platform is a curtain sider at every brand, so an unknown "<brand>.ebi" is handled as well. The table also maps every family to its archive, so the local ownership is decided by looking at the game folder | M5 | R5 (vehicle_appearance.hpp) |
| 20 | Path Driven Coverage | A hand written table can never cover every DLC. The game organises EVERY vehicle definition the same way, so the definition PATH is the source of truth: "/def/vehicle/trailer/<family>/<brand>/<model>.sii", "/def/vehicle/truck/<chassis>/<brand>/...", ".../accessories/<name>/...", ".../customization/paint/<job>/...". The parser reads the trailer body family, the chassis, the accessory and the paint job out of it - so a DLC that nobody listed (TIRSAN, Feldbinder, JCB, ...) works automatically. The paint job packs (more than twenty of them) are classified by their style: stripe, metallic, graphic or solid - a graphic paint is drawn as a picture on the body instead of a plain colour | M5 | R5 (vehicle_appearance.hpp, vehicle_render_math.hpp) |
| 21 | Coaches | A coach (the "Coaches" pack) is a COMPLETE vehicle, not a tractor unit - so it gets its own model: an 11 m body with a window band, a sloped windscreen, a rear window, the roof hatches, the skirt, the bumpers, the mirrors and the bus wheelbase. The kind is decided by the definition path ("/def/vehicle/bus/..."), the word "coach", the coach only brands (Setra, Neoplan, VDL, Solaris, Irisbus, Karosa, A.Y.S.) and the model words of the brands that also make trucks (Tourismo, Citaro, Lion's City, Cityliner, OmniCity, Citybus, Intercity) - a MAN TGX or a Mercedes Actros stays a truck | M5 | R5 (vehicle_appearance.hpp, vehicle_render_math.hpp) |
| 22 | DLC Model Details | The trailer packs are not all the same shape. The details come out of the model id: the Krone Profiliner gets the ribbed aluminium side and the rounded roof, the EBI platform the twin rear doors, the Schmitz Curtain Master the low bogie, a tanker or a tipper the high bogie, a box the corner posts. So the stand-in of a DLC trailer reads as the model it stands in for - the SCS assets themselves are never redistributed | M5 | R5 (vehicle_appearance.hpp, vehicle_render_math.hpp) |
| 23 | Stand-In Manager | A player who does not own a DLC must still see the other drivers' vehicles in full. The launcher reads the DLC ownership from the game folder (a DLC the player owns is there as "dlc_krone.scs"), compares it with the stand-in catalogue (`src/manifest_standins.json`) and installs every missing stand-in AUTOMATICALLY before the game starts - it never asks. The state is shown in the Mods tab of the launcher | M6 | R6 (launcher-rust/src/standin.rs, manifest_standins.json) |
| 24 | Crash Guard For The Definitions | A definition that names an asset which is not installed locally makes the game CRASH when it loads it - that is what happens on a multiplayer client that does not own the DLC of the other driver. Before a definition is handed to the engine, every "/def/..." path of it is collected and checked; a definition with a missing asset is NOT staged (the mod's own renderer draws the vehicle instead) | M6 | R6 (sii_sanitize.hpp, vehicle_customization.cpp) |
| 25 | Stand-In Substitution (ATS) | A part of a DLC that the local player does not own is REWRITTEN to the stand-in of the mod ("/def/vehicle/trailer/trump_standin_krone.sii") before the definition is staged. The launcher installs the stand-in pack automatically, so the vehicle loads with the stand-in instead of crashing - the ATS approach: everybody sees the vehicle, nobody can use the DLC. If the stand-in pack is missing, the definition is not staged at all | M6 | R6 (vehicle_appearance.hpp, vehicle_customization.cpp) |
| 26 | Collision Switch | The player can decide whether the other players may collide with his vehicle. The switch travels with every sync packet (FLAG_COLLISION_ALLOWED) and the native (engine) path reads it - the same per player switch that TruckersMP offers. The server never trusts a client flag for a decision | M6 | R6 (protocol.hpp, net_client.cpp, gui.cpp) |
| 27 | Model Bound Name Tag | The name tag follows the height of the model: a topline cab with a roof light bar is half a metre higher than a normal cab, so the tag no longer floats at a fixed height | M6 | R6 (vehicle_manager.cpp, gui.cpp) |
| 28 | Native Vehicle Entry Point | The cheat command family is reachable now, so "cheat load_truck <path>" is allowed - but only with a path inside the folder the mod writes the staged definitions into (the game root / "trump_remote"). Every other cheat command stays blocked | M6 | R6 (cheat_command.cpp) |
| 29 | SCS Archive Index | The game data is not readable with the usual tools: the .scs archives are not 7z containers but SCS's own format ("SCS#" + version + "CITY" + a zlib compressed file table + the compressed contents). `tools/scs_index.py`, `tools/scs_paths.py` and `tools/scs_tree.py` read that table, and `launcher-rust/src/scs.rs` does the same in Rust. The launcher writes the exact list of the installed definitions to `%APPDATA%\truckroad-launcher\asset_index.txt` and the client uses it: "is this part REALLY installed?" becomes an exact answer instead of a guess | M6 | R6 (launcher-rust/src/scs.rs, standin.rs, vehicle_customization.cpp) |

## Milestones
| # | Name | Scope | Dependencies | Status |
|---|------|-------|-------------|--------|
| M1 | Security & Authenticity Hardening | `vault.rs`, `mods.rs`, `shared/src/crypto.rs`, `server/src/session.rs`, `server/src/main.rs`, `launcher-gui/main.js` | Initial Survey | DONE |
| M2 | Client & Interface Integrity | `client/src/gui.cpp`, `client/src/telemetry.cpp`, `client/src/hook.cpp`, dual-source UI sync | M1 | DONE |
| M3 | Verification, Audit & Walkthrough | Full test execution, Linux cross-compilation, client build, forensic audit, `walkthrough.md` | M1, M2 | DONE |
| M4 | Remote Vehicle Fidelity | `client/src/telemetry.cpp`, `client/include/vehicle_appearance.hpp`, `client/include/vehicle_render_math.hpp`, `client/include/sii_sanitize.hpp`, `client/src/vehicle_manager.cpp` | M2 | DONE |
| M5 | Engine Reach | `client/include/cheat_bridge.hpp`, `client/src/cheat_command.cpp` - the vehicle definition export and the native vehicle path | M4 | PARTIAL (export reachable, native actor pending) |
| M6 | Stand-In Distribution | `launcher-rust/src/standin.rs`, `src/manifest_standins.json` - the DLC ownership detection and the automatic installation of the stand-ins | M5 | DONE (the mechanism; the packages have to be uploaded) |

## Interface Contracts
### `shared/src/crypto.rs` ↔ `launcher-rust/src/mods.rs`
- Pure Rust RFC 1321 MD5 calculation:
  ```rust
  pub fn md5(data: &[u8]) -> [u8; 16]
  pub fn md5_file(path: &std::path::Path) -> std::io::Result<[u8; 16]>
  ```
- Hex encoding: `pub fn hex_encode(bytes: &[u8]) -> String`

### `server/src/session.rs` ↔ `server/src/main.rs`
- `PlayerSession` struct stores immutable `pub base_username: String` along with dynamic `pub name: String`.
- On handshake ticket consumption, `base_username` is permanently assigned from the verified cryptographic ticket.
- In `/updatetag`, `raw_sender` must equal `format!("[{}] {}", tag, base_username)` or match `base_username`. If validation fails, tag update is rejected.

### `client/src/telemetry.cpp`
- Structured telemetry logging function:
  ```cpp
  void LogTelemetry(const char* level, const char* format, ...);
  ```
- Exception pattern:
  ```cpp
  try { ... }
  catch (const std::exception& e) { LogTelemetry("ERROR", "Operation failed: %s", e.what()); }
  catch (...) { LogTelemetry("ERROR", "Operation failed: Unknown SEH/untyped exception"); }
  ```

## Code Layout
- `launcher-rust/src/vault.rs` — Founder password authentication & vault storage
- `launcher-rust/src/mods.rs` — Mod hashing and workshop integrity
- `shared/src/crypto.rs` — Shared cryptographic primitives
- `server/src/session.rs` — Session store and base username anchoring
- `server/src/main.rs` — Signal handlers, chat routing, `/updatetag` command processing
- `client/src/gui.cpp` — In-game overlay rendering, convoy sync, admin inspection
- `client/src/telemetry.cpp` — Game memory telemetry bridge and exception handling
- `client/src/hook.cpp` — WndProc message hook and hotkey interceptor
- `src/` & `launcher-gui/src/` — Web UI assets (the native Rust launcher serves these)
- `launcher-gui/server.js` — Edge/WebView2 "app mode" HTTP sunucusu (native Rust launcher'ın webview'i yerine kullanılabilir)

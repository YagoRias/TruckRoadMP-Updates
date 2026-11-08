# Project: TruckRoadMP System Integrity & Hardening

## Architecture
- **Launcher Backend (`launcher-rust`)**: Native Rust desktop client manager, secure credential vault, mod verification pipeline (`mods.rs`), process launcher.
- **Shared Library (`shared`)**: Cryptographic primitives (`crypto.rs`), protocol packet structures (`packet.rs`), configuration and network models.
- **Dedicated Game Server (`server`)**: High-performance asynchronous multiplayer server, player session lifecycle, tag synchronization, anticheat validation, cross-platform signal management.
- **Client Native Hook (`client`)**: DirectX 11 overlay (`gui.cpp`), telemetry memory bridge (`telemetry.cpp`), window message dispatcher hook (`hook.cpp`).
- **Web UI & Electron Shell (`src/`, `launcher-gui/src/`, `launcher-gui/main.js`)**: Dual-source frontend assets and Electron wrapper.

## Feature Inventory
| # | Feature | Description | Milestone | Source |
|---|---------|-------------|-----------|--------|
| 1 | Dynamic Founder Password | Replace static `"TruckRoadFounder2026!"` in `launcher-rust/src/vault.rs` with dynamic secure generation / environment variable | M1 | R1 (vault.rs) |
| 2 | Genuine RFC 1321 MD5 | Replace `md5_dummy` (truncated SHA-256) in `launcher-rust/src/mods.rs` with authentic streaming MD5 in `shared/src/crypto.rs` | M1 | R1 (mods.rs) |
| 3 | `/updatetag` Sender Restriction | Restrict ChatPacket `sender_name` on `/updatetag` to verified `base_username` stored in `PlayerSession` | M1 | R1 (server/main.rs) |
| 4 | Linux Signal Handler Compatibility | Implement working signal handling across both Linux (`POSIX_HANDLER`) and Windows (`HANDLER`) | M1 | R1 (server/main.rs) |
| 5 | Launcher GUI Import Cleanup | Remove dead module imports (`hash-pool`, `steam-discovery`, `session-ticket`) in `launcher-gui/main.js` | M1 | Explorer 3 Survey |
| 6 | Convoy Real Data Stream | Remove static `"Medical Vaccines"` demo cargo in `client/src/gui.cpp` and bind to `SiiInjector::get().get_active_job()` | M2 | R2 (gui.cpp) |
| 7 | Admin Mock Data & Ticks Removal | Eliminate fake admin reports and synthetic 60s demo scrubber in `client/src/gui.cpp`, replacing with live vehicle telemetry inspection | M2 | R2 (gui.cpp) |
| 8 | Telemetry Exception Logging | Replace 4 bare `catch (...)` blocks in `client/src/telemetry.cpp` with `LogTelemetry` and typed exception logging | M2 | R2 (telemetry.cpp) |
| 9 | F11 Hotkey Interception | Intercept and swallow `VK_F11` in `client/src/hook.cpp` ensuring F11 opens no windows/widgets, keeping controls in TAB menu | M2 | R2 (F11/TAB) |
| 10 | Dual-Source UI Synchronization | Maintain 100% SHA-256 parity between `src/` and `launcher-gui/src/` | M2 | R2 (dual-source) |
| 11 | Full Workspace Verification & Walkthrough | Pass `cargo test --workspace`, Linux cross-compile, Client Release build, and update `walkthrough.md` | M3 | R3 & Acceptance Criteria |

## Milestones
| # | Name | Scope | Dependencies | Status |
|---|------|-------|-------------|--------|
| M1 | Security & Authenticity Hardening | `vault.rs`, `mods.rs`, `shared/src/crypto.rs`, `server/src/session.rs`, `server/src/main.rs`, `launcher-gui/main.js` | Initial Survey | DONE |
| M2 | Client & Interface Integrity | `client/src/gui.cpp`, `client/src/telemetry.cpp`, `client/src/hook.cpp`, dual-source UI sync | M1 | DONE |
| M3 | Verification, Audit & Walkthrough | Full test execution, Linux cross-compilation, client build, forensic audit, `walkthrough.md` | M1, M2 | DONE |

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
- `src/` & `launcher-gui/src/` — Dual-source web UI assets
- `launcher-gui/main.js` — Electron main entry point

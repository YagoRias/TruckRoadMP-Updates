# TruckRoadMP - System Architecture & Technical Blueprint

This document details the architectural design, component separation, and network data flow for **TruckRoadMP**, an independent custom multiplayer platform for Euro Truck Simulator 2 (ETS2).

---

## 1. High-Level Architectural Diagram

```
+--------------------------------------------------------------------------+
|                        TruckRoad Multiplayer Ecosystem                  |
+--------------------------------------------------------------------------+

                  [ Steam: Euro Truck Simulator 2 ]
                                 |
                                 v
                     [ truckroad-launcher.exe ]
                  - Detects eurotrucks2.exe (x64)
                  - Allocates remote memory in game
                  - Injects TruckRoadClient.dll via CreateRemoteThread
                                 |
                                 v
+--------------------------------------------------------------------------+
|                 In-Game Client (TruckRoadClient.dll)                     |
|                                                                          |
|  +--------------------+   +---------------------+   +-----------------+  |
|  | DirectX 11 Hook    |   | Telemetry Reader    |   | UDP Net Client  |  |
|  | - IDXGISwapChain   |   | - Shared Memory     |   | - 30 Hz Sync    |  |
|  | - ImGui HUD        |   |   (SCSTelemetrySDK) |   | - Chat Stream   |  |
|  | - TAB Player List  |   | - XYZ, Speed, Pitch |   | - Ping / Pong   |  |
|  | - Chat & Radar     |   |   Yaw, Lights, Horn |   | - AOI Tracking  |  |
|  +--------------------+   +---------------------+   +-----------------+  |
+--------------------------------------------------------------------------+
                                 ^
                                 |  UDP Binary Packets (Port 7777)
                                 v
+--------------------------------------------------------------------------+
|                     Dedicated Server (truckroad-server.exe)             |
|                                                                          |
|  +--------------------------------------------------------------------+  |
|  | Session Manager: Auth, Unique IDs, Timeouts, Latency Tracking     |  |
|  +--------------------------------------------------------------------+  |
|  | Spatial Grid Partitioning (AOI - Area of Interest, 500m Cells):   |  |
|  | - Queries only nearby players within 800m                          |  |
|  | - Filters out irrelevant distant traffic across Europe             |  |
|  +--------------------------------------------------------------------+  |
|  | Chat Broker: Global Broadcast + Local 250m Proximity Routing       |  |
|  +--------------------------------------------------------------------+  |
+--------------------------------------------------------------------------+
```

---

## 2. Core Components

### A. Dedicated Server (`server/`)
- **Language:** Rust (Zero-allocation fast UDP networking).
- **Tick Rate:** 30 Hz (33.3 ms tick interval).
- **Area-of-Interest (AOI) Engine:**
  - In ETS2, the world spans thousands of kilometers.
  - Sending all players' packets to everyone causes $O(N^2)$ bandwidth blowup.
  - The `SpatialGrid` partitions the coordinate space into 500m cells.
  - Each tick, the server only distributes updates to players in adjacent cells within the 800m radius.

### B. In-Game Hook & Client (`client/`)
- **Language:** C++17.
- **Hooking:** MinHook on `IDXGISwapChain::Present` (VMT index 8) and `IDXGISwapChain::ResizeBuffers` (VMT index 13).
- **UI System:** Dear ImGui overlay directly integrated with DirectX 11 rendering pipeline and hooked `WndProc`.
- **Keyboard Shortcuts:**
  - `TAB`: Online Player List & Proximity Radar.
  - `T`: Multiplayer Chat (Global & Local channels).
  - `TAB`: Player list with integrated TruckersMP action bar (**AYARLAR** button opens settings modal).
  - `Right-Click`: Toggles cursor mode to click TAB action buttons.
  - `ESC`: Close active UI overlays.

### C. Launcher & Injector (`launcher/`)
- **Language:** Rust.
- **Functions:**
  - Scans active Windows processes for `eurotrucks2.exe`.
  - If not running, launches ETS2 via Steam URI (`steam://rungameid/227300`).
  - Injects `TruckRoadClient.dll` safely into the game process.

---

## 3. Road to Full Remote Actor Spawning (Prism3D Engine)

For remote players to physically appear as 3D truck models inside the game world:
1. **Telemetry & Hooking:** Currently implemented.
2. **Actor Factory Hooking:**
   - In Prism3D, AI traffic is spawned by the engine's traffic manager (`traffic_vehicle_actor`).
   - By hooking the actor creation routine in `eurotrucks2.exe`, we can spawn "dummy" truck actors assigned to remote player IDs.
   - On each `PlayerSyncPacket` received from the server, we update the dummy actor's coordinate matrix and wheel rotation angles.

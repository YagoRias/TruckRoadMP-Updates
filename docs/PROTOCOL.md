# TruckRoadMP - Binary Network Protocol Specification

All packets use binary little-endian encoding, tightly packed (`#pragma pack(push, 1)` in C++, `#[repr(C, packed)]` in Rust).

---

## 1. Magic Header & Types

- **Magic:** `0x504D5254` ("TRMP" in Little-Endian)
- **Version:** `1`

| Type ID | Name | Direction | Description |
|---|---|---|---|
| `0x01` | `HandshakeRequest` | Client -> Server | Connect request with player name & steam ID |
| `0x02` | `HandshakeResponse`| Server -> Client | Status, assigned ID, tick rate, AOI radius |
| `0x03` | `Ping` | Client -> Server | Latency ping with timestamp |
| `0x04` | `Pong` | Server -> Client | Response with matched sequence & timestamp |
| `0x05` | `PlayerSync` | Bidirectional | Vehicle coordinates, orientation, speed, lights |
| `0x06` | `PlayerSpawn` | Server -> Client | Remote player entered AOI |
| `0x07` | `PlayerDespawn` | Server -> Client | Remote player left AOI |
| `0x08` | `ChatMessage` | Bidirectional | Text messages across Global / Local channels |
| `0x09` | `Disconnect` | Bidirectional | Graceful disconnect notification |

---

## 2. Packet Structures

### `PlayerSyncPacket` (Type `0x05`)

| Field | Type | Size (Bytes) | Description |
|---|---|---|---|
| `magic` | `uint32` | 4 | `0x504D5254` |
| `packet_type` | `uint8` | 1 | `0x05` |
| `player_id` | `uint32` | 4 | Authoritative ID assigned by server |
| `sequence` | `uint32` | 4 | Frame sequence number |
| `timestamp_ms` | `uint32` | 4 | Game timestamp |
| `pos_x` | `float64` | 8 | In-game world coordinate X |
| `pos_y` | `float64` | 8 | In-game world coordinate Y (Altitude) |
| `pos_z` | `float64` | 8 | In-game world coordinate Z |
| `heading` | `float32` | 4 | Steering orientation / Yaw |
| `pitch` | `float32` | 4 | Vehicle pitch |
| `roll` | `float32` | 4 | Vehicle roll |
| `speed_kph` | `float32` | 4 | Speed in km/h |
| `steer_angle` | `float32` | 4 | Steering angle (-1.0 to 1.0) |
| `flags` | `uint32` | 4 | Vehicle lights & status bitmask |
| `truck_model_id`| `char[16]` | 16 | Truck identifier string |

---

## 3. Light & Status Bitflags

```
Bit 0: Left Blinker
Bit 1: Right Blinker
Bit 2: Parking Lights
Bit 3: Low Beam
Bit 4: High Beam
Bit 5: Beacon Lights
Bit 6: Brake Lights
Bit 7: Reverse Lights
Bit 8: Hazard Warning Flashers
Bit 9: Trailer Attached
Bit 10: Horn Active
Bit 11: Air Horn Active
Bit 12: Wipers Active
```

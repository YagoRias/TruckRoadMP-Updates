#pragma once

#include "protocol.hpp"
#include "protocol_guard.hpp"
#include "telemetry.hpp"

#include <cstdint>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

namespace TruckRoad {

/// Parsed representation of a remote vehicle's complete configuration.
struct VehicleCustomizationInfo {
    std::string truck_model;              // e.g. "scania.s_2016"
    std::string trailer_model;            // e.g. "krone.profiliner"
    std::string trailer_body_type;        // e.g. "curtain_sider" (from the game)
    std::string trailer_definition;       // e.g. "krone.profiliner" (from the game)
    std::string truck_config_id;          // game side configuration identifier
    uint8_t cabin_type = 0;               // 0=Normal, 1=Highline, 2=Topline
    uint8_t chassis_type = 0;             // 0=4x2, 1=6x2, 2=6x4, 3=8x4
    uint8_t wheel_type = 0;
    uint8_t paint_type = 0;
    uint8_t color_r = 220;
    uint8_t color_g = 38;
    uint8_t color_b = 38;
    /// Definition paths of every selected part (accessories, bumpers, led bars,
    /// wheels, plate, cabin equipment, trailer body, ...).
    std::vector<std::string> parts;

    bool operator==(const VehicleCustomizationInfo& other) const;
    bool operator!=(const VehicleCustomizationInfo& other) const { return !(*this == other); }
};

/// Full vehicle configuration synchronisation.
///
/// The local configuration is read from the game's own export output
/// ("cheat export_truck" / "cheat export_trailer" write the active vehicle to
/// "<Documents>/Euro Truck Simulator 2/home/exported_*.sii"). Every selected
/// part is transmitted with its original definition path.
///
/// The paths are applied verbatim on the receiving side - there is no DLC
/// ownership check and no proxy/fallback model - so a Krone or Schwarzmueller
/// trailer, a tuning pack or a led bar shows up in its original shape even on
/// clients that do not own the DLC. Only parts that are not present in the
/// local game archives at all are skipped (safe guard), the rest of the
/// vehicle keeps loading normally.
class VehicleCustomizationSync {
public:
    static VehicleCustomizationSync& get() {
        static VehicleCustomizationSync instance;
        return instance;
    }

    /// Asks the game to export the active truck and trailer (main thread only).
    void request_export();

    /// Reads the exported configuration and builds the wire blob. Returns an
    /// empty string when nothing has been exported yet.
    std::string build_local_blob(const VehicleTelemetryData& telemetry);

    /// Splits a blob into UDP sized protocol chunks.
    static std::vector<VehicleCustomizationPacket> build_chunks(const std::string& blob, uint32_t player_id);

    /// Parses a received blob back into the structured configuration.
    static bool parse_blob(const std::string& blob, VehicleCustomizationInfo& out_info);

    /// Safe guard: checks whether a definition path exists in the local game
    /// archives (base + DLC + mod folders). Unknown paths are skipped instead
    /// of breaking the whole vehicle.
    static bool is_part_available(const std::string& def_path);

    /// Removes the parts that are not available locally, keeping the vehicle
    /// itself and every other accessory intact.
    static VehicleCustomizationInfo filter_unavailable_parts(const VehicleCustomizationInfo& info);

    /// FNV-1a hash of a blob (used for change detection).
    static uint32_t hash_blob(const std::string& blob);

    /// Clamps the untrusted wire payload length to the real capacity of the
    /// payload array. A malicious server can announce up to 65535 bytes while
    /// the payload array only holds VEHICLE_*_CHUNK_SIZE bytes.
    static size_t clamp_payload_len(uint16_t wire_len, size_t capacity) {
        return guard::clamp_payload_len(wire_len, capacity);
    }

    /// Validates the chunk index / chunk count pair against the protocol
    /// maximum. A chunk with an out of range index or count is dropped.
    static bool validate_chunk_range(uint8_t chunk_index, uint8_t chunk_count, uint8_t max_chunks) {
        return guard::validate_chunk_range(chunk_index, chunk_count, max_chunks);
    }

    /// Per player reassembly buffer for incoming chunks.
    struct PendingBlob {
        std::string data;
        uint8_t received = 0;
        uint8_t expected = 0;
        uint32_t hash = 0;
        uint64_t last_update = 0;
        /// Bit mask of the chunks that were already received (max. 96 chunks).
        /// A duplicated chunk must not count towards the "blob complete" test.
        uint32_t received_mask[3] = { 0, 0, 0 };
    };

    /// Feeds a received chunk into the reassembly buffer. Returns the complete
    /// blob once every chunk arrived.
    bool accumulate(uint32_t player_id, const VehicleCustomizationPacket& pkt, std::string& out_blob);

    // ---------------------------------------------------------------------
    // Vehicle definition transfer (the raw .sii the game exports)
    // ---------------------------------------------------------------------

    /// Reads the exported vehicle definition of the local truck or trailer.
    /// stream_id 0 = truck (.sii), 1 = trailer (.sii). Empty when the game has
    /// not exported it yet.
    static std::string read_exported_definition(uint8_t stream_id);

    /// Splits a vehicle definition into UDP sized protocol chunks.
    static std::vector<VehicleDefinitionPacket> build_definition_chunks(const std::string& definition,
                                                                        uint8_t stream_id,
                                                                        uint32_t player_id);

    /// Reassembles a received vehicle definition.
    bool accumulate_definition(uint32_t player_id, const VehicleDefinitionPacket& pkt, std::string& out_definition);

    /// Number of partially reassembled customization blobs (diagnostics).
    size_t pending_transfer_count();
    /// Number of partially reassembled vehicle definitions (diagnostics).
    size_t pending_definition_count();

    /// Writes a received vehicle definition into the game's home directory so the
    /// engine can load it (the file name is derived from the player id).
    static bool stage_definition_file(uint32_t player_id, uint8_t stream_id, const std::string& definition);

private:
    VehicleCustomizationSync() = default;
    ~VehicleCustomizationSync() = default;

    /// Maximum number of partially reassembled blobs that are kept alive.
    static constexpr size_t kMaxPendingEntries = 64;
    /// A partially reassembled blob is dropped when it was not updated for
    /// this long (protects against a hostile server that never completes a
    /// transfer and against an unbounded memory growth).
    static constexpr uint64_t kPendingEntryTimeoutMs = 30000;

    /// Marks a chunk as received. Returns false when the chunk was already
    /// received (duplicate).
    static bool mark_chunk_received(PendingBlob& pending, uint8_t chunk_index);
    /// Removes the entries that were not updated for kPendingEntryTimeoutMs.
    void evict_stale_locked(uint64_t now);

    /// Guards every mutable member below. The reassembly runs in the NETWORK
    /// thread (accumulate / accumulate_definition) while request_export() and
    /// build_local_blob() run in the RENDER thread - without this lock the
    /// std::vector of pending blobs can be corrupted by a concurrent
    /// push_back / erase.
    std::mutex m_mutex;

    uint64_t m_last_export_request = 0;
    uint64_t m_last_export_file_time = 0;
    std::vector<std::pair<uint32_t, PendingBlob>> m_pending;
    /// Reassembly buffers for the chunked vehicle definitions (key: player id,
    /// second: stream id 0 = truck, 1 = trailer).
    std::vector<std::tuple<uint32_t, uint8_t, PendingBlob>> m_pending_definitions;
};

/// Helper: extracts the game install root (the folder that contains "base").
std::string get_game_root();

/// Helper: resolves the ETS2/ATS "home" directory (Documents/<Game>/home).
std::string get_game_home_dir();

} // namespace TruckRoad

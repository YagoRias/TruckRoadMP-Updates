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
    /// Defers automatically while in main menu / loading screen so the cooldown
    /// is never wasted before entering the driving world.
    void request_export();

    /// Explicit world-aware export trigger: immediately exports truck (and
    /// trailer when attached) on world entry and on trailer couple transitions.
    void request_export(bool world_ready, bool has_trailer);

    /// Writes the verified vanilla SCS base-game truck `.sii` template
    /// (`scania.s_2016`, 55/55 paths verified in ETS2 `def.scs`) to
    /// `<home>\truckroad_fallback_truck.sii` and returns
    /// `"/home/truckroad_fallback_truck.sii"` (empty on ATS or if `<home>` is unavailable).
    static std::string ensure_vanilla_fallback_truck_staged();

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
    uint64_t m_last_trailer_export_request = 0;
    uint64_t m_last_export_file_time = 0;
    uint64_t m_world_entry_export_mtime = 0;
    bool m_was_world_ready = false;
    bool m_last_has_trailer = false;
    bool m_exported_since_world_entry = false;
    std::vector<std::pair<uint32_t, PendingBlob>> m_pending;
    /// Reassembly buffers for the chunked vehicle definitions (key: player id,
    /// second: stream id 0 = truck, 1 = trailer).
    std::vector<std::tuple<uint32_t, uint8_t, PendingBlob>> m_pending_definitions;
};

/// Helper: extracts the game install root (the folder that contains "base").
std::string get_game_root();

/// Helper: resolves the ETS2/ATS Prism3D `/home` directory
/// (`Documents\Euro Truck Simulator 2` or `Documents\American Truck Simulator`).
std::string get_game_home_dir();

/// Verified minimal vanilla SCS base-game ETS2 truck `.sii` (`scania.s_2016`
/// 4x2 Highline from `def.scs` `def/vehicle/truck_desktop/scania_s_2016.sii`).
/// All 55 `/def/vehicle/...` paths are verified present in base ETS2 `def.scs`
/// with zero DLC dependencies.
inline const char* vanilla_fallback_truck_sii() {
    return
        "SiiNunit\n"
        "{\n"
        "vehicle : truckroad_fallback_truck {\n"
        "\taccessories[]: .data\n"
        "\taccessories[]: .chassis\n"
        "\taccessories[]: .cabin\n"
        "\taccessories[]: .transm\n"
        "\taccessories[]: .headl\n"
        "\taccessories[]: .interior\n"
        "\taccessories[]: .engine\n"
        "\taccessories[]: .badge\n"
        "\taccessories[]: .c_badge\n"
        "\taccessories[]: .doorhndl\n"
        "\taccessories[]: .doorstep\n"
        "\taccessories[]: .exhaust_l\n"
        "\taccessories[]: .f_badge\n"
        "\taccessories[]: .f_bumper\n"
        "\taccessories[]: .f_disc\n"
        "\taccessories[]: .f_fender\n"
        "\taccessories[]: .f_fendr_chs\n"
        "\taccessories[]: .f_hub\n"
        "\taccessories[]: .f_inlay_cab\n"
        "\taccessories[]: .f_inlay_chs\n"
        "\taccessories[]: .f_intake_cab\n"
        "\taccessories[]: .f_intake_chs\n"
        "\taccessories[]: .f_intk_b_cab\n"
        "\taccessories[]: .f_intk_b_chs\n"
        "\taccessories[]: .f_light_bmp\n"
        "\taccessories[]: .f_light_chs\n"
        "\taccessories[]: .f_light_mid\n"
        "\taccessories[]: .f_light_top\n"
        "\taccessories[]: .f_logo\n"
        "\taccessories[]: .f_mirror\n"
        "\taccessories[]: .f_wnd_frame\n"
        "\taccessories[]: .fnuts\n"
        "\taccessories[]: .ftire\n"
        "\taccessories[]: .intlight_bck\n"
        "\taccessories[]: .intlight_bgr\n"
        "\taccessories[]: .mirror\n"
        "\taccessories[]: .paint\n"
        "\taccessories[]: .r_bumper\n"
        "\taccessories[]: .r_chs_cover\n"
        "\taccessories[]: .r_disc\n"
        "\taccessories[]: .r_fender\n"
        "\taccessories[]: .r_fendr_top\n"
        "\taccessories[]: .r_hub\n"
        "\taccessories[]: .r_light\n"
        "\taccessories[]: .r_mudflap\n"
        "\taccessories[]: .r_nuts\n"
        "\taccessories[]: .r_tire\n"
        "\taccessories[]: .s_badge\n"
        "\taccessories[]: .s_mirror\n"
        "\taccessories[]: .s_panel\n"
        "\taccessories[]: .sideskirt\n"
        "\taccessories[]: .steering_w\n"
        "\taccessories[]: .sunshld\n"
        "\taccessories[]: .tank\n"
        "\taccessories[]: .trlr_cables\n"
        "}\n"
        "vehicle_accessory : .data {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/data.sii\"\n"
        "}\n"
        "vehicle_accessory : .chassis {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/chassis/4x2.sii\"\n"
        "}\n"
        "vehicle_accessory : .cabin {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/cabin/highline.sii\"\n"
        "}\n"
        "vehicle_accessory : .transm {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/transmission/g38cm_r.sii\"\n"
        "}\n"
        "vehicle_accessory : .headl {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/head_light/led.sii\"\n"
        "}\n"
        "vehicle_accessory : .interior {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/interior/cab_s_high_smartdash_advanced_v8.sii\"\n"
        "}\n"
        "vehicle_accessory : .engine {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/engine/dc16_770.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .badge {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/badge/s770.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .c_badge {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/c_badge/empty.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .doorhndl {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/doorhndl/stock_p.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .doorstep {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/doorstep/shape1.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .exhaust_l {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/exhaust_l/sides_2.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_badge {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_badge/stock.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_bumper {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_bumper/hgh_p.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .f_disc {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/f_disc/front_disc_05.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_fender {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_fender/hgh_p_sensor.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_fendr_chs {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_fendr_chs/paint.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .f_hub {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/f_hub/front_hub_01.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_inlay_cab {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_inlay_cab/stock.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_inlay_chs {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_inlay_chs/stock.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_intake_cab {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_intake_cab/black_v8.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_intake_chs {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_intake_chs/black.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_intk_b_cab {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_intk_b_cab/epicblack.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_intk_b_chs {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_intk_b_chs/epicblack.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_light_bmp {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_light_bmp/modern.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_light_chs {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_light_chs/shape1_p.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_light_mid {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_light_mid/modern.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_light_top {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_light_top/modern_v8_paint.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_logo {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_logo/chrome.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_mirror {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_mirror/painted.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .f_wnd_frame {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/f_wnd_frame/stock.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .fnuts {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/f_nuts/front_nuts_01_steel.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .ftire {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/f_tire/1.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .intlight_bck {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/intlight_bck/intlight_v8.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .intlight_bgr {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/intlight_bgr/stock.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .mirror {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/mirror/painted.sii\"\n"
        "}\n"
        "vehicle_paint_job_accessory : .paint {\n"
        "\tmask_r_color: (1.000000, 0.000000, 0.000000)\n"
        "\tmask_g_color: (0.000000, 1.000000, 0.000000)\n"
        "\tmask_b_color: (0.000000, 0.000000, 1.000000)\n"
        "\tflake_color: (1.000000, 1.000000, 1.000000)\n"
        "\tflip_color: (0.045186, 0.102242, 0.407240)\n"
        "\tbase_color: (0.401978, 0.571125, 1.000000)\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/paint_job/color0m.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .r_bumper {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/r_bumper/stock_p.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .r_chs_cover {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/r_chs_cover/stock_4x2.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .r_disc {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/r_disc/rear_disc_01.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .r_fender {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/r_fender/4x2_p.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .r_fendr_top {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/r_fendr_top/4x2_p.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .r_hub {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/r_hub/rear_hub_01.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .r_light {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/r_light/led.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .r_mudflap {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/r_mudflap/scania_v8.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .r_nuts {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/r_nuts/rear_nuts_01_steel.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .r_tire {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/r_tire/1.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .s_badge {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/s_badge/v8.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .s_mirror {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/s_mirror/painted.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .s_panel {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/s_panel/chrome.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .sideskirt {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/sideskirt/4x2_p_v8_2.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .steering_w {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/steering_w/v8.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .sunshld {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/sunshld/sunshield_01.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .tank {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/tank/4x2_1290.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .trlr_cables {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/trlr_cables/stock.sii\"\n"
        "}\n"
        "}\n";
}

} // namespace TruckRoad

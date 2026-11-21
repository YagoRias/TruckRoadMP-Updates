#pragma once

#include <cstdint>
#include <string>
#include <chrono>
#include <winsock2.h>
#include <windows.h>

namespace TruckRoad {

struct VehicleTelemetryData {
    bool connected = false;
    bool in_game = true;
    bool game_paused = false;
    uint32_t game_time = 0;

    bool is_driving_active() const {
        return !game_paused;
    }

    // Spatial Position & Orientation
    double pos_x = 0.0;
    double pos_y = 0.0;
    double pos_z = 0.0;
    float heading = 0.0f; // Yaw (degrees 0..360)
    float pitch = 0.0f;
    float roll = 0.0f;

    // Movement & Controls
    float speed_kph = 0.0f;
    float steer_angle = 0.0f;
    float engine_rpm = 0.0f;
    int32_t gear = 0;

    // SCS Telemetry Service / Parking / Map-Scale Indicators
    // (Verified offsets in scsTelemetryMap_s: common_f.scale=700,
    //  truck_b.parkBrake=1566, electricEnabled=1575, engineEnabled=1576,
    //  special_b.ferry=4306, train=4307, refuel=4308)
    float local_scale = 0.0f;          ///< Map time scale (3.0 city/depot, 19.0 ETS2 / 20.0 ATS highway)
    bool  park_brake = false;          ///< Parking brake engaged
    bool  electric_enabled = true;     ///< Truck ignition / electrical power on
    bool  engine_enabled = true;       ///< Truck engine running
    bool  special_ferry = false;       ///< Active ferry boarding / crossing event
    bool  special_train = false;       ///< Active train shuttle event
    bool  special_refuel = false;      ///< Active fuel station event
    bool  in_service_or_garage = false;///< Derived in-service / garage / depot stop state

    // State Bitflags (TruckRoad::FLAG_*)
    uint32_t flags = 0;

    // Extended light state (TruckRoad::LSTATE_*). The classic FLAG_* bitmask
    // above stays for backwards compatibility; these bits carry the remaining
    // lamp states needed to reproduce a remote truck exactly.
    uint32_t light_state = 0;

    // Wheel / trailer articulation - for exact visual replication of remote
    // trucks. `wheel_rotation` is the accumulated wheel spin angle in radians.
    float wheel_rotation = 0.0f;
    float trailer_yaw = 0.0f;      // trailer articulation vs truck heading (degrees)
    float trailer_pitch = 0.0f;    // trailer pitch/roll (degrees)
    double trailer_pos_x = 0.0;
    double trailer_pos_y = 0.0;
    double trailer_pos_z = 0.0;

    // ── Trailer (MEASURED) ────────────────────────────────────────────────
    // The telemetry map carries a dedicated trailer zone (zone 14) with the
    // REAL world position and rotation of the coupled trailer. The
    // articulation above is therefore measured, not derived - every client
    // sees exactly the same trailer angle.
    bool  trailer_measured = false;      ///< true when the values are real
    char  trailer_body_type[32] = {0};   ///< "curtain_sider", "box", "tipper", ...
    char  trailer_definition[64] = {0};  ///< "krone.profiliner", "schwarzmuller.ebi", ...
    char  trailer_brand[32] = {0};       ///< "krone", "schwarzmuller", ...
    uint8_t trailer_wheel_count = 0;     ///< number of wheels of the trailer
    float trailer_wheel_radius = 0.0f;   ///< the wheel radius of the trailer (m)

    // Wear / Damage (0.0f = 0% to 1.0f = 100%)
    float wear_engine = 0.0f;
    float wear_transmission = 0.0f;
    float wear_cabin = 0.0f;
    float wear_chassis = 0.0f;
    float wear_wheels = 0.0f;
    float wear_trailer = 0.0f;

    // Identifiers
    char truck_make[32] = {0};
    char truck_model[32] = {0};
    char trailer_model[32] = {0};
};

class TelemetryReader {
public:
    TelemetryReader();
    ~TelemetryReader();

    bool initialize();
    void shutdown();
    bool update(VehicleTelemetryData& out_data);
    bool repair_vehicle(VehicleTelemetryData& telemetry);
    void apply_server_rollback(double x, double y, double z, float heading_deg, float speed_kph, VehicleTelemetryData* out_data = nullptr);

private:
    HANDLE m_file_mapping = nullptr;
    void* m_mapped_view = nullptr;
    std::string m_map_name;
    bool m_is_writable = false;
    bool m_is_v4_layout = false;
    /// Size of the mapped telemetry block. The trailer zone is only read when
    /// the map is large enough to contain it (offset 6000 + 1560 bytes).
    size_t m_mapped_size = 0;
    /// Determines the size of the mapped telemetry block.
    void QueryMappedSize();
    std::chrono::steady_clock::time_point m_last_init_retry{};

    // Baseline offsets for vehicle wear (allows 0% damage even when underlying buffer is read-only)
    float m_baseline_wear_engine = 0.0f;
    float m_baseline_wear_transmission = 0.0f;
    float m_baseline_wear_cabin = 0.0f;
    float m_baseline_wear_chassis = 0.0f;
    float m_baseline_wear_wheels = 0.0f;
    float m_baseline_wear_trailer = 0.0f;

    // Virtual position fallback (prevents 0,0,0 coordinate lock when shared memory is absent)
    double m_virtual_x = 12450.0;
    double m_virtual_y = 45.0;
    double m_virtual_z = -38900.0;
    float m_virtual_heading = 45.0f;
    float m_virtual_speed = 0.0f;
    std::chrono::steady_clock::time_point m_last_virtual_time{};
    bool m_virtual_time_valid = false;
    bool m_virtual_initialized = false;
};

} // namespace TruckRoad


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

    // State Bitflags (TruckRoad::FLAG_*)
    uint32_t flags = 0;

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


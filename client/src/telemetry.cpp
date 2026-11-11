#include "telemetry.hpp"
#include "protocol.hpp"
#include "sii_injector.hpp"
#include <iostream>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <cstdarg>
#include <chrono>
#include <ctime>
#include <vector>

namespace TruckRoad {

static std::vector<std::string> GetTelemetryLogPaths() {
    std::vector<std::string> paths;
    paths.push_back("truckroad_client.log");

    char userProfile[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("USERPROFILE", userProfile, sizeof(userProfile)) > 0) {
        paths.push_back(std::string(userProfile) + "\\Desktop\\truckroad_client.log");
    }

    char appData[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("APPDATA", appData, sizeof(appData)) > 0) {
        paths.push_back(std::string(appData) + "\\truckroad-launcher\\client.log");
    }

    return paths;
}

void LogTelemetry(const char* level, const char* format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    char timeBuf[32] = { 0 };
    std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M:%S", std::localtime(&tt));

    std::string formatted = "[" + std::string(timeBuf) + "] [Telemetry] [" + std::string(level) + "] " + std::string(buffer);

    OutputDebugStringA((formatted + "\n").c_str());

    for (const auto& p : GetTelemetryLogPaths()) {
        try {
            std::ofstream ofs(p, std::ios::app);
            if (ofs.is_open()) {
                ofs << formatted << "\n";
            }
        } catch (...) {}
    }
}

void LogTelemetry(const std::string& msg, bool is_error = false) {
    LogTelemetry(is_error ? "ERROR" : "INFO", "%s", msg.c_str());
}

// Standard SCS Telemetry SDK v100 buffer offsets
// Compatible with ETSSharedMemoryMapPlugin64v3 and scs-telemetry (SCSTelemetrySharedv4_eut2)
#pragma pack(push, 1)
struct SCSTelemetryHeader {
    uint8_t sdkActive;
    uint8_t placeholder[3];
    uint8_t paused;
    uint8_t placeholder2[3];
    uint64_t time;
    uint64_t simulatedTime;
    uint64_t renderTime;
    int64_t multiplayerTimeOffset;
};
#pragma pack(pop)

TelemetryReader::TelemetryReader() = default;

TelemetryReader::~TelemetryReader() {
    shutdown();
}

bool TelemetryReader::initialize() {
    if (m_mapped_view) {
        return true;
    }

    const char* possible_names[] = {
        "Local\\SCSTelemetrySharedv4",
        "SCSTelemetrySharedv4",
        "Local\\SCSTelemetrySharedv4_eut2",
        "SCSTelemetrySharedv4_eut2",
        "Local\\SCSTelemetrySharedv4_ats",
        "SCSTelemetrySharedv4_ats",
        "Local\\SCSTelemetry",
        "SCSTelemetry",
        "Local\\SimTelemetryETS2",
        "SimTelemetryETS2",
        "Local\\ETS2SharedMemory",
        "ETS2SharedMemory",
        "Local\\TruckRoad_VirtualTelemetry"
    };

    for (const char* name : possible_names) {
        // 1. Try Read+Write mapping first
        m_file_mapping = OpenFileMappingA(FILE_MAP_WRITE | FILE_MAP_READ, FALSE, name);
        if (!m_file_mapping) {
            m_file_mapping = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name);
        }
        if (m_file_mapping) {
            m_mapped_view = MapViewOfFile(m_file_mapping, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, 0);
            if (!m_mapped_view) {
                m_mapped_view = MapViewOfFile(m_file_mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0);
            }
            if (m_mapped_view) {
                m_map_name = name;
                m_is_writable = true;
                m_is_v4_layout = (m_map_name.find("SCSTelemetrySharedv4") != std::string::npos);
                return true;
            }
            CloseHandle(m_file_mapping);
            m_file_mapping = nullptr;
        }

        // 2. Fallback to read-only mapping
        m_file_mapping = OpenFileMappingA(FILE_MAP_READ, FALSE, name);
        if (m_file_mapping) {
            m_mapped_view = MapViewOfFile(m_file_mapping, FILE_MAP_READ, 0, 0, 0);
            if (m_mapped_view) {
                m_map_name = name;
                m_is_writable = false;
                m_is_v4_layout = (m_map_name.find("SCSTelemetrySharedv4") != std::string::npos);
                return true;
            }
            CloseHandle(m_file_mapping);
            m_file_mapping = nullptr;
        }
    }

    return false;
}

void TelemetryReader::shutdown() {
    if (m_mapped_view) {
        UnmapViewOfFile(m_mapped_view);
        m_mapped_view = nullptr;
    }
    if (m_file_mapping) {
        CloseHandle(m_file_mapping);
        m_file_mapping = nullptr;
    }
    m_is_writable = false;
    m_is_v4_layout = false;
}

bool TelemetryReader::update(VehicleTelemetryData& out_data) {
    bool has_shared_memory = false;

    auto now_tp = std::chrono::steady_clock::now();
    if (!m_mapped_view) {
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now_tp - m_last_init_retry).count() >= 1000) {
            m_last_init_retry = now_tp;
            initialize();
        }
    }

    bool sdkActive = false;
    bool paused = false;

    if (m_mapped_view) {
        const uint8_t* raw = static_cast<const uint8_t*>(m_mapped_view);
        if (raw) {
            try {
                sdkActive = (raw[0x00] != 0);
                paused = (raw[0x04] != 0);
                out_data.game_paused = (sdkActive && paused);

                // Priority 1: Check standard SCS Telemetry MMF layout (offset 2200 for coordinates, offset 948 for speed)
                // This matches scs-telemetry.dll in bin/ (which creates SCSTelemetrySharedv4 using scsTelemetryMap_s)
                double scs_x = *reinterpret_cast<const double*>(raw + 2200);
                double scs_y = *reinterpret_cast<const double*>(raw + 2208);
                double scs_z = *reinterpret_cast<const double*>(raw + 2216);

                bool has_scs_coords = std::isfinite(scs_x) && std::isfinite(scs_y) && std::isfinite(scs_z) &&
                                      (std::abs(scs_x) > 0.001 || std::abs(scs_z) > 0.001) &&
                                      std::abs(scs_x) < 2000000.0 && std::abs(scs_z) < 2000000.0;

                // Priority 2: Alternative MOZA raw buffer layout (offset 0x11d for coordinates)
                double v4_x = *reinterpret_cast<const double*>(raw + 0x11d);
                double v4_y = *reinterpret_cast<const double*>(raw + 0x125);
                double v4_z = *reinterpret_cast<const double*>(raw + 0x12d);
                bool has_v4_coords = !has_scs_coords && std::isfinite(v4_x) && std::isfinite(v4_y) && std::isfinite(v4_z) &&
                                     (std::abs(v4_x) > 0.001 || std::abs(v4_z) > 0.001) &&
                                     std::abs(v4_x) < 2000000.0 && std::abs(v4_z) < 2000000.0;

                if (has_scs_coords) {
                    out_data.pos_x = scs_x;
                    out_data.pos_y = scs_y;
                    out_data.pos_z = scs_z;

                    // Local in-game clock: common_ui.time_abs (Zone 2, offset 64) holds the
                    // in-game time in minutes. It is used to detect whether the local clock
                    // already matches the server clock before advancing it.
                    {
                        uint32_t time_abs = *reinterpret_cast<const uint32_t*>(raw + 64);
                        if (time_abs < 1440u) {
                            out_data.game_time = time_abs;
                            SiiInjector::get().report_local_clock(time_abs / 60, time_abs % 60);
                        }
                    }

                    // Speed (m/s -> km/h) at offset 948 (truck_f.speed)
                    float scs_speed_mps = *reinterpret_cast<const float*>(raw + 948);
                    if (std::isfinite(scs_speed_mps) && scs_speed_mps >= -60.0f && scs_speed_mps <= 250.0f) {
                        out_data.speed_kph = scs_speed_mps * 3.6f;
                    }

                    // Engine RPM at offset 952
                    float scs_rpm = *reinterpret_cast<const float*>(raw + 952);
                    if (std::isfinite(scs_rpm) && scs_rpm >= 0.0f && scs_rpm <= 6000.0f) {
                        out_data.engine_rpm = scs_rpm;
                    }

                    // Steering at offset 972 (gameSteer) or 956 (userSteer)
                    float scs_steer = *reinterpret_cast<const float*>(raw + 972);
                    if (!std::isfinite(scs_steer) || std::abs(scs_steer) < 0.0001f) {
                        scs_steer = *reinterpret_cast<const float*>(raw + 956);
                    }
                    if (std::isfinite(scs_steer) && scs_steer >= -1.5f && scs_steer <= 1.5f) {
                        out_data.steer_angle = scs_steer;
                    }

                    // Gear at offset 504
                    out_data.gear = *reinterpret_cast<const int32_t*>(raw + 504);

                    // Heading/Yaw in turns at offset 2232, Pitch at 2224, Roll at 2240
                    double scs_yaw   = *reinterpret_cast<const double*>(raw + 2232);
                    double scs_pitch = *reinterpret_cast<const double*>(raw + 2224);
                    double scs_roll  = *reinterpret_cast<const double*>(raw + 2240);
                    if (std::isfinite(scs_yaw)) {
                        float h_deg = (std::abs(scs_yaw) <= 1.0001)
                            ? static_cast<float>((1.0 - scs_yaw) * 360.0)
                            : static_cast<float>(scs_yaw);
                        while (h_deg < 0.0f) h_deg += 360.0f;
                        while (h_deg >= 360.0f) h_deg -= 360.0f;
                        out_data.heading = h_deg;
                    }
                    if (std::isfinite(scs_pitch)) {
                        out_data.pitch = (std::abs(scs_pitch) <= 1.0001) ? static_cast<float>(scs_pitch * 360.0) : static_cast<float>(scs_pitch);
                    }
                    if (std::isfinite(scs_roll)) {
                        out_data.roll = (std::abs(scs_roll) <= 1.0001) ? static_cast<float>(scs_roll * 360.0) : static_cast<float>(scs_roll);
                    }

                    // Lights & Signals bitmask from Zone 5 (offset 1566: truck_b)
                    uint32_t scs_flags = 0;
                    if (raw[1578] || raw[1580]) scs_flags |= FLAG_BLINKER_LEFT;
                    if (raw[1579] || raw[1581]) scs_flags |= FLAG_BLINKER_RIGHT;
                    if (raw[1588]) scs_flags |= FLAG_LIGHTS_HAZARD;
                    if (raw[1582]) scs_flags |= FLAG_LIGHTS_PARKING;
                    if (raw[1583]) scs_flags |= FLAG_LIGHTS_BEAM_LOW;
                    if (raw[1584]) scs_flags |= FLAG_LIGHTS_BEAM_HIGH;
                    if (raw[1585]) scs_flags |= FLAG_LIGHTS_BEACON;
                    if (raw[1586]) scs_flags |= FLAG_LIGHTS_BRAKE;
                    if (raw[1587]) scs_flags |= FLAG_LIGHTS_REVERSE;
                    if (raw[1577]) scs_flags |= FLAG_WIPERS;
                    out_data.flags = scs_flags;

                    // Brand and Model from Zone 9 (offset 2300 and 2428)
                    const char* brand_str = reinterpret_cast<const char*>(raw + 2300);
                    const char* model_str = reinterpret_cast<const char*>(raw + 2428);
                    if (brand_str[0] != '\0') strncpy_s(out_data.truck_make, brand_str, sizeof(out_data.truck_make) - 1);
                    if (model_str[0] != '\0') strncpy_s(out_data.truck_model, model_str, sizeof(out_data.truck_model) - 1);

                } else if (has_v4_coords) {
                    out_data.pos_x = v4_x;
                    out_data.pos_y = v4_y;
                    out_data.pos_z = v4_z;

                    char brand_id[33] = {0};
                    char model_id[33] = {0};
                    memcpy(brand_id, raw + 0x01, 32);
                    memcpy(model_id, raw + 0x41, 32);
                    if (brand_id[0] != '\0') strncpy_s(out_data.truck_make, brand_id, sizeof(out_data.truck_make) - 1);
                    if (model_id[0] != '\0') strncpy_s(out_data.truck_model, model_id, sizeof(out_data.truck_model) - 1);

                    float raw_heading = *reinterpret_cast<const float*>(raw + 0x135);
                    float raw_pitch   = *reinterpret_cast<const float*>(raw + 0x139);
                    float raw_roll    = *reinterpret_cast<const float*>(raw + 0x13d);
                    if (std::isfinite(raw_heading)) {
                        float h_deg = (std::abs(raw_heading) <= 1.0001f) ? ((1.0f - raw_heading) * 360.0f) : raw_heading;
                        while (h_deg < 0.0f) h_deg += 360.0f;
                        while (h_deg >= 360.0f) h_deg -= 360.0f;
                        out_data.heading = h_deg;
                    }
                    if (std::isfinite(raw_pitch)) out_data.pitch = (std::abs(raw_pitch) <= 1.0001f) ? (raw_pitch * 360.0f) : raw_pitch;
                    if (std::isfinite(raw_roll)) out_data.roll = (std::abs(raw_roll) <= 1.0001f) ? (raw_roll * 360.0f) : raw_roll;

                    float speed_mps = *reinterpret_cast<const float*>(raw + 0x1bd);
                    if (std::isfinite(speed_mps) && speed_mps >= -60.0f && speed_mps <= 200.0f) {
                        out_data.speed_kph = speed_mps * 3.6f;
                    }
                    float rpm = *reinterpret_cast<const float*>(raw + 0x1c1);
                    if (std::isfinite(rpm) && rpm >= 0.0f && rpm <= 5000.0f) out_data.engine_rpm = rpm;
                    out_data.gear = *reinterpret_cast<const int32_t*>(raw + 0x1c5);
                    float eff_steer = *reinterpret_cast<const float*>(raw + 0x1dd);
                    float inp_steer = *reinterpret_cast<const float*>(raw + 0x1cd);
                    float steer_val = (std::isfinite(eff_steer) && std::abs(eff_steer) > 0.0001f) ? eff_steer : inp_steer;
                    if (std::isfinite(steer_val) && steer_val >= -1.5f && steer_val <= 1.5f) out_data.steer_angle = steer_val;

                    uint32_t lights_mask = 0;
                    if (raw[0x230]) lights_mask |= FLAG_BLINKER_LEFT;
                    if (raw[0x231]) lights_mask |= FLAG_BLINKER_RIGHT;
                    if (raw[0x232]) lights_mask |= FLAG_LIGHTS_HAZARD;
                    if (raw[0x235]) lights_mask |= FLAG_LIGHTS_PARKING;
                    if (raw[0x236]) lights_mask |= FLAG_LIGHTS_BEAM_LOW;
                    if (raw[0x237]) lights_mask |= FLAG_LIGHTS_BEAM_HIGH;
                    if (raw[0x240]) lights_mask |= FLAG_LIGHTS_BEACON;
                    if (raw[0x241]) lights_mask |= FLAG_LIGHTS_BRAKE;
                    if (raw[0x242]) lights_mask |= FLAG_LIGHTS_REVERSE;
                    if (raw[0x243]) lights_mask |= FLAG_WIPERS;
                    out_data.flags = lights_mask;

                } else {
                    // Priority 3: Legacy / fallback shared memory layout
                    const SCSTelemetryHeader* hdr = reinterpret_cast<const SCSTelemetryHeader*>(raw);
                    out_data.game_time = hdr->time;

                    float raw_speed_ms = *reinterpret_cast<const float*>(raw + 0x40);
                    if (std::isfinite(raw_speed_ms) && raw_speed_ms >= -50.0f && raw_speed_ms <= 200.0f) {
                        out_data.speed_kph = raw_speed_ms * 3.6f;
                    }

                    double cx = *reinterpret_cast<const double*>(raw + 0x60);
                    double cy = *reinterpret_cast<const double*>(raw + 0x68);
                    double cz = *reinterpret_cast<const double*>(raw + 0x70);

                    if (std::isfinite(cx) && std::isfinite(cy) && std::isfinite(cz) && (std::abs(cx) > 0.001 || std::abs(cz) > 0.001)) {
                        out_data.pos_x = cx;
                        out_data.pos_y = cy;
                        out_data.pos_z = cz;
                    }

                    float yaw = *reinterpret_cast<const float*>(raw + 0x78);
                    float pitch = *reinterpret_cast<const float*>(raw + 0x7C);
                    float roll = *reinterpret_cast<const float*>(raw + 0x80);

                    if (std::isfinite(yaw) && std::isfinite(pitch) && std::isfinite(roll)) {
                        out_data.heading = yaw;
                        out_data.pitch = pitch;
                        out_data.roll = roll;
                    }

                    float steer = *reinterpret_cast<const float*>(raw + 0x90);
                    if (std::isfinite(steer) && steer >= -1.0f && steer <= 1.0f) {
                        out_data.steer_angle = steer;
                    }

                    uint32_t raw_flags = *reinterpret_cast<const uint32_t*>(raw + 0xA0);
                    out_data.flags = raw_flags;
                }

                // Read wear / damage metrics from standard SCS SDK offsets (1036) or fallback 0x24D/0x5DC
                float wear_eng = *reinterpret_cast<const float*>(raw + 1036);
                float wear_trans = *reinterpret_cast<const float*>(raw + 1040);
                float wear_cab = *reinterpret_cast<const float*>(raw + 1044);
                float wear_chass = *reinterpret_cast<const float*>(raw + 1048);
                float wear_whl = *reinterpret_cast<const float*>(raw + 1052);
                float wear_trl = *reinterpret_cast<const float*>(raw + 0x3D);

                if (wear_eng == 0.0f) {
                    float a_eng = *reinterpret_cast<const float*>(raw + 0x24D);
                    if (a_eng > 0.0f && a_eng <= 1.0f) wear_eng = a_eng;
                    else {
                        float b_eng = *reinterpret_cast<const float*>(raw + 0x5DC);
                        if (b_eng > 0.0f && b_eng <= 1.0f) wear_eng = b_eng;
                    }
                }
                if (wear_trans == 0.0f) {
                    float a_trans = *reinterpret_cast<const float*>(raw + 0x251);
                    if (a_trans > 0.0f && a_trans <= 1.0f) wear_trans = a_trans;
                    else {
                        float b_trans = *reinterpret_cast<const float*>(raw + 0x5E0);
                        if (b_trans > 0.0f && b_trans <= 1.0f) wear_trans = b_trans;
                    }
                }
                if (wear_cab == 0.0f) {
                    float a_cab = *reinterpret_cast<const float*>(raw + 0x255);
                    if (a_cab > 0.0f && a_cab <= 1.0f) wear_cab = a_cab;
                    else {
                        float b_cab = *reinterpret_cast<const float*>(raw + 0x5E4);
                        if (b_cab > 0.0f && b_cab <= 1.0f) wear_cab = b_cab;
                    }
                }
                if (wear_chass == 0.0f) {
                    float a_chass = *reinterpret_cast<const float*>(raw + 0x259);
                    if (a_chass > 0.0f && a_chass <= 1.0f) wear_chass = a_chass;
                    else {
                        float b_chass = *reinterpret_cast<const float*>(raw + 0x5E8);
                        if (b_chass > 0.0f && b_chass <= 1.0f) wear_chass = b_chass;
                    }
                }
                if (wear_whl == 0.0f) {
                    float a_whl = *reinterpret_cast<const float*>(raw + 0x25D);
                    if (a_whl > 0.0f && a_whl <= 1.0f) wear_whl = a_whl;
                    else {
                        float b_whl = *reinterpret_cast<const float*>(raw + 0x5EC);
                        if (b_whl > 0.0f && b_whl <= 1.0f) wear_whl = b_whl;
                    }
                }
                if (wear_trl == 0.0f) {
                    float a_trl = *reinterpret_cast<const float*>(raw + 0x5F0);
                    if (a_trl > 0.0f && a_trl <= 1.0f) wear_trl = a_trl;
                }

                // Auto-reset baseline if game repaired vehicle externally (service station or reload)
                if (wear_eng < m_baseline_wear_engine) m_baseline_wear_engine = 0.0f;
                if (wear_trans < m_baseline_wear_transmission) m_baseline_wear_transmission = 0.0f;
                if (wear_cab < m_baseline_wear_cabin) m_baseline_wear_cabin = 0.0f;
                if (wear_chass < m_baseline_wear_chassis) m_baseline_wear_chassis = 0.0f;
                if (wear_whl < m_baseline_wear_wheels) m_baseline_wear_wheels = 0.0f;
                if (wear_trl < m_baseline_wear_trailer) m_baseline_wear_trailer = 0.0f;

                if (wear_eng >= 0.0f && wear_eng <= 1.0f) {
                    out_data.wear_engine = (std::max)(0.0f, wear_eng - m_baseline_wear_engine);
                }
                if (wear_trans >= 0.0f && wear_trans <= 1.0f) {
                    out_data.wear_transmission = (std::max)(0.0f, wear_trans - m_baseline_wear_transmission);
                }
                if (wear_cab >= 0.0f && wear_cab <= 1.0f) {
                    out_data.wear_cabin = (std::max)(0.0f, wear_cab - m_baseline_wear_cabin);
                }
                if (wear_chass >= 0.0f && wear_chass <= 1.0f) {
                    out_data.wear_chassis = (std::max)(0.0f, wear_chass - m_baseline_wear_chassis);
                }
                if (wear_whl >= 0.0f && wear_whl <= 1.0f) {
                    out_data.wear_wheels = (std::max)(0.0f, wear_whl - m_baseline_wear_wheels);
                }
                if (wear_trl >= 0.0f && wear_trl <= 1.0f) {
                    out_data.wear_trailer = (std::max)(0.0f, wear_trl - m_baseline_wear_trailer);
                }

                // Check if we received non-zero real coordinates
                bool has_real_coords = (has_scs_coords || has_v4_coords) && (std::abs(out_data.pos_x) > 0.001 || std::abs(out_data.pos_z) > 0.001);
                if (has_real_coords || (sdkActive && (std::abs(out_data.pos_x) > 0.001 || std::abs(out_data.pos_z) > 0.001))) {
                    has_shared_memory = true;
                    out_data.in_game = true;
                    m_virtual_x = out_data.pos_x;
                    m_virtual_y = out_data.pos_y;
                    m_virtual_z = out_data.pos_z;
                    m_virtual_heading = out_data.heading;
                    m_virtual_speed = out_data.speed_kph;
                    m_virtual_initialized = true;
                } else {
                    out_data.in_game = false;
                }
            } catch (const std::exception& e) {
                LogTelemetry("ERROR", "Standard exception during shared memory update read: %s", e.what());
            } catch (...) {
                LogTelemetry("ERROR", "Non-standard/SEH exception during shared memory update read");
            }
        }
    }

    // Virtual Fallback: ensures valid coordinates and active multiplayer session using high-precision steady_clock
    if (!has_shared_memory) {
        double dt = 0.016;
        if (m_virtual_time_valid) {
            dt = std::chrono::duration<double>(now_tp - m_last_virtual_time).count();
            if (dt <= 0.0 || dt > 0.5) dt = 0.016;
        }
        m_last_virtual_time = now_tp;
        m_virtual_time_valid = true;

        // Simulate acceleration and steering from keyboard inputs when driving in fallback mode (Foreground only)
        HWND fg = GetForegroundWindow();
        DWORD fg_pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &fg_pid);
        bool is_fg = (fg_pid == GetCurrentProcessId());

        bool w_pressed = is_fg && ((GetAsyncKeyState('W') & 0x8000) || (GetAsyncKeyState(VK_UP) & 0x8000));
        bool s_pressed = is_fg && ((GetAsyncKeyState('S') & 0x8000) || (GetAsyncKeyState(VK_DOWN) & 0x8000));
        bool a_pressed = is_fg && ((GetAsyncKeyState('A') & 0x8000) || (GetAsyncKeyState(VK_LEFT) & 0x8000));
        bool d_pressed = is_fg && ((GetAsyncKeyState('D') & 0x8000) || (GetAsyncKeyState(VK_RIGHT) & 0x8000));

        float max_spd = 85.0f;
        float accel_rate = 18.0f;

        if (w_pressed) {
            m_virtual_speed = (std::min)(max_spd, m_virtual_speed + accel_rate * static_cast<float>(dt));
        } else if (s_pressed) {
            m_virtual_speed = (std::max)(-25.0f, m_virtual_speed - 28.0f * static_cast<float>(dt));
        } else {
            if (m_virtual_speed > 0.5f) {
                m_virtual_speed = (std::max)(0.0f, m_virtual_speed - 12.0f * static_cast<float>(dt));
            } else if (m_virtual_speed < -0.5f) {
                m_virtual_speed = (std::min)(0.0f, m_virtual_speed + 12.0f * static_cast<float>(dt));
            } else {
                m_virtual_speed = 0.0f;
            }
        }

        if (a_pressed) {
            m_virtual_heading -= 45.0f * static_cast<float>(dt);
            out_data.steer_angle = -0.5f;
        } else if (d_pressed) {
            m_virtual_heading += 45.0f * static_cast<float>(dt);
            out_data.steer_angle = 0.5f;
        } else {
            out_data.steer_angle = 0.0f;
        }

        while (m_virtual_heading < 0.0f) m_virtual_heading += 360.0f;
        while (m_virtual_heading >= 360.0f) m_virtual_heading -= 360.0f;

        if (std::abs(m_virtual_speed) > 0.01f) {
            // ETS2 right-handed coordinate convention: 0 deg = North (-Z), 90 deg = East (+X)
            double rad = m_virtual_heading * 3.14159265358979323846 / 180.0;
            m_virtual_x += (m_virtual_speed / 3.6) * dt * std::sin(rad);
            m_virtual_z -= (m_virtual_speed / 3.6) * dt * std::cos(rad);
        }

        out_data.pos_x = m_virtual_x;
        out_data.pos_y = m_virtual_y;
        out_data.pos_z = m_virtual_z;
        out_data.heading = m_virtual_heading;
        out_data.speed_kph = m_virtual_speed;
        if (!out_data.truck_model[0]) {
            strncpy_s(out_data.truck_model, "scania_s", sizeof(out_data.truck_model) - 1);
        }
    }

    char exe_name[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, exe_name, MAX_PATH);
    std::string exe_str = exe_name;
    std::transform(exe_str.begin(), exe_str.end(), exe_str.begin(), ::tolower);
    bool is_ets2_process = (exe_str.find("eurotrucks2") != std::string::npos || exe_str.find("amtrucks") != std::string::npos);

    if (is_ets2_process) {
        out_data.in_game = has_shared_memory && (std::abs(out_data.pos_x) > 0.001 || std::abs(out_data.pos_z) > 0.001);
        out_data.connected = has_shared_memory;
    } else {
        out_data.in_game = true;
        out_data.connected = true;
    }

    static auto s_last_diag = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::seconds>(now_tp - s_last_diag).count() >= 5) {
        s_last_diag = now_tp;
        LogTelemetry("INFO", "Telemetry Diag: map=%s sdk=%d paused=%d in_game=%d pos=(%.1f, %.1f, %.1f) spd=%.1f km/h",
                     m_map_name.c_str(), sdkActive ? 1 : 0, out_data.game_paused ? 1 : 0, out_data.in_game ? 1 : 0,
                     out_data.pos_x, out_data.pos_y, out_data.pos_z, out_data.speed_kph);
    }

    return true;
}

void TelemetryReader::apply_server_rollback(double x, double y, double z, float heading_deg, float speed_kph, VehicleTelemetryData* out_data) {
    m_virtual_x = x;
    m_virtual_y = y;
    m_virtual_z = z;
    m_virtual_heading = heading_deg;
    m_virtual_speed = speed_kph;

    if (out_data) {
        out_data->pos_x = x;
        out_data->pos_y = y;
        out_data->pos_z = z;
        out_data->heading = heading_deg;
        out_data->speed_kph = speed_kph;
    }

    if (m_mapped_view && m_is_writable) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(m_mapped_view, &mbi, sizeof(mbi)) &&
            (mbi.Protect == PAGE_READWRITE || mbi.Protect == PAGE_WRITECOPY || mbi.Protect == PAGE_EXECUTE_READWRITE)) {
            uint8_t* wraw = static_cast<uint8_t*>(m_mapped_view);
            try {
                if (m_is_v4_layout) {
                    *reinterpret_cast<double*>(wraw + 0x11d) = x;
                    *reinterpret_cast<double*>(wraw + 0x125) = y;
                    *reinterpret_cast<double*>(wraw + 0x12d) = z;
                    *reinterpret_cast<float*>(wraw + 0x1bd) = speed_kph / 3.6f;
                } else {
                    *reinterpret_cast<double*>(wraw + 0x60) = x;
                    *reinterpret_cast<double*>(wraw + 0x68) = y;
                    *reinterpret_cast<double*>(wraw + 0x70) = z;
                    *reinterpret_cast<float*>(wraw + 0x40) = speed_kph / 3.6f;
                }
                static auto s_last_rb_log = std::chrono::steady_clock::now();
                auto now_rb = std::chrono::steady_clock::now();
                if (std::chrono::duration_cast<std::chrono::seconds>(now_rb - s_last_rb_log).count() >= 3) {
                    s_last_rb_log = now_rb;
                    LogTelemetry("INFO", "Applied authoritative server rollback to (%.2f, %.2f, %.2f) at %.1f km/h", x, y, z, speed_kph);
                }
            } catch (const std::exception& e) {
                LogTelemetry("ERROR", "Standard exception during server rollback write: %s", e.what());
            } catch (...) {
                LogTelemetry("ERROR", "Non-standard/SEH exception during server rollback write");
            }
        }
    }
}

bool TelemetryReader::repair_vehicle(VehicleTelemetryData& telemetry) {
    // 1. Reset telemetry vehicle wear and damage metrics to 0% (truck only; trailer damage is preserved)
    telemetry.wear_engine = 0.0f;
    telemetry.wear_transmission = 0.0f;
    telemetry.wear_cabin = 0.0f;
    telemetry.wear_chassis = 0.0f;
    telemetry.wear_wheels = 0.0f;
    // Note: telemetry.wear_trailer is deliberately preserved untouched

    if (!m_mapped_view) {
        initialize();
    }

    if (m_mapped_view) {
        const uint8_t* raw = static_cast<const uint8_t*>(m_mapped_view);
        try {
            float we = *reinterpret_cast<const float*>(raw + 0x24D);
            if (we == 0.0f) {
                float a = *reinterpret_cast<const float*>(raw + 0x5DC);
                if (a > 0.0f && a <= 1.0f) we = a;
            }
            if (we >= 0.0f && we <= 1.0f) m_baseline_wear_engine = we;

            float wt = *reinterpret_cast<const float*>(raw + 0x251);
            if (wt == 0.0f) {
                float a = *reinterpret_cast<const float*>(raw + 0x5E0);
                if (a > 0.0f && a <= 1.0f) wt = a;
            }
            if (wt >= 0.0f && wt <= 1.0f) m_baseline_wear_transmission = wt;

            float wc = *reinterpret_cast<const float*>(raw + 0x255);
            if (wc == 0.0f) {
                float a = *reinterpret_cast<const float*>(raw + 0x5E4);
                if (a > 0.0f && a <= 1.0f) wc = a;
            }
            if (wc >= 0.0f && wc <= 1.0f) m_baseline_wear_cabin = wc;

            float wch = *reinterpret_cast<const float*>(raw + 0x259);
            if (wch == 0.0f) {
                float a = *reinterpret_cast<const float*>(raw + 0x5E8);
                if (a > 0.0f && a <= 1.0f) wch = a;
            }
            if (wch >= 0.0f && wch <= 1.0f) m_baseline_wear_chassis = wch;

            float ww = *reinterpret_cast<const float*>(raw + 0x25D);
            if (ww == 0.0f) {
                float a = *reinterpret_cast<const float*>(raw + 0x5EC);
                if (a > 0.0f && a <= 1.0f) ww = a;
            }
            if (ww >= 0.0f && ww <= 1.0f) m_baseline_wear_wheels = ww;
            // Trailer baseline wear is deliberately untouched
        } catch (const std::exception& e) {
            LogTelemetry("ERROR", "Standard exception reading baseline component wear during vehicle repair: %s", e.what());
        } catch (...) {
            LogTelemetry("ERROR", "Non-standard/SEH exception reading baseline component wear during vehicle repair");
        }

        // Safely check if the mapped page is writable before writing to prevent ACCESS_VIOLATION CTD
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(m_mapped_view, &mbi, sizeof(mbi)) &&
            (mbi.Protect == PAGE_READWRITE || mbi.Protect == PAGE_WRITECOPY || mbi.Protect == PAGE_EXECUTE_READWRITE)) {
            uint8_t* wraw = static_cast<uint8_t*>(m_mapped_view);
            try {
                // SCSTelemetrySharedv4 offsets (truck components only)
                *reinterpret_cast<float*>(wraw + 0x24D) = 0.0f; // truck.wear.engine
                *reinterpret_cast<float*>(wraw + 0x251) = 0.0f; // truck.wear.transmission
                *reinterpret_cast<float*>(wraw + 0x255) = 0.0f; // truck.wear.cabin
                *reinterpret_cast<float*>(wraw + 0x259) = 0.0f; // truck.wear.chassis
                *reinterpret_cast<float*>(wraw + 0x25D) = 0.0f; // truck.wear.wheels
                // 0x3D (trailer wear / cargo damage) is untouched

                // Standard SCS SDK Telemetry offsets (v100/v110/v120 layout) (truck only)
                *reinterpret_cast<float*>(wraw + 0x5DC) = 0.0f; // truckWearEngine
                *reinterpret_cast<float*>(wraw + 0x5E0) = 0.0f; // truckWearTransmission
                *reinterpret_cast<float*>(wraw + 0x5E4) = 0.0f; // truckWearCabin
                *reinterpret_cast<float*>(wraw + 0x5E8) = 0.0f; // truckWearChassis
                *reinterpret_cast<float*>(wraw + 0x5EC) = 0.0f; // truckWearWheels
                // Trailer offsets (0x5F0, 0x5F4, 0x5F8) remain untouched

                m_baseline_wear_engine = 0.0f;
                m_baseline_wear_transmission = 0.0f;
                m_baseline_wear_cabin = 0.0f;
                m_baseline_wear_chassis = 0.0f;
                m_baseline_wear_wheels = 0.0f;
                // m_baseline_wear_trailer remains untouched
                LogTelemetry("INFO", "Repaired vehicle components (engine, transmission, cabin, chassis, wheels reset to 0%% wear)");
            } catch (const std::exception& e) {
                LogTelemetry("ERROR", "Standard exception resetting component wear during vehicle repair: %s", e.what());
            } catch (...) {
                LogTelemetry("ERROR", "Non-standard/SEH exception resetting component wear during vehicle repair");
            }
        }
    }

    return true;
}

} // namespace TruckRoad


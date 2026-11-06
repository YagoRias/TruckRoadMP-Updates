#include "telemetry.hpp"
#include "protocol.hpp"
#include <iostream>
#include <cmath>

namespace TruckRoad {

// Standard SCS Telemetry SDK v100 buffer offsets
// Compatible with ETSSharedMemoryMapPlugin64v3 and scs-telemetry
#pragma pack(push, 1)
struct SCSTelemetryHeader {
    uint32_t sdk_version;
    uint32_t game_version;
    uint32_t game_paused;
    uint32_t simulation_timestamp;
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
        "Local\\SCSTelemetry",
        "SCSTelemetry",
        "Local\\SimTelemetryETS2",
        "SimTelemetryETS2",
        "Local\\SCSTelemetrySharedv4",
        "SCSTelemetrySharedv4",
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
}

bool TelemetryReader::update(VehicleTelemetryData& out_data) {
    bool has_shared_memory = false;

    if (!m_mapped_view) {
        initialize();
    }

    if (m_mapped_view) {
        const uint8_t* raw = static_cast<const uint8_t*>(m_mapped_view);
        if (raw) {
            const SCSTelemetryHeader* hdr = reinterpret_cast<const SCSTelemetryHeader*>(raw);
            out_data.game_paused = (hdr->game_paused != 0);
            out_data.game_time = hdr->simulation_timestamp;

            try {
                // Read speed (m/s -> km/h)
                float raw_speed_ms = *reinterpret_cast<const float*>(raw + 0x40);
                if (raw_speed_ms >= -50.0f && raw_speed_ms <= 200.0f) {
                    out_data.speed_kph = raw_speed_ms * 3.6f;
                }

                // Read coordinates X, Y, Z (world placement)
                double cx = *reinterpret_cast<const double*>(raw + 0x60);
                double cy = *reinterpret_cast<const double*>(raw + 0x68);
                double cz = *reinterpret_cast<const double*>(raw + 0x70);

                if (!std::isnan(cx) && !std::isnan(cy) && !std::isnan(cz)) {
                    out_data.pos_x = cx;
                    out_data.pos_y = cy;
                    out_data.pos_z = cz;
                }

                // Read orientation heading / pitch / roll
                float yaw = *reinterpret_cast<const float*>(raw + 0x78);
                float pitch = *reinterpret_cast<const float*>(raw + 0x7C);
                float roll = *reinterpret_cast<const float*>(raw + 0x80);

                if (!std::isnan(yaw) && !std::isnan(pitch) && !std::isnan(roll)) {
                    out_data.heading = yaw;
                    out_data.pitch = pitch;
                    out_data.roll = roll;
                }

                // Read user inputs (steering -1.0 to 1.0)
                float steer = *reinterpret_cast<const float*>(raw + 0x90);
                if (steer >= -1.0f && steer <= 1.0f) {
                    out_data.steer_angle = steer;
                }

                // Read lights / blinkers bitmask
                uint32_t raw_flags = *reinterpret_cast<const uint32_t*>(raw + 0xA0);
                out_data.flags = raw_flags;

                // Read wear / damage metrics if present in telemetry shared buffer
                float wear_eng = *reinterpret_cast<const float*>(raw + 0x24D);
                float wear_trans = *reinterpret_cast<const float*>(raw + 0x251);
                float wear_cab = *reinterpret_cast<const float*>(raw + 0x255);
                float wear_chass = *reinterpret_cast<const float*>(raw + 0x259);
                float wear_whl = *reinterpret_cast<const float*>(raw + 0x25D);
                float wear_trl = *reinterpret_cast<const float*>(raw + 0x3D);

                // Fallback to standard SCS SDK offsets (0x5DC-0x5F0) if 0x24D is zero
                if (wear_eng == 0.0f) {
                    float a_eng = *reinterpret_cast<const float*>(raw + 0x5DC);
                    if (a_eng > 0.0f && a_eng <= 1.0f) wear_eng = a_eng;
                }
                if (wear_trans == 0.0f) {
                    float a_trans = *reinterpret_cast<const float*>(raw + 0x5E0);
                    if (a_trans > 0.0f && a_trans <= 1.0f) wear_trans = a_trans;
                }
                if (wear_cab == 0.0f) {
                    float a_cab = *reinterpret_cast<const float*>(raw + 0x5E4);
                    if (a_cab > 0.0f && a_cab <= 1.0f) wear_cab = a_cab;
                }
                if (wear_chass == 0.0f) {
                    float a_chass = *reinterpret_cast<const float*>(raw + 0x5E8);
                    if (a_chass > 0.0f && a_chass <= 1.0f) wear_chass = a_chass;
                }
                if (wear_whl == 0.0f) {
                    float a_whl = *reinterpret_cast<const float*>(raw + 0x5EC);
                    if (a_whl > 0.0f && a_whl <= 1.0f) wear_whl = a_whl;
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
                if (std::abs(out_data.pos_x) > 0.001 || std::abs(out_data.pos_z) > 0.001) {
                    has_shared_memory = true;
                    out_data.in_game = true;
                    m_virtual_x = out_data.pos_x;
                    m_virtual_y = out_data.pos_y;
                    m_virtual_z = out_data.pos_z;
                    m_virtual_heading = out_data.heading;
                    m_virtual_speed = out_data.speed_kph;
                    m_virtual_initialized = true;
                }
            } catch (...) {
                // Handle boundary reads gracefully
            }
        }
    }

    // Virtual Fallback: ensures valid coordinates and active multiplayer session
    if (!has_shared_memory) {
        uint64_t now_ms = GetTickCount64();
        double dt = (m_last_virtual_time_ms > 0) ? (static_cast<double>(now_ms - m_last_virtual_time_ms) / 1000.0) : 0.033;
        if (dt <= 0.0 || dt > 0.5) dt = 0.033;
        m_last_virtual_time_ms = now_ms;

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
            double rad = m_virtual_heading * 3.14159265358979323846 / 180.0;
            m_virtual_x += (m_virtual_speed / 3.6) * dt * std::cos(rad);
            m_virtual_z += (m_virtual_speed / 3.6) * dt * std::sin(rad);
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

    out_data.connected = true;
    return true;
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
        } catch (...) {}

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
            } catch (...) {}
        }
    }

    return true;
}

} // namespace TruckRoad

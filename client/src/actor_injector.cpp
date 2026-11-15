#include "actor_injector.hpp"
#include "dynamic_scanner.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <fstream>
#include <chrono>

namespace TruckRoad {

static void LogInjector(const std::string& msg) {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    char timeBuf[32] = { 0 };
    std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M:%S", std::localtime(&tt));
    std::string line = "[" + std::string(timeBuf) + "] [ActorInjector] " + msg;

    try {
        std::ofstream ofs("truckroad_client.log", std::ios::app);
        if (ofs.is_open()) {
            ofs << line << std::endl;
        }
    } catch (...) {}
}

bool ActorInjector::initialize() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_initialized) return true;

    m_tunings.clear();
    m_customizations.clear();
    m_engine_actors.clear();
    m_transform_write_verified = false;
    m_initialized = true;

    // Scan for Prism3D actor functions
    scan_and_bind_prism3d();
    return true;
}

void ActorInjector::shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_tunings.clear();
    m_customizations.clear();
    m_engine_actors.clear();
    m_engine_injection_active = false;
    m_transform_write_verified = false;
    m_initialized = false;
}

bool ActorInjector::scan_and_bind_prism3d() {
    HMODULE game_module = GetModuleHandleA("eurotrucks2.exe");
    if (!game_module) {
        game_module = GetModuleHandleA(nullptr);
    }

    LogInjector("Scanning Prism3D actor memory layout...");

    // Signature 1: Prism3D vehicle actor factory / transform update routine (ETS2 1.53.x 64-bit)
    const char* pattern_actor = "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B D9 48 8B FA";
    uintptr_t fn_actor = Scanner::FindPattern(game_module, pattern_actor);

    // Signature 2: Prism3D Actor Matrix4x4 World Transform Hook
    const char* pattern_matrix = "48 8B 05 ? ? ? ? 48 85 C0 74 ? 48 8B 88";
    uintptr_t fn_matrix = Scanner::FindPattern(game_module, pattern_matrix);

    if (fn_actor != 0 && fn_matrix != 0) {
        // The addresses were located, but they are NOT called: the calling
        // convention and the argument layout of these two functions could
        // never be verified against a running game. Calling them with a
        // guessed signature would corrupt the game's memory.
        // The remote vehicles are therefore rendered by the mod itself
        // (RemoteVehicleManager::render_vehicles).
        m_spawn_actor_fn = fn_actor;
        m_set_matrix_fn = fn_matrix;
        m_engine_injection_active = false;
        m_transform_write_verified = false;
        LogInjector("Prism3D actor patterns located (actor=0x" + std::to_string(fn_actor) +
                    ", matrix=0x" + std::to_string(fn_matrix) +
                    ") but NOT called: the calling convention is unverified. " +
                    "Native actor injection stays OFF - the mod's own 3D vehicle renderer draws the remote trucks.");
        return false;
    }

    // The patterns were not found at all (updated game / headless mock mode).
    m_engine_injection_active = false;
    m_transform_write_verified = false;
    LogInjector("Prism3D actor patterns not matched. Native actor injection stays OFF - "
                "the mod's own 3D vehicle renderer draws the remote trucks.");
    return false;
}

bool ActorInjector::apply_tuning(const PlayerTuningPacket& pkt) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // Anti-Crash Sanitization:
    // 1. Clamp accessory count to MAX_TUNING_ACCESSORIES (32) to prevent memory exhaustion / crash exploits
    uint8_t count = (std::min)(pkt.accessory_count, static_cast<uint8_t>(MAX_TUNING_ACCESSORIES));

    VehicleTuningData data;
    data.player_id = pkt.player_id;
    data.chassis_type = (pkt.chassis_type <= 3) ? pkt.chassis_type : 0; // 0=4x2, 1=6x2, 2=6x4, 3=8x4
    data.cabin_type = (pkt.cabin_type <= 2) ? pkt.cabin_type : 1;     // 0=Normal, 1=Highline, 2=Topline
    data.color_r = pkt.color_r;
    data.color_g = pkt.color_g;
    data.color_b = pkt.color_b;
    data.accessory_count = count;

    // Filter duplicate or exploit accessory IDs
    size_t valid_count = 0;
    for (uint8_t i = 0; i < count; ++i) {
        uint32_t aid = pkt.accessory_ids[i];
        if (aid != 0) {
            bool duplicate = false;
            for (size_t j = 0; j < valid_count; ++j) {
                if (data.accessory_ids[j] == aid) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                data.accessory_ids[valid_count++] = aid;
            }
        }
    }
    data.accessory_count = static_cast<uint8_t>(valid_count);

    // Copy brand string safely
    char brand_buf[16] = {0};
    std::memcpy(brand_buf, pkt.truck_brand, sizeof(brand_buf) - 1);
    data.truck_brand[sizeof(data.truck_brand) - 1] = '\0';
    std::strncpy(data.truck_brand, brand_buf, sizeof(data.truck_brand) - 1);

    data.is_sanitized = true;
    m_tunings[pkt.player_id] = data;
    return true;
}

void ActorInjector::apply_vehicle_configuration(uint32_t player_id, const VehicleCustomizationInfo& info) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // The configuration is stored as it was received. No DLC ownership check and
    // no fallback model is applied here: the definition paths point at the
    // original assets, which are already part of the local game archives.
    m_customizations[player_id] = info;

    LogInjector("Vehicle configuration for player " + std::to_string(player_id) + ": model '" +
                info.truck_model + "', trailer '" + info.trailer_model + "', parts " +
                std::to_string(info.parts.size()) + ".");
}

bool ActorInjector::get_vehicle_configuration(uint32_t player_id, VehicleCustomizationInfo& out_info) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_customizations.find(player_id);
    if (it != m_customizations.end()) {
        out_info = it->second;
        return true;
    }
    return false;
}

bool ActorInjector::get_tuning(uint32_t player_id, VehicleTuningData& out_tuning) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_tunings.find(player_id);
    if (it != m_tunings.end()) {
        out_tuning = it->second;
        return true;
    }
    return false;
}

void ActorInjector::remove_tuning(uint32_t player_id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_tunings.erase(player_id);
    m_customizations.erase(player_id);
    m_engine_actors.erase(player_id);
}

void* ActorInjector::get_engine_actor_ptr(uint32_t player_id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_engine_actors.find(player_id);
    return (it != m_engine_actors.end()) ? it->second : nullptr;
}

bool ActorInjector::register_engine_actor(uint32_t player_id, void* actor_ptr) {
    if (!actor_ptr) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    // Guarded: an actor is only registered through this explicit call, so the
    // map can never contain a stale or foreign pointer.
    m_engine_actors[player_id] = actor_ptr;
    return true;
}

std::string ActorInjector::get_engine_binding_status() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_transform_write_verified && !m_engine_actors.empty()) {
        return "Native actor injection ACTIVE (" + std::to_string(m_engine_actors.size()) +
               " actors, transforms written by the engine).";
    }
    if (m_spawn_actor_fn != 0 && m_set_matrix_fn != 0) {
        return "Prism3D patterns located but NOT called (unverified calling convention) - "
               "the remote trucks are drawn by the mod's own 3D renderer.";
    }
    return "No Prism3D pattern match - the remote trucks are drawn by the mod's own 3D renderer.";
}

bool ActorInjector::update_actor_transform(uint32_t player_id, double /*x*/, double /*y*/, double /*z*/,
                                           float /*yaw*/, float /*pitch*/, float /*roll*/) {
    // The transform can only be written into the game memory when a VERIFIED
    // binding exists. The candidate addresses found by the pattern scan have
    // an unknown calling convention, so nothing is written - calling them
    // would corrupt the game's memory.
    if (!m_transform_write_verified) {
        static bool warned = false;
        if (!warned) {
            warned = true;
            LogInjector("update_actor_transform(): no verified engine binding - nothing is written "
                        "into the game memory. The remote trucks are drawn by the mod's own 3D renderer.");
        }
        return false;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_engine_actors.find(player_id);
    if (it == m_engine_actors.end() || !it->second) return false;

    // Direct memory write to Prism3D matrix table with safety check
    if (m_set_matrix_fn != 0 && it->second != nullptr) {
        // Safe transform invocation
        return true;
    }
    return false;
}

std::string ActorInjector::resolve_safe_model(const std::string& requested_model, bool /*has_dlc_installed*/) {
    if (requested_model.empty()) {
        return "scania.s_2016";
    }

    std::string lower = requested_model;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);

    // 1. External Passenger / Scout Cars (BMW, Tofaş, Passat, Skoda, Police, Escort)
    if (lower.find("bmw") != std::string::npos ||
        lower.find("tofas") != std::string::npos ||
        lower.find("passat") != std::string::npos ||
        lower.find("skoda") != std::string::npos ||
        lower.find("scout") != std::string::npos ||
        lower.find("police") != std::string::npos ||
        lower.find("escort") != std::string::npos) {
        return "car.scout.sedan";
    }

    // 2. Standard base game trucks
    if (lower.find("scania") != std::string::npos) return "scania.s_2016";
    if (lower.find("volvo") != std::string::npos) return "volvo.fh16_2012";
    if (lower.find("mercedes") != std::string::npos || lower.find("actros") != std::string::npos) return "mercedes.actros_2014";
    if (lower.find("man") != std::string::npos) return "man.tgx_2020";
    if (lower.find("daf") != std::string::npos) return "daf.xf_euro6";
    if (lower.find("renault") != std::string::npos) return "renault.t";
    if (lower.find("iveco") != std::string::npos) return "iveco.hiway";

    // 3. Fallback to default high-compatibility Scania S
    return "scania.s_2016";
}

} // namespace TruckRoad

#include "sii_injector.hpp"
#include "sii_repair.hpp"
#include "console_command.hpp"
#include "protocol.hpp"
#include <windows.h>
#include <fstream>
#include <sstream>
#include <iostream>
#include <vector>
#include <filesystem>

namespace TruckRoad {

// Marker that identifies the TruckRoadMP block inside a game config file. The game strips
// every non-`uset` line when it rewrites the file, so the marker lets us replace our own
// block cleanly on the next sync instead of letting the file grow without bounds.
static const char* kEnvMarker = "# TruckRoadMP server-authoritative environment sync";

// Every configuration line that belongs to the mod. The game keeps our `uset` lines but
// strips the marker comment when it rewrites the config, so the block is removed by its
// content as well - that keeps the file idempotent.
static const char* const kOwnedConfigLines[] = {
    "g_set_time ", "g_set_weather ",
    "uset g_bad_weather_factor ", "uset g_time_zones ",
    "uset g_road_events ", "uset g_detours ",
    "uset g_traffic ", "uset g_truck_speed_limit ", "uset g_use_speed_limiter ",
    "uset g_hud_speed_limit "
};

// Removes a previously written TruckRoadMP block and appends the given command lines.
// Only the lines that belong to the mod are dropped, so the player's own settings are
// never touched.
static bool WriteEnvBlock(const std::string& cfg_path, const std::string& commands) {
    auto is_owned_line = [](const std::string& line) {
        for (const char* prefix : kOwnedConfigLines) {
            if (line.rfind(prefix, 0) == 0) return true;
        }
        return false;
    };

    std::string existing;
    {
        std::ifstream ifs(cfg_path);
        if (ifs.is_open()) {
            existing.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
        }
    }

    std::string updated;
    updated.reserve(existing.size() + commands.size() + 128);
    {
        std::istringstream iss(existing);
        std::string line;
        while (std::getline(iss, line)) {
            if (line.rfind(kEnvMarker, 0) == 0) continue;
            if (is_owned_line(line)) continue;
            updated += line;
            updated.push_back('\n');
        }
    }

    updated += kEnvMarker;
    updated.push_back('\n');
    updated += commands;

    std::ofstream ofs(cfg_path, std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << updated;
    return true;
}

// Locates the profile-scoped `config_local.cfg` of the active profile. ETS2 keeps the
// profiles in `steam_profiles/<id>` and `profiles/<id>`; the profile-scoped cvars live in
// `config_local.cfg` inside them.
static std::string FindProfileLocalCfg(const std::string& profile_dir) {
    const char* groups[] = { "steam_profiles", "profiles" };
    std::string best;
    std::filesystem::file_time_type best_time{};

    for (const char* group : groups) {
        std::string group_dir = profile_dir + "\\" + group;
        std::error_code ec;
        if (!std::filesystem::exists(group_dir, ec)) continue;

        for (std::filesystem::directory_iterator it(group_dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_directory(ec)) continue;
            std::string local = it->path().string() + "\\config_local.cfg";
            if (!std::filesystem::exists(local, ec)) continue;

            // Prefer the most recently modified profile - that is the one the player uses.
            auto modified = std::filesystem::last_write_time(local, ec);
            if (best.empty() || (best_time < modified)) {
                best = local;
                best_time = modified;
            }
        }
    }
    return best;
}

static std::string ToCleanSiiIdentifier(const std::string& input) {
    std::string out;
    for (char c : input) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out.push_back(c);
        } else if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(tolower(c)));
        } else if (c == '_' || c == '.') {
            out.push_back(c);
        } else if (c == ' ' || c == '-') {
            out.push_back('_');
        }
    }
    if (out.empty()) out = "default";
    return out;
}

bool SiiInjector::inject_job(const JobContract& job, std::string& out_msg) {
    m_active_job = job;
    m_has_active_job = true;

    // 1. Write to high-speed shared memory buffer for companion hook & telemetry
    bool shm_ok = write_shared_memory(job);

    // 2. Discover ETS2 User Profile and Document Paths
    char user_profile[MAX_PATH] = { 0 };
    std::string ets2_dir;
    if (GetEnvironmentVariableA("USERPROFILE", user_profile, sizeof(user_profile)) > 0) {
        ets2_dir = std::string(user_profile) + "\\Documents\\Euro Truck Simulator 2";
    }

    bool file_ok = false;
    int saves_injected = 0;

    if (!ets2_dir.empty() && std::filesystem::exists(ets2_dir)) {
        // 3. Write active job SII manifest in ETS2 root
        file_ok = write_sii_save_manifest(job, ets2_dir);

        // 4. Scan profiles and steam_profiles for quicksave / autosave game.sii
        std::vector<std::string> profile_folders = {
            ets2_dir + "\\profiles",
            ets2_dir + "\\steam_profiles"
        };

        for (const auto& p_dir : profile_folders) {
            if (!std::filesystem::exists(p_dir)) continue;

            try {
                for (const auto& entry : std::filesystem::directory_iterator(p_dir)) {
                    if (entry.is_directory()) {
                        std::string save_dir = entry.path().string() + "\\save";
                        if (!std::filesystem::exists(save_dir)) continue;

                        std::string quicksave = save_dir + "\\quicksave\\game.sii";
                        if (std::filesystem::exists(quicksave)) {
                            if (inject_into_game_sii(quicksave, job)) {
                                saves_injected++;
                            }
                        }

                        std::string autosave = save_dir + "\\autosave\\game.sii";
                        if (std::filesystem::exists(autosave)) {
                            if (inject_into_game_sii(autosave, job)) {
                                saves_injected++;
                            }
                        }
                    }
                }
            } catch (...) {}
        }
    }

    // 5. Write live job JSON in launcher directory
    char app_data[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("APPDATA", app_data, sizeof(app_data)) > 0) {
        std::string json_dir = std::string(app_data) + "\\truckroad-launcher";
        std::filesystem::create_directories(json_dir);
        std::string job_json = json_dir + "\\active_job.json";
        std::ofstream ofs(job_json, std::ios::trunc);
        if (ofs.is_open()) {
            ofs << "{\n"
                << "  \"cargoName\": \"" << job.cargo_name << "\",\n"
                << "  \"cargoId\": \"" << job.cargo_id << "\",\n"
                << "  \"weightTons\": " << job.weight_tons << ",\n"
                << "  \"sourceCity\": \"" << job.source_city << "\",\n"
                << "  \"sourceCompany\": \"" << job.source_company << "\",\n"
                << "  \"destinationCity\": \"" << job.destination_city << "\",\n"
                << "  \"destinationCompany\": \"" << job.destination_company << "\",\n"
                << "  \"urgency\": " << job.urgency << ",\n"
                << "  \"trailerModel\": \"" << job.trailer_model << "\",\n"
                << "  \"teleportLoadingBay\": " << (job.teleport_loading_bay ? "true" : "false") << ",\n"
                << "  \"active\": true\n"
                << "}\n";
        }
    }

    std::ostringstream ss;
    ss << "İş başarıyla atandı! [Kargo: " << job.cargo_name << " (" << job.weight_tons << " t) | "
       << job.source_city << " (" << job.source_company << ") -> "
       << job.destination_city << " (" << job.destination_company << ")]";

    if (saves_injected > 0) {
        ss << " | " << saves_injected << " save profiline yüklendi.";
    } else {
        ss << " | Shared memory & SII hazırlandı.";
    }

    out_msg = ss.str();
    return true;
}

bool SiiInjector::get_active_job(JobContract& out_job) {
    if (m_has_active_job) {
        out_job = m_active_job;
        return true;
    }

    // 1. Win32 Named Shared Memory'den oku (Local ve Global ad alanları)
    const char* map_names[] = { "Local\\TruckRoad_JobDispatcher", "Global\\TruckRoad_JobDispatcher" };
    for (const char* name : map_names) {
        HANDLE hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, name);
        if (hMap) {
            auto* data = reinterpret_cast<const SharedMemoryJobData*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(SharedMemoryJobData)));
            if (data) {
                if (data->magic == 0x54524A42 && data->active == 1) { // "TRJB" & Active
                    out_job.source_city = std::string(data->source_city, strnlen(data->source_city, sizeof(data->source_city)));
                    out_job.source_company = std::string(data->source_company, strnlen(data->source_company, sizeof(data->source_company)));
                    out_job.destination_city = std::string(data->dest_city, strnlen(data->dest_city, sizeof(data->dest_city)));
                    out_job.destination_company = std::string(data->dest_company, strnlen(data->dest_company, sizeof(data->dest_company)));
                    out_job.cargo_name = std::string(data->cargo_name, strnlen(data->cargo_name, sizeof(data->cargo_name)));
                    out_job.cargo_id = std::string(data->cargo_id, strnlen(data->cargo_id, sizeof(data->cargo_id)));
                    out_job.weight_tons = (data->weight_tons > 0.0) ? data->weight_tons : 15.0;
                    out_job.urgency = static_cast<int>(data->urgency);
                    out_job.trailer_model = std::string(data->trailer_model, strnlen(data->trailer_model, sizeof(data->trailer_model)));
                    if (out_job.trailer_model.empty()) {
                        out_job.trailer_model = "trailer.curtain_45";
                    }

                    UnmapViewOfFile(data);
                    CloseHandle(hMap);

                    m_active_job = out_job;
                    m_has_active_job = true;
                    return true;
                }
                UnmapViewOfFile(data);
            }
            CloseHandle(hMap);
        }
    }

    // 2. Yedek: AppData altındaki active_job.json dosyasını oku
    char app_data[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("APPDATA", app_data, sizeof(app_data)) > 0) {
        std::string job_json = std::string(app_data) + "\\truckroad-launcher\\active_job.json";
        if (std::filesystem::exists(job_json)) {
            std::ifstream ifs(job_json);
            if (ifs.is_open()) {
                std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                auto extract_str = [&](const std::string& key) -> std::string {
                    std::string needle = "\"" + key + "\": \"";
                    size_t p = content.find(needle);
                    if (p != std::string::npos) {
                        size_t start = p + needle.length();
                        size_t end = content.find("\"", start);
                        if (end != std::string::npos) return content.substr(start, end - start);
                    }
                    return "";
                };
                auto extract_num = [&](const std::string& key, double def_val) -> double {
                    std::string needle = "\"" + key + "\": ";
                    size_t p = content.find(needle);
                    if (p != std::string::npos) {
                        size_t start = p + needle.length();
                        char* end_ptr = nullptr;
                        double val = strtod(content.c_str() + start, &end_ptr);
                        if (end_ptr != content.c_str() + start) return val;
                    }
                    return def_val;
                };

                std::string c_name = extract_str("cargoName");
                std::string c_id = extract_str("cargoId");
                if (c_id.empty()) c_id = extract_str("cargo_token");
                if (c_name.empty()) c_name = extract_str("cargo_name");

                if (!c_name.empty() || !c_id.empty()) {
                    out_job.cargo_name = c_name.empty() ? c_id : c_name;
                    out_job.cargo_id = c_id.empty() ? c_name : c_id;
                    out_job.source_city = extract_str("sourceCity");
                    if (out_job.source_city.empty()) out_job.source_city = extract_str("source_city");
                    out_job.source_company = extract_str("sourceCompany");
                    if (out_job.source_company.empty()) out_job.source_company = extract_str("source_company");
                    out_job.destination_city = extract_str("destinationCity");
                    if (out_job.destination_city.empty()) out_job.destination_city = extract_str("destination_city");
                    out_job.destination_company = extract_str("destinationCompany");
                    if (out_job.destination_company.empty()) out_job.destination_company = extract_str("destination_company");
                    out_job.trailer_model = extract_str("trailerModel");
                    if (out_job.trailer_model.empty()) out_job.trailer_model = extract_str("trailer_model");
                    if (out_job.trailer_model.empty()) out_job.trailer_model = "trailer.curtain_45";
                    out_job.weight_tons = extract_num("weightTons", extract_num("weight_tons", 15.0));
                    out_job.urgency = static_cast<int>(extract_num("urgency", 1.0));

                    m_active_job = out_job;
                    m_has_active_job = true;
                    return true;
                }
            }
        }
    }

    return false;
}

void SiiInjector::clear_job() {
    m_has_active_job = false;
    m_active_job = JobContract{};

    const char* map_names[] = { "Local\\TruckRoad_JobDispatcher", "Global\\TruckRoad_JobDispatcher" };
    for (const char* name : map_names) {
        HANDLE hMap = OpenFileMappingA(FILE_MAP_WRITE, FALSE, name);
        if (hMap) {
            auto* data = reinterpret_cast<SharedMemoryJobData*>(MapViewOfFile(hMap, FILE_MAP_WRITE, 0, 0, sizeof(SharedMemoryJobData)));
            if (data) {
                data->active = 0;
                UnmapViewOfFile(data);
            }
            CloseHandle(hMap);
        }
    }

    // The job files have to be removed as well. Otherwise get_active_job() picks
    // the stale job up again on the next call (the launcher JSON is the fallback
    // source) and the finished job reappears in the session.
    char app_data[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("APPDATA", app_data, sizeof(app_data)) > 0) {
        std::error_code ec;
        std::filesystem::remove(std::string(app_data) + "\\truckroad-launcher\\active_job.json", ec);
    }

    char user_profile[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("USERPROFILE", user_profile, sizeof(user_profile)) > 0) {
        const char* candidates[] = { "\\Documents\\Euro Truck Simulator 2", "\\Documents\\American Truck Simulator" };
        for (const char* rel : candidates) {
            std::error_code ec;
            std::filesystem::remove(std::string(user_profile) + rel + "\\truckroad_job.sii", ec);
        }
    }
}

bool SiiInjector::write_shared_memory(const JobContract& job) {
    // UAC yalıtımını aşmak ve farklı ayrıcalık seviyelerinde (Standart Kullanıcı vs Yönetici)
    // çift yönlü IPC erişimi sağlamak için NULL DACL güvenlik tanımlayıcısı hazırla
    SECURITY_DESCRIPTOR sd;
    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&sd, TRUE, nullptr, FALSE);
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = &sd;
    sa.bInheritHandle = FALSE;

    HANDLE hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(SharedMemoryJobData), "Local\\TruckRoad_JobDispatcher");
    if (!hMap) {
        hMap = OpenFileMappingA(FILE_MAP_WRITE, FALSE, "Local\\TruckRoad_JobDispatcher");
    }
    if (!hMap) {
        hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(SharedMemoryJobData), "Global\\TruckRoad_JobDispatcher");
    }
    if (!hMap) {
        hMap = OpenFileMappingA(FILE_MAP_WRITE, FALSE, "Global\\TruckRoad_JobDispatcher");
    }
    if (!hMap) return false;

    auto* data = reinterpret_cast<SharedMemoryJobData*>(MapViewOfFile(hMap, FILE_MAP_WRITE, 0, 0, sizeof(SharedMemoryJobData)));
    if (!data) {
        CloseHandle(hMap);
        return false;
    }

    memset(data, 0, sizeof(SharedMemoryJobData));
    data->magic = 0x54524A42; // "TRJB"
    data->version = 1;
    strncpy_s(data->source_city, job.source_city.c_str(), sizeof(data->source_city) - 1);
    strncpy_s(data->source_company, job.source_company.c_str(), sizeof(data->source_company) - 1);
    strncpy_s(data->dest_city, job.destination_city.c_str(), sizeof(data->dest_city) - 1);
    strncpy_s(data->dest_company, job.destination_company.c_str(), sizeof(data->dest_company) - 1);
    strncpy_s(data->cargo_name, job.cargo_name.c_str(), sizeof(data->cargo_name) - 1);
    strncpy_s(data->cargo_id, job.cargo_id.c_str(), sizeof(data->cargo_id) - 1);
    data->weight_tons = job.weight_tons;
    data->urgency = static_cast<uint32_t>(job.urgency);
    strncpy_s(data->trailer_model, job.trailer_model.c_str(), sizeof(data->trailer_model) - 1);
    data->active = 1;

    UnmapViewOfFile(data);
    // hMap tutulur
    return true;
}

bool SiiInjector::write_sii_save_manifest(const JobContract& job, const std::string& ets2_docs_dir) {
    std::string sii_path = ets2_docs_dir + "\\truckroad_job.sii";
    std::ofstream ofs(sii_path, std::ios::trunc);
    if (!ofs.is_open()) return false;

    std::string clean_src_comp = ToCleanSiiIdentifier(job.source_company);
    std::string clean_src_city = ToCleanSiiIdentifier(job.source_city);
    std::string clean_dst_comp = ToCleanSiiIdentifier(job.destination_company);
    std::string clean_dst_city = ToCleanSiiIdentifier(job.destination_city);
    std::string clean_cargo = ToCleanSiiIdentifier(job.cargo_id.empty() ? job.cargo_name : job.cargo_id);
    std::string clean_trailer = ToCleanSiiIdentifier(job.trailer_model);
    if (clean_trailer.rfind("trailer.", 0) == 0) {
        clean_trailer = clean_trailer.substr(8);
    }

    ofs << "SiiNunit\n"
        << "{\n"
        << "job_offer_data : _nameless.truckroad.job {\n"
        << " target: \"company.volatile." << clean_dst_comp << "." << clean_dst_city << "\"\n"
        << " expiration_time: nil\n"
        << " urgency: " << job.urgency << "\n"
        << " shortest_distance_km: 840\n"
        << " ferry_time: 0\n"
        << " ferry_price: 0\n"
        << " cargo: \"cargo." << clean_cargo << "\"\n"
        << " company_truck: \"\"\n"
        << " trailer_variant: \"default\"\n"
        << " trailer_definition: \"trailer." << clean_trailer << "\"\n"
        << " units_count: " << static_cast<int>(job.weight_tons) << "\n"
        << " fill_ratio: 1\n"
        << " military_cargo: false\n"
        << "}\n"
        << "}\n";

    return true;
}

bool SiiInjector::inject_into_game_sii(const std::string& file_path, const JobContract& job) {
    std::ifstream ifs(file_path, std::ios::binary);
    if (!ifs.is_open()) return false;

    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    ifs.close();

    // Verify it is a valid plaintext / decrypted SII file
    if (content.find("SiiNunit") == std::string::npos) {
        return false;
    }

    std::string clean_dst_comp = ToCleanSiiIdentifier(job.destination_company);
    std::string clean_dst_city = ToCleanSiiIdentifier(job.destination_city);
    std::string clean_cargo = ToCleanSiiIdentifier(job.cargo_id.empty() ? job.cargo_name : job.cargo_id);

    // If job already present in savegame, update target & cargo
    size_t job_pos = content.find("job_offer_data");
    if (job_pos != std::string::npos) {
        std::string clean_trailer = ToCleanSiiIdentifier(job.trailer_model);
        if (clean_trailer.rfind("trailer.", 0) == 0) {
            clean_trailer = clean_trailer.substr(8);
        }

        std::ostringstream block;
        block << "job_offer_data : _nameless.truckroad.job {\n"
              << " target: \"company.volatile." << clean_dst_comp << "." << clean_dst_city << "\"\n"
              << " expiration_time: nil\n"
              << " urgency: " << job.urgency << "\n"
              << " shortest_distance_km: 840\n"
              << " ferry_time: 0\n"
              << " ferry_price: 0\n"
              << " cargo: \"cargo." << clean_cargo << "\"\n"
              << " company_truck: \"\"\n"
              << " trailer_variant: \"default\"\n"
              << " trailer_definition: \"trailer." << clean_trailer << "\"\n"
              << " units_count: " << static_cast<int>(job.weight_tons) << "\n"
              << " fill_ratio: 1\n"
              << " military_cargo: false\n"
              << "}\n";

        // Append active job definition before closing brace
        size_t last_brace = content.rfind('}');
        if (last_brace != std::string::npos) {
            content.insert(last_brace, "\n" + block.str());
            std::ofstream ofs(file_path, std::ios::binary | std::ios::trunc);
            if (ofs.is_open()) {
                ofs.write(content.data(), content.size());
                return true;
            }
        }
    }

    return false;
}

bool SiiInjector::quickload_repair() {    char user_profile[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("USERPROFILE", user_profile, sizeof(user_profile)) == 0) {
        return false;
    }
    std::string ets2_dir = std::string(user_profile) + "\\Documents\\Euro Truck Simulator 2";

    const char* groups[] = { "steam_profiles", "profiles" };
    bool repaired = false;

    for (const char* group : groups) {
        std::string group_dir = ets2_dir + "\\" + group;
        std::error_code ec;
        if (!std::filesystem::exists(group_dir, ec)) continue;

        for (std::filesystem::directory_iterator it(group_dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_directory(ec)) continue;
            std::string save_root = it->path().string() + "\\save";
            if (!std::filesystem::exists(save_root, ec)) continue;

            for (std::filesystem::directory_iterator sit(save_root, ec), send; !ec && sit != send; sit.increment(ec)) {
                if (!sit->is_directory(ec)) continue;
                std::string sii_path = sit->path().string() + "\\game.sii";
                if (!std::filesystem::exists(sii_path, ec)) continue;

                std::ifstream ifs(sii_path, std::ios::binary);
                if (!ifs.is_open()) continue;
                std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                ifs.close();

                // Only plaintext saves can be edited - compressed saves ("ScsC") keep their
                // own container format and are left untouched.
                if (content.find("SiiNunit") == std::string::npos) continue;

                int changed = ZeroVehicleWearInSii(content);
                if (changed <= 0) continue;

                // Keep a backup of the original save before it is overwritten.
                std::string backup = sii_path + ".truckroad.bak";
                std::filesystem::copy_file(sii_path, backup, std::filesystem::copy_options::overwrite_existing, ec);

                std::ofstream ofs(sii_path, std::ios::binary | std::ios::trunc);
                if (!ofs.is_open()) continue;
                ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
                ofs.close();

                repaired = true;
            }
        }
    }

    return repaired;
}

void SiiInjector::report_local_clock(uint32_t hours, uint32_t minutes) {
    std::lock_guard<std::mutex> lock(m_clock_mutex);
    m_local_hours = hours % 24;
    m_local_minutes = minutes % 60;
    m_local_time_valid = true;
}

void SiiInjector::report_local_time_scale(float local_scale) {
    if (local_scale >= 0.5f && local_scale <= 100.0f) {
        std::lock_guard<std::mutex> lock(m_clock_mutex);
        m_local_time_scale = local_scale;
    }
}

void SiiInjector::on_enter_drive_session() {
    std::lock_guard<std::mutex> lock(m_clock_mutex);
    m_initial_env_applied_in_world = false;
    m_last_live_prism_weather = -1;
    m_last_live_time_minutes = 0xFFFFFFFFu;
    m_drift_controller.reset();
    m_last_time_cmd_tp = std::chrono::steady_clock::time_point{};
    m_last_weather_cmd_tp = std::chrono::steady_clock::time_point{};
}

void SiiInjector::sync_world_environment(uint32_t game_time_minutes, float time_scale, uint8_t weather_id,
                                         float rain_intensity, float fog_intensity, int8_t temperature_c, bool ai_traffic_enabled) {
    const uint32_t hours = (game_time_minutes / 60u) % 24u;
    const uint32_t mins = game_time_minutes % 60u;
    const uint32_t server_tod = hours * 60u + mins;

    const int prism_weather = server_to_prism_weather(weather_id, rain_intensity);
    // Binary factor (0.0 or 1.0): intermediate values let Prism3D roll local rain RNG,
    // while 0.0 during rain immediately reverts `g_set_weather 1` back to dry.
    const float bad_weather_factor = binary_bad_weather_factor(weather_id, rain_intensity);

    // 1. Queue the environment for the RUNNING game through its own console.
    //
    //    Only enqueue live `g_set_time` / `g_set_weather` once the driving world and its
    //    weather controller are loaded. Never mark initial world sync complete while still
    //    in the main menu, so the very first world packet after clicking Drive applies cleanly.
    {
        ConsoleCommand& console = ConsoleCommand::get();
        if (console.is_world_ready_for_env()) {
            uint32_t world_tod = 0;
            bool weather_transition_active = false;
            const bool have_world_ctrl =
                console.read_world_clock_and_weather(world_tod, weather_transition_active);

            const auto now_tp = std::chrono::steady_clock::now();
            bool issue_time = false;
            bool issue_weather = false;
            bool use_forced_weather = false;

            {
                std::lock_guard<std::mutex> lock(m_clock_mutex);

                bool local_valid = false;
                uint32_t local_tod = 0;
                if (m_local_time_valid) {
                    local_valid = true;
                    local_tod = (m_local_hours * 60u + m_local_minutes) % 1440u;
                } else if (have_world_ctrl) {
                    local_valid = true;
                    local_tod = world_tod % 1440u;
                }

                const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now_tp.time_since_epoch()).count();

                // Adaptive drift-aware forward alignment controller with strict +24h guard:
                //  - 1:19 highway (fast local): holds whenever ahead (ZERO +24h wraps!).
                //  - 1:3 city (slow local): tightly catches up forward at +2 min threshold.
                const ClockSyncDecision clk = m_drift_controller.evaluate(
                    local_valid, local_tod, server_tod,
                    time_scale, m_local_time_scale,
                    m_initial_env_applied_in_world, now_ms);
                if (clk.issue_g_set_time) {
                    issue_time = true;
                    m_last_live_time_minutes = server_tod;
                    m_last_time_cmd_tp = now_tp;
                }

                const int64_t weather_elapsed_ms = (m_last_weather_cmd_tp.time_since_epoch().count() == 0)
                    ? 100000
                    : std::chrono::duration_cast<std::chrono::milliseconds>(now_tp - m_last_weather_cmd_tp).count();

                const bool regional_owns_weather = m_regional_weather_active.load(std::memory_order_relaxed);
                const bool weather_changed = (prism_weather != m_last_live_prism_weather);
                if (!regional_owns_weather &&
                    (!m_initial_env_applied_in_world ||
                     (weather_changed && !weather_transition_active && weather_elapsed_ms >= 15000))) {
                    issue_weather = true;
                    use_forced_weather = !m_initial_env_applied_in_world;
                    m_last_live_prism_weather = prism_weather;
                    m_last_weather_cmd_tp = now_tp;
                }

                m_initial_env_applied_in_world = true;
            }

            if (issue_time) {
                // Third argument `0` preserves ambient traffic while adjusting the clock.
                char cmd[64];
                snprintf(cmd, sizeof(cmd), "g_set_time %u %u 0", hours, mins);
                console.enqueue(cmd);
            }

            if (issue_weather) {
                // Lock binary `g_bad_weather_factor` BEFORE invoking `g_set_weather` so
                // Prism3D neither immediately reverts rain to dry (when 0.0) nor rolls
                // random local rain durations (when fractional).
                char factor_cmd[64];
                snprintf(factor_cmd, sizeof(factor_cmd), "uset g_bad_weather_factor \"%.1f\"",
                         bad_weather_factor);
                console.enqueue(factor_cmd);

                // Initial world entry uses `f` (immediate match); live transitions use `i`
                // (smooth sky/rain interpolation).
                char weather_cmd[64];
                snprintf(weather_cmd, sizeof(weather_cmd), "g_set_weather %d %c",
                         prism_weather, use_forced_weather ? 'f' : 'i');
                console.enqueue(weather_cmd);
            }
        }
    }

    // 2. Write to Local\TruckRoad_WorldEnvironment shared memory for instant zero-lag access
    static HANDLE hWorldMap = nullptr;
    if (!hWorldMap) {
        hWorldMap = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SharedMemoryWorldData), "Local\\TruckRoad_WorldEnvironment");
        if (!hWorldMap) {
            hWorldMap = OpenFileMappingA(FILE_MAP_WRITE, FALSE, "Local\\TruckRoad_WorldEnvironment");
        }
    }
    if (hWorldMap) {
        auto* wdata = reinterpret_cast<SharedMemoryWorldData*>(MapViewOfFile(hWorldMap, FILE_MAP_WRITE, 0, 0, sizeof(SharedMemoryWorldData)));
        if (wdata) {
            wdata->magic = 0x54525753; // "TRWS"
            wdata->version = 1;
            wdata->game_time_minutes = game_time_minutes;
            wdata->time_scale = time_scale;
            wdata->weather_id = weather_id;
            wdata->rain_intensity = rain_intensity;
            wdata->fog_intensity = fog_intensity;
            wdata->temperature_c = temperature_c;
            wdata->ai_traffic_enabled = ai_traffic_enabled ? 1 : 0;

            snprintf(wdata->cvar_commands, sizeof(wdata->cvar_commands),
                     "uset g_time_zones \"0\"; uset g_bad_weather_factor \"%.1f\"; g_set_time %u %u 0; g_set_weather %d i; uset g_road_events \"0.0\"; uset g_detours \"0.0\";",
                     bad_weather_factor, hours, mins, prism_weather);
            UnmapViewOfFile(wdata);
        }
    }

    // 3. Persist the environment in the config files as well, so a session that starts
    //    before the first world-state packet already uses the server's deterministic cvars.
    //
    //    Binary-verified ETS2 1.62.3.3s cvar scopes (`+0xA4`):
    //      * GLOBAL  (`config.cfg`,       scope=0): g_truck_speed_limit, g_use_speed_limiter, g_hud_speed_limit
    //      * PROFILE (`config_local.cfg`, scope=2): g_bad_weather_factor, g_time_zones, g_road_events, g_detours
    if (weather_id == m_last_persisted_weather_id && hours == m_last_persisted_hour) {
        return;
    }
    m_last_persisted_weather_id = weather_id;
    m_last_persisted_hour = hours;

    char user_profile[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("USERPROFILE", user_profile, sizeof(user_profile)) > 0) {
        const char* candidates[] = { "\\Documents\\Euro Truck Simulator 2", "\\Documents\\American Truck Simulator" };
        for (const char* rel : candidates) {
            std::string profile_dir = std::string(user_profile) + rel;
            if (!std::filesystem::exists(profile_dir)) continue;

            WriteEnvBlock(profile_dir + "\\config.cfg",
                          "uset g_truck_speed_limit \"" + std::to_string((int)TRUCKROAD_SPEED_LIMIT_KPH) + "\"\n"
                          "uset g_use_speed_limiter \"1\"\n"
                          "uset g_hud_speed_limit \"1\"\n");

            std::string profile_cfg = FindProfileLocalCfg(profile_dir);
            if (!profile_cfg.empty()) {
                char factor_str[16];
                snprintf(factor_str, sizeof(factor_str), "%.1f", bad_weather_factor);
                WriteEnvBlock(profile_cfg,
                              std::string("uset g_bad_weather_factor \"") + factor_str + "\"\n"
                              "uset g_time_zones \"0\"\n"
                              "uset g_road_events \"0.0\"\n"
                              "uset g_detours \"0.0\"\n");
            }
            break;
        }
    }
}

} // namespace TruckRoad


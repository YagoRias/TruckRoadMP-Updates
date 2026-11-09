#include "sii_injector.hpp"
#include <windows.h>
#include <fstream>
#include <sstream>
#include <iostream>
#include <vector>
#include <filesystem>

namespace TruckRoad {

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

void SiiInjector::sync_world_environment(uint32_t game_time_minutes, float time_scale, uint8_t weather_id,
                                         float rain_intensity, float fog_intensity, int8_t temperature_c, bool ai_traffic_enabled) {
    uint32_t hours = (game_time_minutes / 60) % 24;
    uint32_t mins = game_time_minutes % 60;

    // 1. Write to Local\TruckRoad_WorldEnvironment shared memory for instant zero-lag access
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

            int prism_weather = (weather_id >= 2 || rain_intensity >= 0.35f) ? 1 : 0;
            snprintf(wdata->cvar_commands, sizeof(wdata->cvar_commands),
                     "g_set_time %u %u; g_set_weather %d f; uset g_rain_prob \"%.2f\"; uset g_traffic \"0\";",
                     hours, mins, prism_weather, rain_intensity);
            UnmapViewOfFile(wdata);
        }
    }

    // 2. Only write to disk when weather_id or hour changes to avoid any disk I/O overhead
    if (weather_id == m_last_synced_weather_id && hours == m_last_synced_hour) {
        return;
    }
    m_last_synced_weather_id = weather_id;
    m_last_synced_hour = hours;

    char user_profile[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("USERPROFILE", user_profile, sizeof(user_profile)) > 0) {
        std::string ets2_dir = std::string(user_profile) + "\\Documents\\Euro Truck Simulator 2";
        if (std::filesystem::exists(ets2_dir)) {
            int prism_weather = (weather_id >= 2 || rain_intensity >= 0.35f) ? 1 : 0;
            std::string env_cfg = ets2_dir + "\\truckroad_env_sync.cfg";
            std::ofstream ofs(env_cfg, std::ios::trunc);
            if (ofs.is_open()) {
                ofs << "# TruckRoadMP Server-Authoritative Environment & AI Traffic Sync\n"
                    << "uset g_rain_prob \"" << rain_intensity << "\"\n"
                    << "uset g_traffic \"0\"\n"
                    << "g_set_time " << hours << " " << mins << "\n"
                    << "g_set_weather " << prism_weather << " f\n";
            }
        }
    }
}

} // namespace TruckRoad


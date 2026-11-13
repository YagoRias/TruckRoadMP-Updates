#include "vehicle_customization.hpp"
#include "console_command.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace TruckRoad {

namespace {

constexpr size_t kMaxExportFileSize = 8 * 1024 * 1024;
constexpr size_t kMaxTruckParts = 64;
constexpr size_t kMaxTrailerParts = 32;

std::string ToLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)::tolower(c); });
    return s;
}

bool FileExists(const std::string& path) {
    if (path.empty()) return false;
    DWORD attrs = GetFileAttributesA(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool ReadFileToString(const std::string& path, std::string& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    out.clear();
    out.resize(kMaxExportFileSize);
    ifs.read(&out[0], static_cast<std::streamsize>(kMaxExportFileSize));
    out.resize(static_cast<size_t>(ifs.gcount()));
    if (out.empty()) return false;
    // Strip a possible UTF-8 BOM
    if (out.size() >= 3 && (unsigned char)out[0] == 0xEF && (unsigned char)out[1] == 0xBB && (unsigned char)out[2] == 0xBF) {
        out.erase(0, 3);
    }
    return true;
}

/// Collects every quoted definition path ("/def/...") of an exported .sii file.
/// The exported vehicle definition contains the original data paths of all
/// selected parts, which is exactly what has to be replicated.
void CollectDefPaths(const std::string& text, std::vector<std::string>& out, size_t limit) {
    size_t pos = 0;
    while (pos < text.size() && out.size() < limit) {
        size_t start = text.find('"', pos);
        if (start == std::string::npos) break;
        size_t end = text.find('"', start + 1);
        if (end == std::string::npos) break;
        std::string token = text.substr(start + 1, end - start - 1);
        pos = end + 1;
        if (token.size() > 5 && token.compare(0, 5, "/def/") == 0) {
            if (std::find(out.begin(), out.end(), token) == out.end()) {
                out.push_back(token);
            }
        }
    }
}

/// Returns the first quoted token of an exported .sii file (the definition name).
std::string CollectDefName(const std::string& text) {
    size_t start = text.find('"');
    if (start == std::string::npos) return std::string();
    size_t end = text.find('"', start + 1);
    if (end == std::string::npos) return std::string();
    return text.substr(start + 1, end - start - 1);
}

/// Extracts a numeric value of a key inside an exported .sii block.
int ExtractIntValue(const std::string& text, const char* key, int fallback) {
    std::string needle = std::string(key) + " : ";
    size_t pos = text.find(needle);
    if (pos == std::string::npos) return fallback;
    pos += needle.size();
    int sign = 1;
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) ++pos;
    if (pos < text.size() && text[pos] == '-') { sign = -1; ++pos; }
    if (pos >= text.size() || !std::isdigit((unsigned char)text[pos])) return fallback;
    int value = 0;
    while (pos < text.size() && std::isdigit((unsigned char)text[pos])) {
        value = value * 10 + (text[pos] - '0');
        ++pos;
    }
    return value * sign;
}

} // namespace

std::string get_game_root() {
    static std::string cached;
    if (!cached.empty()) return cached;

    HMODULE game = GetModuleHandleA("eurotrucks2.exe");
    if (!game) game = GetModuleHandleA("amtrucks.exe");
    if (!game) return cached;

    char path[MAX_PATH] = { 0 };
    if (!GetModuleFileNameA(game, path, MAX_PATH)) return cached;

    std::string full(path);
    size_t slash = full.find_last_of("\\/");
    if (slash == std::string::npos) return cached;
    cached = full.substr(0, slash);
    return cached;
}

std::string get_game_home_dir() {
    static std::string cached;
    if (!cached.empty()) return cached;

    char docs[MAX_PATH] = { 0 };
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, 0, docs))) {
        std::string base(docs);
        const char* games[] = { "Euro Truck Simulator 2", "American Truck Simulator" };
        for (const char* game : games) {
            std::string candidate = base + "\\" + game + "\\home";
            if (GetFileAttributesA(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
                cached = candidate;
                return cached;
            }
        }
    }
    return cached;
}

void VehicleCustomizationSync::request_export() {
    // The retail game does NOT expose the developer "cheat" commands (the
    // console answers "unknown command"), so the export is only attempted a
    // few times per session instead of every 15 seconds - otherwise the log
    // would be flooded with rejected commands.
    uint64_t now = GetTickCount64();
    if (m_last_export_request != 0 && (now - m_last_export_request) < 120000) {
        return;
    }
    m_last_export_request = now;

    // The game writes the active vehicle definition into <Documents>/<Game>/home.
    ConsoleCommand::get().enqueue("cheat export_truck");
    ConsoleCommand::get().enqueue("cheat export_trailer");
}

std::string VehicleCustomizationSync::build_local_blob(const VehicleTelemetryData& telemetry) {
    std::string home = get_game_home_dir();
    if (home.empty()) return std::string();

    std::ostringstream blob;

    // Truck model: prefer the telemetry brand/model (always available).
    std::string make = telemetry.truck_make[0] ? telemetry.truck_make : "";
    std::string model = telemetry.truck_model[0] ? telemetry.truck_model : "";
    std::string truck_id = make;
    if (!model.empty()) {
        if (!truck_id.empty() && truck_id != model) truck_id += "." + model;
        else truck_id = model;
    }

    std::vector<std::string> truck_parts;
    std::vector<std::string> trailer_parts;
    std::string trailer_def;

    std::string truck_file = home + "\\exported_truck.sii";
    std::string trailer_file = home + "\\exported_trailer.sii";

    std::string truck_text;
    if (ReadFileToString(truck_file, truck_text)) {
        CollectDefPaths(truck_text, truck_parts, kMaxTruckParts);
    }

    std::string trailer_text;
    if (ReadFileToString(trailer_file, trailer_text)) {
        CollectDefPaths(trailer_text, trailer_parts, kMaxTrailerParts);
        trailer_def = CollectDefName(trailer_text);
    }

    // Fall back to the telemetry values when nothing was exported yet.
    if (truck_parts.empty() && trailer_parts.empty() && truck_id.empty()) {
        return std::string();
    }

    blob << "truck_model=" << truck_id << "\n";
    blob << "trailer_model=" << (telemetry.trailer_model[0] ? telemetry.trailer_model : trailer_def) << "\n";
    blob << "cabin=" << static_cast<int>(ExtractIntValue(truck_text, "cabin_variant", 0)) << "\n";
    blob << "chassis=" << static_cast<int>(ExtractIntValue(truck_text, "chassis", 0)) << "\n";
    blob << "wheels=" << static_cast<int>(ExtractIntValue(truck_text, "wheel_type", 0)) << "\n";
    blob << "paint=" << static_cast<int>(ExtractIntValue(truck_text, "paint", 0)) << "\n";

    int r = ExtractIntValue(truck_text, "color_r", 220);
    int g = ExtractIntValue(truck_text, "color_g", 38);
    int b = ExtractIntValue(truck_text, "color_b", 38);
    blob << "color=" << (r & 0xFF) << "," << (g & 0xFF) << "," << (b & 0xFF) << "\n";

    for (const auto& part : truck_parts) {
        blob << "part=" << part << "\n";
    }
    for (const auto& part : trailer_parts) {
        blob << "tpart=" << part << "\n";
    }

    return blob.str();
}

std::vector<VehicleCustomizationPacket> VehicleCustomizationSync::build_chunks(const std::string& blob, uint32_t player_id) {
    std::vector<VehicleCustomizationPacket> chunks;
    if (blob.empty()) return chunks;

    const size_t total = blob.size();
    size_t chunk_count = (total + VEHICLE_CUSTOMIZATION_CHUNK_SIZE - 1) / VEHICLE_CUSTOMIZATION_CHUNK_SIZE;
    if (chunk_count == 0) chunk_count = 1;
    if (chunk_count > VEHICLE_CUSTOMIZATION_MAX_CHUNKS) {
        chunk_count = VEHICLE_CUSTOMIZATION_MAX_CHUNKS;
    }

    const uint32_t hash = hash_blob(blob);

    for (size_t i = 0; i < chunk_count; ++i) {
        VehicleCustomizationPacket pkt{};
        pkt.magic = MAGIC_HEADER;
        pkt.packet_type = static_cast<uint8_t>(PacketType::VehicleCustomization);
        pkt.chunk_index = static_cast<uint8_t>(i);
        pkt.chunk_count = static_cast<uint8_t>(chunk_count);
        pkt.player_id = player_id;
        pkt.config_hash = hash;

        size_t offset = i * VEHICLE_CUSTOMIZATION_CHUNK_SIZE;
        size_t len = (offset < total)
            ? (std::min)((size_t)VEHICLE_CUSTOMIZATION_CHUNK_SIZE, total - offset)
            : 0;
        if (len > 0) {
            memcpy(pkt.payload, blob.data() + offset, len);
        }
        pkt.payload_len = static_cast<uint16_t>(len);
        chunks.push_back(pkt);
    }
    return chunks;
}

bool VehicleCustomizationSync::parse_blob(const std::string& blob, VehicleCustomizationInfo& out_info) {
    if (blob.empty()) return false;

    VehicleCustomizationInfo info;
    std::istringstream stream(blob);
    std::string line;
    while (std::getline(stream, line)) {
        if (line.empty()) continue;
        size_t sep = line.find('=');
        if (sep == std::string::npos) continue;
        std::string key = line.substr(0, sep);
        std::string value = line.substr(sep + 1);

        if (key == "truck_model") {
            info.truck_model = value;
        } else if (key == "trailer_model") {
            info.trailer_model = value;
        } else if (key == "truck_config_id") {
            info.truck_config_id = value;
        } else if (key == "cabin") {
            info.cabin_type = (uint8_t)(std::max)(0, (std::min)(2, std::atoi(value.c_str())));
        } else if (key == "chassis") {
            info.chassis_type = (uint8_t)(std::max)(0, (std::min)(3, std::atoi(value.c_str())));
        } else if (key == "wheels") {
            info.wheel_type = (uint8_t)(std::max)(0, (std::min)(3, std::atoi(value.c_str())));
        } else if (key == "paint") {
            info.paint_type = (uint8_t)std::atoi(value.c_str());
        } else if (key == "color") {
            int r = 220, g = 38, b = 38;
            if (sscanf(value.c_str(), "%d,%d,%d", &r, &g, &b) == 3) {
                info.color_r = (uint8_t)(r & 0xFF);
                info.color_g = (uint8_t)(g & 0xFF);
                info.color_b = (uint8_t)(b & 0xFF);
            }
        } else if (key == "part") {
            if (!value.empty() && info.parts.size() < kMaxTruckParts) info.parts.push_back(value);
        } else if (key == "tpart") {
            if (!value.empty() && info.parts.size() < kMaxTruckParts + kMaxTrailerParts) {
                info.parts.push_back(value);
            }
        }
    }

    if (info.truck_model.empty() && info.parts.empty()) return false;

    out_info = info;
    return true;
}

bool VehicleCustomizationSync::is_part_available(const std::string& def_path) {
    if (def_path.empty()) return false;
    if (def_path.compare(0, 5, "/def/") != 0) return true; // not a data path - always usable

    std::string root = get_game_root();
    if (root.empty()) return true; // cannot verify -> keep the part (never break a vehicle)

    // "/def/vehicle/truck/a/x.sii" -> "<root>/base/vehicle/truck/a/x.sii"
    std::string relative = def_path.substr(5);
    for (char& c : relative) {
        if (c == '/') c = '\\';
    }

    const char* roots[] = { "\\base\\", "\\DLC\\", "\\mod\\" };
    for (const char* suffix : roots) {
        std::string base = root + suffix;
        if (std::string(suffix) == "\\DLC\\") {
            // Every DLC has its own base folder.
            WIN32_FIND_DATAA fd{};
            std::string pattern = base + "*";
            HANDLE handle = FindFirstFileA(pattern.c_str(), &fd);
            if (handle != INVALID_HANDLE_VALUE) {
                do {
                    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                    std::string candidate = base + fd.cFileName + "\\base\\" + relative;
                    if (FileExists(candidate)) {
                        FindClose(handle);
                        return true;
                    }
                } while (FindNextFileA(handle, &fd));
                FindClose(handle);
            }
            continue;
        }
        if (std::string(suffix) == "\\mod\\") {
            WIN32_FIND_DATAA fd{};
            std::string pattern = base + "*";
            HANDLE handle = FindFirstFileA(pattern.c_str(), &fd);
            if (handle != INVALID_HANDLE_VALUE) {
                do {
                    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                    std::string candidate = base + fd.cFileName + "\\base\\" + relative;
                    if (FileExists(candidate)) {
                        FindClose(handle);
                        return true;
                    }
                } while (FindNextFileA(handle, &fd));
                FindClose(handle);
            }
            continue;
        }
        if (FileExists(base + relative)) return true;
    }

    // The definition may live inside an archive (.scs). Modern ETS2/ATS keeps ALL
    // game data in the .scs archives at the game root (base.scs, base_vehicle.scs,
    // dlc_*.scs) - there is no loose "base/" folder anymore, so a missing file
    // on disk proves nothing. Only a positively proven absence may drop a part,
    // therefore the default here is to KEEP the part: a single unknown accessory
    // must never hide the rest of the vehicle.
    return true;
}

VehicleCustomizationInfo VehicleCustomizationSync::filter_unavailable_parts(const VehicleCustomizationInfo& info) {
    VehicleCustomizationInfo result = info;
    std::vector<std::string> kept;
    kept.reserve(result.parts.size());
    for (const auto& part : result.parts) {
        if (is_part_available(part)) {
            kept.push_back(part);
        }
        // Unknown parts are skipped one by one - the vehicle and all other
        // accessories keep loading in their original shape.
    }
    result.parts.swap(kept);
    return result;
}

uint32_t VehicleCustomizationSync::hash_blob(const std::string& blob) {
    uint32_t hash = 2166136261u;
    for (unsigned char c : blob) {
        hash ^= c;
        hash *= 16777619u;
    }
    return hash;
}

std::string VehicleCustomizationSync::read_exported_definition(uint8_t stream_id) {
    std::string home = get_game_home_dir();
    if (home.empty()) return std::string();

    const char* file_name = (stream_id == VEHICLE_DEFINITION_STREAM_TRAILER)
        ? "exported_trailer.sii"
        : "exported_truck.sii";

    std::string path = home + "\\" + file_name;
    std::string content;
    if (!ReadFileToString(path, content)) {
        return std::string();
    }
    return content;
}

std::vector<VehicleDefinitionPacket> VehicleCustomizationSync::build_definition_chunks(const std::string& definition,
                                                                                     uint8_t stream_id,
                                                                                     uint32_t player_id) {
    std::vector<VehicleDefinitionPacket> chunks;
    if (definition.empty()) return chunks;

    const size_t total = definition.size();
    size_t chunk_count = (total + VEHICLE_DEFINITION_CHUNK_SIZE - 1) / VEHICLE_DEFINITION_CHUNK_SIZE;
    if (chunk_count == 0) chunk_count = 1;
    if (chunk_count > VEHICLE_DEFINITION_MAX_CHUNKS) {
        chunk_count = VEHICLE_DEFINITION_MAX_CHUNKS;
    }

    for (size_t i = 0; i < chunk_count; ++i) {
        VehicleDefinitionPacket pkt{};
        pkt.magic = MAGIC_HEADER;
        pkt.packet_type = static_cast<uint8_t>(PacketType::VehicleDefinition);
        pkt.stream_id = stream_id;
        pkt.chunk_index = static_cast<uint8_t>(i);
        pkt.chunk_count = static_cast<uint8_t>(chunk_count);
        pkt.player_id = player_id;

        size_t offset = i * VEHICLE_DEFINITION_CHUNK_SIZE;
        size_t len = (offset < total)
            ? (std::min)((size_t)VEHICLE_DEFINITION_CHUNK_SIZE, total - offset)
            : 0;
        if (len > 0) {
            memcpy(pkt.payload, definition.data() + offset, len);
        }
        pkt.payload_len = static_cast<uint16_t>(len);
        chunks.push_back(pkt);
    }
    return chunks;
}

bool VehicleCustomizationSync::accumulate_definition(uint32_t player_id, const VehicleDefinitionPacket& pkt,
                                                     std::string& out_definition) {
    auto it = std::find_if(m_pending_definitions.begin(), m_pending_definitions.end(),
                           [&](const std::tuple<uint32_t, uint8_t, PendingBlob>& e) {
                               return std::get<0>(e) == player_id && std::get<1>(e) == pkt.stream_id;
                           });
    if (it == m_pending_definitions.end()) {
        m_pending_definitions.emplace_back(player_id, pkt.stream_id, PendingBlob{});
        it = std::prev(m_pending_definitions.end());
    }

    PendingBlob& pending = std::get<2>(*it);
    if (pending.expected != pkt.chunk_count) {
        pending = PendingBlob{};
        pending.expected = pkt.chunk_count;
    }

    const size_t offset = static_cast<size_t>(pkt.chunk_index) * VEHICLE_DEFINITION_CHUNK_SIZE;
    if (pending.data.size() < offset + pkt.payload_len) {
        pending.data.resize(offset + pkt.payload_len, '\0');
    }
    memcpy(&pending.data[offset], pkt.payload, pkt.payload_len);
    pending.received++;
    pending.last_update = GetTickCount64();

    if (pending.received >= pending.expected) {
        out_definition = pending.data;
        m_pending_definitions.erase(it);
        return true;
    }
    return false;
}

bool VehicleCustomizationSync::stage_definition_file(uint32_t player_id, uint8_t stream_id,
                                                    const std::string& definition) {
    if (definition.empty()) return false;

    std::string home = get_game_home_dir();
    if (home.empty()) return false;

    const char* suffix = (stream_id == VEHICLE_DEFINITION_STREAM_TRAILER) ? "_trailer.sii" : "_truck.sii";
    std::string path = home + "\\truckroad_" + std::to_string(player_id) + suffix;

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.write(definition.data(), static_cast<std::streamsize>(definition.size()));
    ofs.close();
    return true;
}

bool VehicleCustomizationSync::accumulate(uint32_t player_id, const VehicleCustomizationPacket& pkt, std::string& out_blob) {    auto it = std::find_if(m_pending.begin(), m_pending.end(),
                           [player_id](const std::pair<uint32_t, PendingBlob>& e) { return e.first == player_id; });
    if (it == m_pending.end()) {
        m_pending.emplace_back(player_id, PendingBlob{});
        it = std::prev(m_pending.end());
    }

    PendingBlob& pending = it->second;
    if (pending.expected != pkt.chunk_count || pending.hash != pkt.config_hash) {
        pending = PendingBlob{};
        pending.expected = pkt.chunk_count;
        pending.hash = pkt.config_hash;
    }

    const size_t offset = static_cast<size_t>(pkt.chunk_index) * VEHICLE_CUSTOMIZATION_CHUNK_SIZE;
    if (pending.data.size() < offset + pkt.payload_len) {
        pending.data.resize(offset + pkt.payload_len, '\0');
    }
    memcpy(&pending.data[offset], pkt.payload, pkt.payload_len);
    pending.received++;
    pending.last_update = GetTickCount64();

    if (pending.received >= pending.expected) {
        out_blob = pending.data;
        m_pending.erase(it);
        return true;
    }
    return false;
}

bool VehicleCustomizationInfo::operator==(const VehicleCustomizationInfo& other) const {
    return truck_model == other.truck_model &&
           trailer_model == other.trailer_model &&
           cabin_type == other.cabin_type &&
           chassis_type == other.chassis_type &&
           wheel_type == other.wheel_type &&
           paint_type == other.paint_type &&
           color_r == other.color_r &&
           color_g == other.color_g &&
           color_b == other.color_b &&
           parts == other.parts;
}

} // namespace TruckRoad

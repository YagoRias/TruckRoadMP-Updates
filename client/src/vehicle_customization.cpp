#include "vehicle_customization.hpp"
#include "console_command.hpp"
#include "cheat_command.hpp"
#include "sii_sanitize.hpp"
#include "vehicle_appearance.hpp"
#include "dlc_fallback.hpp"
#include "actor_probe.hpp"
#include "native_actor_runtime.hpp"
#include "loaded_module.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_set>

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

/// Extracts the definition paths of the truck and of the trailer out of a
/// SAVE file (game.sii).
///
/// The save file holds the vehicle configuration of the player (the same
/// definition paths), and it is written by the game itself (F5 / F6). It is
/// the FALLBACK: the primary source is the game's own export
/// ("cheat export_truck" -> <home>/exported_truck.sii), which carries the
/// COMPLETE definition of every selected modification.
///
/// The blocks are recognised by their name: "truck" and "trailer" - the same
/// rule the save repair uses.
void CollectSaveDefPaths(const std::string& text, std::vector<std::string>& truck_parts,
                         std::vector<std::string>& trailer_parts, size_t truck_limit,
                         size_t trailer_limit) {
    enum class BlockKind { Other, Truck, Trailer };

    std::vector<BlockKind> stack;
    std::istringstream stream(text);
    std::string line;

    auto add_path = [](const std::string& token, std::vector<std::string>& out, size_t limit) {
        if (token.size() <= 5 || token.compare(0, 5, "/def/") != 0) return;
        if (out.size() >= limit) return;
        if (std::find(out.begin(), out.end(), token) == out.end()) out.push_back(token);
    };

    while (std::getline(stream, line)) {
        const std::string trimmed = line;
        if (trimmed.empty()) continue;

        const size_t brace = trimmed.find('{');
        if (brace != std::string::npos) {
            std::string head = trimmed.substr(0, brace);
            const size_t colon = head.find(':');
            if (colon != std::string::npos) head = head.substr(0, colon);
            // trim
            const size_t b = head.find_first_not_of(" \t\r\n");
            const size_t e = head.find_last_not_of(" \t\r\n");
            std::string key = (b == std::string::npos) ? std::string() : head.substr(b, e - b + 1);
            const size_t dot = key.find_last_of('.');
            if (dot != std::string::npos) key = key.substr(dot + 1);

            BlockKind kind = BlockKind::Other;
            if (key == "truck") kind = BlockKind::Truck;
            else if (key == "trailer") kind = BlockKind::Trailer;
            stack.push_back(kind);
            continue;
        }

        // A value line: the quoted tokens carry the definition paths.
        const BlockKind current = stack.empty() ? BlockKind::Other : stack.back();
        if (current == BlockKind::Truck || current == BlockKind::Trailer) {
            size_t pos = 0;
            while (pos < trimmed.size()) {
                const size_t start = trimmed.find('"', pos);
                if (start == std::string::npos) break;
                const size_t end = trimmed.find('"', start + 1);
                if (end == std::string::npos) break;
                const std::string token = trimmed.substr(start + 1, end - start - 1);
                pos = end + 1;
                if (current == BlockKind::Truck) add_path(token, truck_parts, truck_limit);
                else add_path(token, trailer_parts, trailer_limit);
            }
        }

        // Every block that ends on this line leaves the stack.
        for (size_t c = trimmed.find('}'); c != std::string::npos; c = trimmed.find('}', c + 1)) {
            if (!stack.empty()) stack.pop_back();
        }
    }
}

/// Resolves the game's user data directory (`Documents\<Game>`), where
/// `profiles/`, `steam_profiles/`, and `mod/` live. On modern ETS2/ATS
/// `get_game_home_dir()` IS already `Documents\<Game>`; if a custom `-homedir`
/// points to a `...\home` subdir, strip the trailing `\home` so callers find
/// sibling folders cleanly.
std::string GetGameUserDataDir(const std::string& home) {
    if (home.empty()) return std::string();
    std::string trimmed = home;
    while (!trimmed.empty() && (trimmed.back() == '\\' || trimmed.back() == '/')) {
        trimmed.pop_back();
    }
    const size_t slash = trimmed.find_last_of("\\/");
    if (slash != std::string::npos) {
        const std::string leaf = ToLower(trimmed.substr(slash + 1));
        if (leaf == "home") {
            return trimmed.substr(0, slash);
        }
    }
    return trimmed;
}

uint64_t GetFileWriteTime64(const std::string& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &fad)) {
        return 0;
    }
    if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return 0;
    return (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
           static_cast<uint64_t>(fad.ftLastWriteTime.dwLowDateTime);
}

/// Finds the most recent save file (quicksave / autosave) of the active
/// profile. Returns false when the player never saved the game.
bool ReadLatestSave(std::string& out) {
    const std::string home = get_game_home_dir();
    if (home.empty()) return false;

    const std::string base = GetGameUserDataDir(home);

    std::string best;
    std::filesystem::file_time_type best_time{};

    const char* groups[] = { "profiles", "steam_profiles" };
    for (const char* group : groups) {
        const std::string group_dir = base + "\\" + group;
        std::error_code ec;
        if (!std::filesystem::exists(group_dir, ec)) continue;

        for (std::filesystem::directory_iterator it(group_dir, ec), end;
             !ec && it != end; it.increment(ec)) {
            if (!it->is_directory(ec)) continue;
            const std::string save_dir = it->path().string() + "\\save";
            const char* kinds[] = { "quicksave", "autosave" };
            for (const char* kind : kinds) {
                const std::string candidate = save_dir + "\\" + kind + "\\game.sii";
                if (!std::filesystem::exists(candidate, ec)) continue;
                const auto modified = std::filesystem::last_write_time(candidate, ec);
                if (best.empty() || best_time < modified) {
                    best = candidate;
                    best_time = modified;
                }
            }
        }
    }

    if (best.empty()) return false;
    return ReadFileToString(best, out);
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

    // `eurotrucks2.exe` / `amtrucks.exe` lives in `<game_root>\bin\win_x64\`.
    // Walk up up to 3 parent directories until we find the folder holding
    // `def.scs` / `base.scs`, so `is_part_available()` and `stage_definition_file()`
    // resolve `<game_root>` rather than `<game_root>\bin\win_x64`.
    std::filesystem::path dir = std::filesystem::path(path).parent_path();
    std::filesystem::path fallback_dir = dir;
    for (int depth = 0; depth < 3 && !dir.empty(); ++depth) {
        std::error_code ec;
        if (std::filesystem::exists(dir / "def.scs", ec) ||
            std::filesystem::exists(dir / "base.scs", ec)) {
            cached = dir.string();
            return cached;
        }
        const std::string leaf = ToLower(dir.filename().string());
        if (leaf == "win_x64" || leaf == "win_x86" || leaf == "bin") {
            dir = dir.parent_path();
            fallback_dir = dir;
        } else {
            break;
        }
    }
    cached = fallback_dir.string();
    return cached;
}

std::string get_game_home_dir() {
    static std::string cached;
    if (!cached.empty()) return cached;

    char docs[MAX_PATH] = { 0 };
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, 0, docs))) {
        std::string base(docs);
        // Prefer the actively running game module (ETS2 vs ATS).
        const bool is_ats = (GetModuleHandleA("amtrucks.exe") != nullptr &&
                             GetModuleHandleA("eurotrucks2.exe") == nullptr);
        const char* games[2] = {
            is_ats ? "American Truck Simulator" : "Euro Truck Simulator 2",
            is_ats ? "Euro Truck Simulator 2" : "American Truck Simulator"
        };
        // Prism3D mounts VFS `/home/` directly to `Documents\<Game>` (verified
        // in game.log.txt: `[ufs] Home directory: 'C:/Users/.../Documents/Euro Truck Simulator 2'`
        // and `CHEAT - truck exported to '/home/exported_truck.sii'`).
        for (const char* game : games) {
            std::string candidate = base + "\\" + game;
            DWORD attrs = GetFileAttributesA(candidate.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                cached = candidate;
                return cached;
            }
        }
        // Fallback for legacy/custom layouts where a `home` subdir exists.
        for (const char* game : games) {
            std::string candidate = base + "\\" + game + "\\home";
            DWORD attrs = GetFileAttributesA(candidate.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                cached = candidate;
                return cached;
            }
        }
    }
    return cached;
}

void VehicleCustomizationSync::request_export() {
    request_export(NativeActorRuntime::get().is_world_ready(), false);
}

void VehicleCustomizationSync::request_export(bool world_ready, bool has_trailer) {
    // The retail game does NOT expose the developer "cheat" commands through
    // the console - the mod calls the sub handlers directly (cheat_invoke.hpp).
    // Never fire in the main menu / loading screen: doing so fails with
    // "truck export failed!" and wastes the cooldown right before world entry.
    const uint64_t now = GetTickCount64();
    bool do_truck = false;
    bool do_trailer = false;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!world_ready) {
            m_was_world_ready = false;
            m_exported_since_world_entry = false;
            m_last_has_trailer = false;
            return;
        }

        const std::string home = get_game_home_dir();
        const std::string truck_path = home.empty() ? std::string() : (home + "\\exported_truck.sii");
        const uint64_t cur_mtime = truck_path.empty() ? 0 : GetFileWriteTime64(truck_path);

        if (!m_was_world_ready) {
            // Fresh world entry: export immediately!
            m_was_world_ready = true;
            m_world_entry_export_mtime = cur_mtime;
            m_exported_since_world_entry = false;
            m_last_export_request = now;
            m_last_trailer_export_request = now;
            m_last_has_trailer = has_trailer;
            do_truck = true;
            do_trailer = true;
        } else {
            if (!m_exported_since_world_entry && cur_mtime != 0 &&
                (cur_mtime > m_world_entry_export_mtime ||
                 (m_world_entry_export_mtime == 0 && FileExists(truck_path)))) {
                m_exported_since_world_entry = true;
            }

            // Retry every 5 s until the first post-entry export succeeds, then
            // refresh every 30 s so garage/service upgrades propagate promptly.
            const uint64_t interval_ms = m_exported_since_world_entry ? 30000ULL : 5000ULL;
            if (m_last_export_request == 0 || (now - m_last_export_request) >= interval_ms) {
                m_last_export_request = now;
                m_last_trailer_export_request = now;
                do_truck = true;
                do_trailer = true;
            } else if (has_trailer && !m_last_has_trailer &&
                       (m_last_trailer_export_request == 0 ||
                        (now - m_last_trailer_export_request) >= 2000ULL)) {
                // Trailer just coupled -> export trailer immediately!
                m_last_trailer_export_request = now;
                do_trailer = true;
            }
            m_last_has_trailer = has_trailer;
        }
    }

    if (do_truck) {
        CheatCommand::get().enqueue("cheat export_truck");
    }
    if (do_trailer) {
        CheatCommand::get().enqueue("cheat export_trailer");
    }
}

std::string VehicleCustomizationSync::ensure_vanilla_fallback_truck_staged() {
    // Verified vanilla ETS2 `scania.s_2016` base-game template is in ETS2 `def.scs`.
    if (GetModuleHandleA("amtrucks.exe") != nullptr &&
        GetModuleHandleA("eurotrucks2.exe") == nullptr) {
        return std::string();
    }

    const std::string home = get_game_home_dir();
    if (home.empty()) return std::string();

    constexpr const char* kFallbackFile = "truckroad_fallback_truck.sii";
    const std::string disk_path = home + "\\" + kFallbackFile;

    std::error_code ec;
    if (std::filesystem::exists(disk_path, ec) && std::filesystem::file_size(disk_path, ec) > 256) {
        return std::string("/home/") + kFallbackFile;
    }

    const SiiDefinition clean =
        sanitize_sii_definition(vanilla_fallback_truck_sii(), "truckroad_fallback_truck");
    if (!clean.ok) return std::string();

    std::ofstream ofs(disk_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return std::string();
    ofs.write(clean.text.data(), static_cast<std::streamsize>(clean.text.size()));
    if (!ofs.good()) return std::string();
    return std::string("/home/") + kFallbackFile;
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
    } else {
        // The exported file is only missing when the cheat family could not be
        // registered (then the console answers "unknown command"). The save
        // file holds the same vehicle configuration (the game writes it
        // itself), so it is used as the fallback source of the definition
        // paths.
        std::string save_text;
        if (ReadLatestSave(save_text)) {
            CollectSaveDefPaths(save_text, truck_parts, trailer_parts,
                                kMaxTruckParts, kMaxTrailerParts);
        }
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
    // The body type and the definition id come from the game itself (the
    // telemetry map), so the remote client knows WHICH trailer it is - a
    // curtain sider, a box, a tipper, a tank or a car carrier.
    blob << "tbody=" << (telemetry.trailer_body_type[0] ? telemetry.trailer_body_type : "") << "\n";
    blob << "tdef=" << (telemetry.trailer_definition[0] ? telemetry.trailer_definition : "") << "\n";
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
        } else if (key == "tbody") {
            info.trailer_body_type = value;
        } else if (key == "tdef") {
            info.trailer_definition = value;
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

/// The index of the locally installed definitions.
///
/// The launcher writes it (it reads the .scs archives of the game folder), so
/// the client knows EXACTLY which definitions the game can load. A definition
/// that names an asset outside the index must never be handed to the engine.
class LocalAssetIndex {
public:
    static const LocalAssetIndex& get() {
        static LocalAssetIndex instance;
        return instance;
    }

    bool available() const { return !m_paths.empty(); }
    size_t size() const { return m_paths.size(); }

    bool contains(const std::string& path) const {
        if (m_paths.empty()) return false;
        if (m_paths.find(path) != m_paths.end()) return true;
        // The index stores the archive paths ("def/vehicle/..."), the game
        // addresses them with a leading slash ("/def/vehicle/...").
        if (!path.empty() && path[0] == '/') {
            return m_paths.find(path.substr(1)) != m_paths.end();
        }
        return m_paths.find("/" + path) != m_paths.end();
    }

private:
    LocalAssetIndex() {
        const char* app_data = getenv("APPDATA");
        if (!app_data) return;
        const std::string file = std::string(app_data) + "\\truckroad-launcher\\asset_index.txt";
        std::ifstream ifs(file);
        if (!ifs.is_open()) return;
        std::string line;
        while (std::getline(ifs, line)) {
            if (!line.empty()) m_paths.insert(line);
        }
    }

    std::unordered_set<std::string> m_paths;
};

/// True when the definition is really installed locally.
static bool IsInstalledLocally(const std::string& def_path);

/// True when the stand-in pack of the mod is installed in the game.
static bool IsStandinPackInstalled();

static bool IsInstalledLocally(const std::string& def_path) {
    const LocalAssetIndex& index = LocalAssetIndex::get();
    if (index.available()) return index.contains(def_path);
    return false;   // the index is not there -> the caller keeps the part
}

bool VehicleCustomizationSync::is_part_available(const std::string& def_path) {
    if (def_path.empty()) return false;
    if (def_path.compare(0, 5, "/def/") != 0) return true; // not a data path - always usable

    // ── The stand-in of the mod ──────────────────────────────────────────
    // The launcher generates the stand-in pack before the game starts. A path
    // that points at it is usable - but ONLY when the pack is really there,
    // otherwise the engine would crash on the missing file.
    if (vrm::is_standin_path(def_path)) {
        return IsStandinPackInstalled();
    }

    // ── The DLC ownership ────────────────────────────────────────────────
    // The definition path of a DLC part names its family ("/krone/..."), and
    // the archive of that DLC sits in the game root ("dlc_krone.scs"). If the
    // archive is missing, the part belongs to a DLC the local player does NOT
    // own - the engine cannot load it either, so the part is replaced by a
    // stand-in.
    const std::string family = vrm::dlc_family_of(def_path);
    if (!family.empty()) {
        const std::string root = get_game_root();
        if (!root.empty()) {
            const std::string archive = root + "\\" + vrm::dlc_archive_of(def_path);
            if (FileExists(archive)) return true;
            // Some installations use a folder instead of an archive.
            std::error_code ec;
            if (std::filesystem::is_directory(root + "\\" + vrm::dlc_archive_of(def_path), ec)) {
                return true;
            }
            // The archive is not there, but the stand-in pack may provide the
            // part - that is exactly what the stand-in is for.
            if (IsInstalledLocally(def_path)) return true;
            return false;
        }
        // The game root is unknown -> the part is kept (never break a vehicle).
        return true;
    }

    // A part of the base game: the index of the launcher knows exactly which
    // definitions are really installed.
    if (LocalAssetIndex::get().available()) {
        return IsInstalledLocally(def_path);
    }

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
            continue;
        }
        // 4-Tier Fallback: NEVER drop Tier 1 safety-critical parts (chassis, cabin,
        // headlights, rear bumper/lights, wheels, paint, powertrain), Tier 2 trailers,
        // or Tier 3 1.54+ cargo models — substitute verified vanilla defaults instead.
        // Only Tier 4 cosmetics are omitted when the local client lacks the DLC.
        const vrm::PartFallbackTier tier = vrm::classify_part_tier(part);
        if (tier == vrm::PartFallbackTier::Tier1SafetyCritical) {
            kept.push_back(vrm::tier1_vanilla_fallback(part, info.truck_model));
        } else if (tier == vrm::PartFallbackTier::Tier2Trailer) {
            kept.push_back(vrm::tier2_vanilla_trailer_part_fallback(part, false));
        } else if (tier == vrm::PartFallbackTier::Tier3Cargo) {
            kept.push_back(vrm::tier3_vanilla_cargo_proxy(part));
        }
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

bool VehicleCustomizationSync::mark_chunk_received(PendingBlob& pending, uint8_t chunk_index) {
    const size_t word = static_cast<size_t>(chunk_index) / 32u;
    if (word >= 3) return false;              // more than 96 chunks is impossible
    const uint32_t bit = 1u << (chunk_index % 32u);
    if (pending.received_mask[word] & bit) {
        return false;                          // duplicate chunk
    }
    pending.received_mask[word] |= bit;
    pending.received++;
    return true;
}

void VehicleCustomizationSync::evict_stale_locked(uint64_t now) {
    // Drop the entries that were not updated for a long time. Without this a
    // hostile server could keep a lot of half finished transfers alive and
    // exhaust the memory of the client.
    m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(),
                                    [now](const std::pair<uint32_t, PendingBlob>& e) {
                                        return e.second.last_update != 0 &&
                                               (now - e.second.last_update) > kPendingEntryTimeoutMs;
                                    }),
                    m_pending.end());

    m_pending_definitions.erase(
        std::remove_if(m_pending_definitions.begin(), m_pending_definitions.end(),
                       [now](const std::tuple<uint32_t, uint8_t, PendingBlob>& e) {
                           return std::get<2>(e).last_update != 0 &&
                                  (now - std::get<2>(e).last_update) > kPendingEntryTimeoutMs;
                       }),
        m_pending_definitions.end());

    // Hard cap: if the containers are still full (a hostile server that
    // refreshes every entry), the oldest entry is dropped.
    while (m_pending.size() > kMaxPendingEntries) {
        m_pending.erase(m_pending.begin());
    }
    while (m_pending_definitions.size() > kMaxPendingEntries) {
        m_pending_definitions.erase(m_pending_definitions.begin());
    }
}

bool VehicleCustomizationSync::accumulate_definition(uint32_t player_id, const VehicleDefinitionPacket& pkt,
                                                     std::string& out_definition) {
    // The chunk header comes from the network and is NOT trusted:
    //   * payload_len is a wire uint16_t (0..65535) while the payload array
    //     only holds VEHICLE_DEFINITION_CHUNK_SIZE bytes -> copying it
    //     unvalidated reads ~63 KB past the packet buffer and writes the
    //     leaked memory into a .sii file on disk,
    //   * chunk_index / chunk_count decide the write offset -> a hostile
    //     index would force a huge allocation.
    if (!validate_chunk_range(pkt.chunk_index, pkt.chunk_count, VEHICLE_DEFINITION_MAX_CHUNKS)) {
        return false;
    }
    const size_t len = clamp_payload_len(pkt.payload_len, sizeof(pkt.payload));
    const size_t offset = static_cast<size_t>(pkt.chunk_index) * VEHICLE_DEFINITION_CHUNK_SIZE;
    const size_t max_total = guard::max_blob_size(VEHICLE_DEFINITION_CHUNK_SIZE, VEHICLE_DEFINITION_MAX_CHUNKS);
    if (offset + len > max_total) {
        return false;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    const uint64_t now = GetTickCount64();

    auto it = std::find_if(m_pending_definitions.begin(), m_pending_definitions.end(),
                           [&](const std::tuple<uint32_t, uint8_t, PendingBlob>& e) {
                               return std::get<0>(e) == player_id && std::get<1>(e) == pkt.stream_id;
                           });
    if (it == m_pending_definitions.end()) {
        m_pending_definitions.emplace_back(player_id, pkt.stream_id, PendingBlob{});
        it = std::prev(m_pending_definitions.end());
        // The hard cap is applied AFTER the insert, otherwise the container
        // could grow by one entry per received packet.
        evict_stale_locked(now);
    }

    PendingBlob& pending = std::get<2>(*it);
    if (pending.expected != pkt.chunk_count) {
        pending = PendingBlob{};
        pending.expected = pkt.chunk_count;
    }

    if (!mark_chunk_received(pending, pkt.chunk_index)) {
        // Duplicate chunk - the blob is still incomplete.
        return false;
    }

    if (pending.data.size() < offset + len) {
        pending.data.resize(offset + len, '\0');
    }
    if (len > 0) {
        memcpy(&pending.data[offset], pkt.payload, len);
    }
    pending.last_update = now;

    if (pending.received >= pending.expected) {
        out_definition = pending.data;
        m_pending_definitions.erase(it);
        return true;
    }
    return false;
}

size_t VehicleCustomizationSync::pending_transfer_count() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pending.size();
}

size_t VehicleCustomizationSync::pending_definition_count() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pending_definitions.size();
}

/// True when the stand-in pack of the mod is installed in the game.
///
/// The launcher installs it automatically before the game starts. Without it a
/// definition that points at a stand-in would crash the game, so the staging
/// has to know it.
static bool IsStandinPackInstalled() {
    const std::string home = get_game_home_dir();
    if (home.empty()) return false;

    const std::string base = GetGameUserDataDir(home);
    if (base.empty()) return false;

    std::error_code ec;
    for (std::filesystem::directory_iterator it(base + "\\mod", ec), end;
         !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.rfind("trump_standin", 0) == 0) return true;
    }
    return false;
}

/// Writes a line into the client log (the same file the other modules use).
void LogCustomization(const std::string& msg) {
    OutputDebugStringA(("[VehicleCustomization] " + msg).c_str());
    const char* app_data = getenv("APPDATA");
    if (!app_data) return;
    const std::string path = std::string(app_data) + "\\truckroad-launcher\\client.log";
    try {
        std::ofstream ofs(path, std::ios::app);
        if (ofs.is_open()) ofs << "[VehicleCustomization] " << msg << std::endl;
    } catch (...) {}
}

/// The name of the mod folder the remote vehicles are written into. It lives
/// in the game root, because that is the place the engine's own vehicle
/// loader reads the definitions from.
constexpr const char* kRemoteModFolder = "trump_remote";

/// Resolves the engine primitives the native spawn needs and writes them into
/// the client log.
///
/// The vehicle manager holds the ACTIVE vehicle (the one the player drives) and
/// the unit holds the vehicle that was loaded last - that is where the spawned
/// vehicle of `cheat load_truck` ends up. The grid scale belongs to the
/// position type of the engine (three local floats plus two 16 bit grid
/// offsets), which the placement writer has to fill in.
///
/// Everything is read out of the game binary at runtime, so a game update that
/// moves the addresses does not break anything - the scan simply fails and the
/// native spawn stays disabled.
void LogNativeVehiclePrimitives() {
    static bool logged = false;
    if (logged) return;
    logged = true;

    LoadedModuleReader reader;
    if (!reader.open_game()) {
        LogCustomization("The game module could not be opened - the native vehicle "
                         "primitives are unknown.");
        return;
    }

    const native::NativeVehicleProbe probe = native::probe_native_vehicle(reader);
    if (!probe.valid) {
        LogCustomization("The native vehicle primitives were not found: " + probe.error);
        return;
    }

    char buffer[320];
    snprintf(buffer, sizeof(buffer),
             "Native vehicle primitives: the vehicle manager is at 0x%llX, the active "
             "vehicle at +0x%X, the loaded vehicle at +0x%X, the grid scale is %.1f.",
             static_cast<unsigned long long>(probe.manager_global_va),
             probe.manager_active_slot, probe.unit_loaded_slot,
             static_cast<double>(probe.grid_scale));
    LogCustomization(buffer);
}

/// Runtime switch replacing the old compile-time `kNativeVehicleSpawnEnabled`:
/// controlled via `TRMP_NATIVE_SPAWN=1|0`, `native_spawn.cfg`, or `/nativespawn on|off`.
inline bool IsNativeVehicleSpawnEnabled() {
    return NativeActorRuntime::get().is_enabled();
}

/// The manifest of that mod folder. The engine needs it to accept the folder
/// as a mod - without it the definitions would simply be ignored.
constexpr const char* kRemoteModManifest =
    "SiiNunit\n"
    "{\n"
    "\tmod : _nameless.trump_remote {\n"
    "\t\tdescription: \"TruckRoadMP - remote vehicles\"\n"
    "\t}\n"
    "}\n";

bool VehicleCustomizationSync::stage_definition_file(uint32_t player_id, uint8_t stream_id,
                                                    const std::string& definition) {
    if (definition.empty()) return false;

    const bool is_trailer = (stream_id == VEHICLE_DEFINITION_STREAM_TRAILER);
    const std::string block_name = std::string("trump_") + std::to_string(player_id) +
                                   (is_trailer ? "_trailer" : "_truck");

    // ── 4-Tier DLC Fallback Pipeline ──────────────────────────────────────
    // Sanitises multi-block SII exports (keeping vehicle, trailer, accessories,
    // wheels, paint, cargo, and slave_trailer chains), then applies:
    //   Tier 1 (safety-critical): never deleted -> vanilla def.scs defaults
    //   Tier 2 (trailers & slave_trailer): matched vanilla trailer_def.scs.*
    //   Tier 3 (1.54+ Cargo DLC): vanilla cargo proxy (prevents ghost cargo)
    //   Tier 4 (cosmetics): strip addon blocks + re-index accessories[] +
    //           compact paired slot_name[] / slot_hookup[] arrays.
    const bool standin_installed = IsStandinPackInstalled();
    auto path_avail = [](const std::string& p) -> bool {
        return VehicleCustomizationSync::is_part_available(p);
    };
    auto hookup_avail = [](const std::string& hookup_token) -> bool {
        if (hookup_token.empty()) return false;
        const std::string probe = "/def/vehicle/addon_hookups/" + hookup_token + "/";
        const std::string fam = vrm::dlc_family_of(probe);
        if (fam.empty()) return true;
        return VehicleCustomizationSync::is_part_available(probe);
    };

    const FourTierResolveResult resolved = resolve_sii_4tier(
        definition, block_name, path_avail, hookup_avail, standin_installed);
    if (!resolved.ok) {
        LogCustomization("Rejected the definition of player #" + std::to_string(player_id) +
                         ": " + resolved.error);
        return false;
    }

    const SiiDefinition& clean = resolved.definition;
    if (resolved.stats.tier1_substituted > 0 || resolved.stats.tier2_substituted > 0 ||
        resolved.stats.tier3_substituted > 0 || resolved.stats.tier4_blocks_stripped > 0 ||
        resolved.stats.tier4_hookups_pruned > 0) {
        char buf[256];
        snprintf(buf, sizeof(buf),
                 "4-Tier DLC fallback for player #%u: T1=%zu T2=%zu T3=%zu T4_strip=%zu "
                 "T4_hookups=%zu slaves=%zu standin=%d",
                 player_id,
                 resolved.stats.tier1_substituted,
                 resolved.stats.tier2_substituted,
                 resolved.stats.tier3_substituted,
                 resolved.stats.tier4_blocks_stripped,
                 resolved.stats.tier4_hookups_pruned,
                 resolved.stats.slave_trailers_preserved,
                 resolved.stats.used_standin_pack ? 1 : 0);
        LogCustomization(buf);
    }

    // ── Final Crash Guard ────────────────────────────────────────────────
    // After 4-tier substitution/stripping, verify every remaining `/def/...`
    // path is locally loadable before handing the file to the engine.
    {
        bool uses_standin = false;
        if (!clean.block_name.empty()) {
            if (vrm::is_standin_path(clean.block_name)) {
                uses_standin = true;
            } else if (clean.block_name.compare(0, 5, "/def/") == 0 &&
                       !is_part_available(clean.block_name)) {
                LogCustomization("The definition of player #" + std::to_string(player_id) +
                                 " was NOT staged: '" + clean.block_name + "' is not installed "
                                 "locally (the engine would crash on it).");
                return false;
            }
        }
        const std::vector<std::string> paths = collect_definition_paths(clean.text);
        for (const std::string& path : paths) {
            if (vrm::is_standin_path(path)) uses_standin = true;
        }
        if (uses_standin && !standin_installed) {
            LogCustomization("The definition of player #" + std::to_string(player_id) +
                             " was NOT staged: the stand-in pack is not installed.");
            return false;
        }
        for (const std::string& path : paths) {
            if (is_part_available(path)) continue;
            LogCustomization("The definition of player #" + std::to_string(player_id) +
                             " was NOT staged: '" + path + "' is not installed locally "
                             "(the engine would crash on it).");
            return false;
        }
    }

    // The raw definition is kept in the home directory - it is the copy the
    // mod itself parses (the parts of the vehicle). We ALSO write the 4-tier
    // sanitised definition to `<home>\truckroad_staged_<id>_<truck|trailer>.sii`
    // so Prism3D's always-mounted `/home/` VFS resolves it directly via
    // `load_unit_tree<vehicle_u>` / `<trailer_u>` without requiring Mod Manager.
    std::string staged_vfs_path;
    {
        const std::string home = get_game_home_dir();
        if (!home.empty()) {
            const char* suffix = is_trailer ? "_trailer.sii" : "_truck.sii";
            const std::string raw_path = home + "\\truckroad_" + std::to_string(player_id) + suffix;
            {
                std::ofstream ofs(raw_path, std::ios::binary | std::ios::trunc);
                if (ofs.is_open()) {
                    ofs.write(definition.data(), static_cast<std::streamsize>(definition.size()));
                }
            }

            const std::string staged_name =
                "truckroad_staged_" + std::to_string(player_id) + suffix;
            const std::string staged_disk_path = home + "\\" + staged_name;
            {
                std::ofstream ofs(staged_disk_path, std::ios::binary | std::ios::trunc);
                if (ofs.is_open()) {
                    ofs.write(clean.text.data(), static_cast<std::streamsize>(clean.text.size()));
                    staged_vfs_path = "/home/" + staged_name;
                }
            }
        }
    }

    // The sanitised definition is written into the game root, into a mod
    // folder: kept alongside `/home/` for compatibility & diagnostics.
    const std::string root = get_game_root();
    if (!root.empty()) {
        std::error_code ec;
        const std::string mod_dir = root + "\\" + kRemoteModFolder;
        const std::string base_dir = mod_dir + "\\base\\vehicle\\" + (is_trailer ? "trailer" : "truck");
        std::filesystem::create_directories(base_dir, ec);
        if (!ec) {
            const std::string manifest = mod_dir + "\\manifest.sii";
            if (!FileExists(manifest)) {
                std::ofstream ofs(manifest, std::ios::binary | std::ios::trunc);
                if (ofs.is_open()) {
                    ofs << kRemoteModManifest;
                }
            }

            const std::string path = base_dir + "\\" + block_name + ".sii";
            std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
            if (ofs.is_open()) {
                ofs.write(clean.text.data(), static_cast<std::streamsize>(clean.text.size()));
            }
        }
    }

    LogCustomization("Staged the " + std::string(clean.block_type) + " '" + clean.block_name +
                     "' of player #" + std::to_string(player_id) +
                     (staged_vfs_path.empty() ? " (mod dir only)." : (" -> " + staged_vfs_path + ".")));

    // ── Engine-native 3D spawn (§1.4 — Hat C) ────────────────────────────
    // Note: `cheat load_truck <path> -k` only preserves the player's truck in
    // UI browser screens; in-world it replaces the player's own truck!
    // Instead, NativeActorRuntime deserialises `staged_vfs_path` via
    // `load_unit_tree<vehicle_u>/<trailer_u>`, creates standalone
    // `game_physics_vehicle` + `game_trailer_actor` units, freezes physics,
    // mounts to live 3D scene via `scene_add`, and drives 60 Hz placement
    // (`vtable[+0x110]`) + Ghost/NCZ (`vtable[+0x1E8]`) when enabled via
    // `TRMP_NATIVE_SPAWN=1` or `/nativespawn on`.
    LogNativeVehiclePrimitives();

    if (!staged_vfs_path.empty()) {
        NativeActorRuntime::get().on_staged_definition(player_id, is_trailer, staged_vfs_path);
    }
    return true;
}

bool VehicleCustomizationSync::accumulate(uint32_t player_id, const VehicleCustomizationPacket& pkt, std::string& out_blob) {
    // The chunk header comes from the network and is NOT trusted:
    //   * payload_len is a wire uint16_t (0..65535) while the payload array
    //     only holds VEHICLE_CUSTOMIZATION_CHUNK_SIZE bytes -> copying it
    //     unvalidated reads ~63 KB past the packet buffer and writes the
    //     leaked memory into the .sii file on disk,
    //   * chunk_index / chunk_count decide the write offset -> a hostile
    //     index would force a huge allocation.
    if (!validate_chunk_range(pkt.chunk_index, pkt.chunk_count, VEHICLE_CUSTOMIZATION_MAX_CHUNKS)) {
        return false;
    }
    const size_t len = clamp_payload_len(pkt.payload_len, sizeof(pkt.payload));
    const size_t offset = static_cast<size_t>(pkt.chunk_index) * VEHICLE_CUSTOMIZATION_CHUNK_SIZE;
    const size_t max_total = guard::max_blob_size(VEHICLE_CUSTOMIZATION_CHUNK_SIZE, VEHICLE_CUSTOMIZATION_MAX_CHUNKS);
    if (offset + len > max_total) {
        return false;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    const uint64_t now = GetTickCount64();

    auto it = std::find_if(m_pending.begin(), m_pending.end(),
                           [player_id](const std::pair<uint32_t, PendingBlob>& e) { return e.first == player_id; });
    if (it == m_pending.end()) {
        m_pending.emplace_back(player_id, PendingBlob{});
        it = std::prev(m_pending.end());
        // The hard cap is applied AFTER the insert, otherwise the container
        // could grow by one entry per received packet.
        evict_stale_locked(now);
    }

    PendingBlob& pending = it->second;
    if (pending.expected != pkt.chunk_count || pending.hash != pkt.config_hash) {
        pending = PendingBlob{};
        pending.expected = pkt.chunk_count;
        pending.hash = pkt.config_hash;
    }

    if (!mark_chunk_received(pending, pkt.chunk_index)) {
        // Duplicate chunk - the blob is still incomplete.
        return false;
    }

    if (pending.data.size() < offset + len) {
        pending.data.resize(offset + len, '\0');
    }
    if (len > 0) {
        memcpy(&pending.data[offset], pkt.payload, len);
    }
    pending.last_update = now;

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
           trailer_body_type == other.trailer_body_type &&
           trailer_definition == other.trailer_definition &&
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

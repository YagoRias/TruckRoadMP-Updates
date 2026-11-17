#include "cheat_command.hpp"
#include "cheat_bridge.hpp"
#include "console_command.hpp"
#include "console_registry.hpp"
#include "vehicle_customization.hpp"

#include <windows.h>
#include <psapi.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

namespace TruckRoad {

namespace {

// The maximum length of a cheat command that is handed to the game.
constexpr size_t kMaxCommandLength = 256;

/// The return code of the cheat handler when the command was handled.
constexpr int kResultHandled = -2;

/// The commands the mod is allowed to run.
///
/// The cheat family also contains commands that would change the player's
/// game ("service" repairs the truck, "garage" moves the player to the
/// garage, "teleport" moves the truck somewhere else). Only the commands
/// that the mod actually needs are allowed - a mistyped command must never
/// mess up the running game. The list grows with the native vehicle path.
bool IsAllowedCommand(const std::string& command) {
    // The console dispatcher looks the command up by its FIRST word, so the
    // cheat family has to be addressed with its full name ("cheat export_truck").
    if (command == "cheat export_truck" || command == "cheat export_trailer") return true;

    // The native vehicle path: the game loads a real 3D vehicle out of a
    // definition file. The path is validated by the caller (it must stay
    // inside the game's own mod folder), so only the command itself is
    // checked here.
    if (command.rfind("cheat load_truck ", 0) == 0) return true;
    if (command.rfind("cheat load_bus ", 0) == 0) return true;

    return false;
}

/// True when the path of a "load_*" command is safe.
///
/// The game loads the definition file from disk, so the path has to stay
/// inside the folder the mod writes the staged definitions into (the game
/// root / "trump_remote"). A command that points somewhere else is refused.
bool IsAllowedLoadPath(const std::string& path) {
    if (path.empty()) return false;
    if (path.size() > MAX_PATH) return false;

    // Only an absolute path is accepted.
    if (path.size() < 3 || path[1] != ':' || (path[2] != '\\' && path[2] != '/')) {
        return false;
    }

    const std::string root = get_game_root();
    if (root.empty()) return false;

    std::string normalised_root = root;
    for (char& c : normalised_root) {
        if (c == '/') c = '\\';
    }
    if (!normalised_root.empty() && normalised_root.back() == '\\') {
        normalised_root.pop_back();
    }

    std::string normalised_path = path;
    for (char& c : normalised_path) {
        if (c == '/') c = '\\';
    }
    // No ".." may walk out of the folder.
    if (normalised_path.find("\\..\\") != std::string::npos) return false;

    const std::string prefix = normalised_root + "\\trump_remote\\";
    if (normalised_path.size() <= prefix.size()) return false;
    if (normalised_path.compare(0, prefix.size(), prefix) != 0) return false;

    // The file has to exist.
    return GetFileAttributesA(normalised_path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::string ToHex(uintptr_t value) {
    char buf[32] = { 0 };
    std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(value));
    return std::string(buf);
}

void LogLine(const std::string& msg) {
    char path[MAX_PATH] = { 0 };
    const DWORD n = GetEnvironmentVariableA("APPDATA", path, sizeof(path));
    std::string target;
    if (n > 0 && n < sizeof(path)) {
        target = std::string(path) + "\\truckroad-launcher\\client.log";
    } else {
        target = "truckroad_client.log";
    }
    try {
        std::ofstream ofs(target, std::ios::app);
        if (ofs.is_open()) ofs << "[CheatCommand] " << msg << std::endl;
    } catch (...) {}
}

/// A reader for the LOADED game module. In memory a virtual address is the
/// base plus the offset, so the lookup is a bounds check.
class LoadedModuleReader : public cheat::ImageReader {
public:
    bool open(HMODULE module) {
        MODULEINFO info{};
        if (!GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info))) return false;
        m_base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
        m_size = info.SizeOfImage;
        // The section table of the loaded image is the same as the one in the
        // file - it is read from the image itself.
        uint64_t image_base = 0;
        if (!cheat::parse_pe_regions(reinterpret_cast<const uint8_t*>(m_base), m_size,
                                     image_base, m_regions)) {
            return false;
        }
        return true;
    }

    const uint8_t* at(uint64_t va) const override {
        if (va < m_base || va >= m_base + m_size) return nullptr;
        return reinterpret_cast<const uint8_t*>(va);
    }

    /// The loaded image is writable in its data sections - that is where the
    /// console command list lives.
    uint8_t* write_at(uint64_t va) override {
        if (va < m_base || va >= m_base + m_size) return nullptr;
        return reinterpret_cast<uint8_t*>(va);
    }

    const std::vector<cheat::PeRegion>& regions() const override { return m_regions; }
    uint64_t image_base() const override { return m_base; }
    uint64_t image_end() const override { return m_base + m_size; }

private:
    std::vector<cheat::PeRegion> m_regions;
    uintptr_t m_base = 0;
    size_t m_size = 0;
};

} // namespace

void CheatCommand::initialize() {
    try_init_throttled();
}

bool CheatCommand::scan_and_bind() {
    HMODULE game = GetModuleHandleA("eurotrucks2.exe");
    if (!game) game = GetModuleHandleA("amtrucks.exe");
    if (!game) {
        m_bind_error = "game module not found";
        return false;
    }

    LoadedModuleReader reader;
    if (!reader.open(game)) {
        m_bind_error = "the game image could not be read";
        return false;
    }

    const cheat::ScanResult result = cheat::scan_cheat_handler(reader);
    if (result.handler == 0) {
        m_bind_error = result.error.empty() ? "the cheat command was not found" : result.error;
        return false;
    }

    m_handler = result.handler;
    m_node_va = result.node_va;
    m_bind_error.clear();
    log("The cheat handler is bound (" + ToHex(m_handler) + ", node " +
        ToHex(static_cast<uintptr_t>(result.node_va)) + ", " +
        std::to_string(result.candidates) + " candidate).");

    // ── Register the family in the console command table ───────────────────
    // The `cheat` node is complete in the game's command table, but it is not
    // linked into the list the dispatcher walks - that is the only reason why
    // "cheat export_truck" used to be answered with "unknown command".
    // Linking it in makes the game build the command holder itself, so the
    // family runs on the safe path (no hand made holder, no crash).
    register_in_console_table(reader, result.node_va);
    return true;
}

void CheatCommand::register_in_console_table(cheat::ImageReader& reader, uint64_t node_va) {
    // The dispatcher has to be bound first - the console command list is
    // loaded by its code.
    ConsoleCommand::get().initialize();
    const uintptr_t dispatcher = ConsoleCommand::get().executor_address();
    if (dispatcher == 0) {
        log("The cheat family stays inactive (the console dispatcher is not bound).");
        return;
    }

    cheat::ConsoleList list;
    std::string error;
    if (!cheat::find_console_list(reader, dispatcher, list, error)) {
        log("The cheat family stays inactive (" + error + ").");
        return;
    }

    if (!cheat::register_command_node(reader, node_va, list, error)) {
        log("The cheat family stays inactive (" + error + ").");
        return;
    }

    log("The 'cheat' command family is registered in the console command table "
        "(node " + cheat::node_name(reader, node_va) + ").");
    log("Console list: " + cheat::describe_list(reader, list));
}

bool CheatCommand::ensure_registered() {
    if (m_node_va == 0) return false;

    HMODULE game = GetModuleHandleA("eurotrucks2.exe");
    if (!game) game = GetModuleHandleA("amtrucks.exe");
    if (!game) return false;

    LoadedModuleReader reader;
    if (!reader.open(game)) return false;

    const uintptr_t dispatcher = ConsoleCommand::get().executor_address();
    if (dispatcher == 0) return false;

    cheat::ConsoleList list;
    std::string error;
    if (!cheat::find_console_list(reader, dispatcher, list, error)) return false;
    if (!cheat::register_command_node(reader, m_node_va, list, error)) return false;

    // The game rebuilds the command table while it loads its profile: the
    // registration made at start up is overwritten then. Repeating it right
    // before the command is the only way to survive that.
    return true;
}

bool CheatCommand::try_init_throttled() {
    if (m_handler != 0) return true;
    if (m_initialized) return false;

    const uint64_t now = GetTickCount64();
    if (m_last_scan_attempt_tick != 0 && (now - m_last_scan_attempt_tick) < 5000) {
        return false;
    }
    m_last_scan_attempt_tick = now;
    m_initialized = true;

    if (scan_and_bind()) return true;

    if (m_last_fail_log_tick == 0 || (now - m_last_fail_log_tick) > 60000) {
        m_last_fail_log_tick = now;
        log("The cheat handler was not found - the vehicle definition export is "
            "unavailable (" + m_bind_error + ").");
    }
    return false;
}

void CheatCommand::enqueue(const std::string& command) {
    if (command.empty()) return;
    std::lock_guard<std::mutex> lock(m_queue_mutex);
    if (m_pending.size() >= 16) m_pending.pop_front();
    m_pending.push_back(command);
}

void CheatCommand::process_pending() {
    std::string command;
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        if (m_pending.empty()) return;
        command = m_pending.front();
        m_pending.pop_front();
    }

    // This runs on the game's main thread - the only thread the game's
    // command handlers may be called from.
    execute(command);
}

bool CheatCommand::execute(const std::string& command) {
    // The cheat node is only scanned for the diagnostics - the command itself
    // runs through the console dispatcher (see the note below), so the scan
    // must never block it.
    if (m_handler == 0) {
        try_init_throttled();
    }

    if (command.empty() || command.size() >= kMaxCommandLength) {
        log("Cheat command rejected (empty or too long): " + command);
        return false;
    }
    if (!IsAllowedCommand(command)) {
        log("Cheat command rejected (not allowed): " + command);
        return false;
    }
    // The load commands carry a path - it has to stay inside the folder the
    // mod writes the staged definitions into.
    if (command.rfind("cheat load_truck ", 0) == 0 || command.rfind("cheat load_bus ", 0) == 0) {
        const std::string path = command.substr(command.find(' ') + 1);
        // The path is the SECOND word - the first one is "cheat".
        const size_t second = path.find(' ');
        const std::string file = (second == std::string::npos) ? path : path.substr(second + 1);
        if (!IsAllowedLoadPath(file)) {
            log("Cheat command rejected (the path is not inside the staged vehicle folder): " + file);
            return false;
        }
    }

    // ── The execution ────────────────────────────────────────────────────
    // The cheat handler is NOT called directly. A console command handler does
    // NOT receive the command as a plain string: the console dispatcher parses
    // the line and builds a holder with an argv array (the argv is at +0x18,
    // the argument count at +0x20 of that holder), and the handler reads the
    // arguments from there.
    //
    // Calling the handler with a bare std::string therefore reads past the
    // end of the object and CRASHES the game. That was measured in a live
    // test on 15.11.2026 (ETS2 1.62.3.3s): the crash landed inside the cheat
    // sub command dispatcher at RVA 0x5B333F, right after the handler was
    // bound.
    //
    // The console dispatcher is used instead: it builds the holder exactly the
    // way the game does, it runs on the game's main thread and it answers
    // "unknown command" (-3) instead of crashing when the command is not
    // registered. The `cheat` node is linked into the console table by
    // scan_and_bind(), so the family is found and the holder is the game's
    // own - the safe path.
    // The game rebuilds its console command table while it loads the profile,
    // which overwrites the registration made at start up. The command family
    // is therefore registered again right before the command runs.
    ensure_registered();

    // The dispatcher hashes the WHOLE command line and compares it with the
    // hash of the command node (and afterwards with its name). A node whose
    // name is the complete command therefore matches it - the mod owns such a
    // node and links it into the list right before the command runs.
    if (command.rfind("cheat ", 0) == 0) {
        m_owned_command = command;
        m_owned_node.name = m_owned_command.c_str();
        m_owned_node.handler = m_handler;
        m_owned_node.hash = cheat::command_name_hash(m_owned_command);

        HMODULE game = GetModuleHandleA("eurotrucks2.exe");
        if (!game) game = GetModuleHandleA("amtrucks.exe");
        LoadedModuleReader reader;
        const uintptr_t dispatcher = ConsoleCommand::get().executor_address();
        if (game && dispatcher != 0 && reader.open(game)) {
            cheat::ConsoleList list;
            std::string error;
            if (cheat::find_console_list(reader, dispatcher, list, error)) {
                if (!cheat::link_owned_node(reader, list, m_owned_node)) {
                    log("The cheat command could not be linked into the console table.");
                }
            }
        }
    }

    const bool handled = ConsoleCommand::get().execute(command);

    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        ++m_processed_count;
    }

    log("Cheat command handed to the console dispatcher: " + command +
        (handled ? " (handled)" : " (not registered in this build)"));
    return handled;
}

void CheatCommand::log(const std::string& msg) const {
    LogLine(msg);
}

} // namespace TruckRoad

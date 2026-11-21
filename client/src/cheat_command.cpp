#include "cheat_command.hpp"
#include "cheat_bridge.hpp"
#include "cheat_invoke.hpp"
#include "console_command.hpp"
#include "console_registry.hpp"
#include "vehicle_customization.hpp"
#include "loaded_module.hpp"
#include "world_access.hpp"

#include <windows.h>
#include <psapi.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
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

    // In-game vehicle + attached trailer + cargo repair (/fix).
    // Verified on ETS2 1.62.3.3s & ATS 1.62.2.2s: 0-arg `cheat repair` repairs
    // the driven vehicle (truck/bus/car), entire attached slave_trailer chain,
    // trailer cargo damage, and car-job cargo damage in one atomic call.
    if (command == "cheat repair" || command == "cheat repair trailer") return true;

    // The native vehicle path: the game loads a real 3D vehicle out of a
    // definition file. The path is validated by the caller (it must stay
    // inside the game's own mod folder), so only the command itself is
    // checked here.
    if (command.rfind("cheat load_truck ", 0) == 0) return true;
    if (command.rfind("cheat load_trailer ", 0) == 0) return true;
    if (command.rfind("cheat load_bus ", 0) == 0) return true;

    return false;
}

/// Verifies all 7 unchecked pointer/vtable preconditions of `cheat repair`
/// before calling the native sub-handler directly. Prevents null-pointer
/// crashes when `/fix` is triggered in the main menu, loading screen, garage,
/// or dealership without an active driven vehicle.
bool IsRepairTargetReady(uint64_t repair_handler_va, std::string& out_reason) {
    LoadedModuleReader reader;
    if (!reader.open_game()) {
        out_reason = "game module not loaded";
        return false;
    }

    const cheat::RepairAccess access = cheat::parse_repair_access(reader, repair_handler_va);
    if (!access.valid) {
        out_reason = "repair safety offsets could not be resolved from this game build";
        return false;
    }

    // 1) g_game_ctrl non-null & alive bit set (bit 31 of +0x08)
    uint64_t world = 0;
    if (!read_ptr_or_live(reader, access.game_ctrl_global_va, world) || world == 0) {
        out_reason = "not_in_world: game world is not loaded yet";
        return false;
    }
    uint32_t world_flags = 0;
    if (!safe_read_live_memory(world + 8, world_flags) || ((world_flags >> 31) & 1u) == 0) {
        out_reason = "not_in_world: game world unit is inactive";
        return false;
    }

    // 2) game_actor_u* ([world + 0x31B0])
    uint64_t actor = 0;
    if (!safe_read_live_memory(world + access.actor_offset, actor) || actor == 0) {
        out_reason = "not_driving: no active player actor (menu/loading)";
        return false;
    }

    // 3) game_physics_vehicle_u* ([actor + 0x18])
    uint64_t phys_veh = 0;
    if (!safe_read_live_memory(actor + access.phys_vehicle_offset, phys_veh) || phys_veh == 0) {
        out_reason = "not_driving: no active vehicle physics body (garage/menu)";
        return false;
    }

    // 4) vehicle_u* ([phys_veh + 0x1F8]) and vtable[+0x68] executable check
    uint64_t veh_unit = 0;
    if (!safe_read_live_memory(phys_veh + access.vehicle_unit_offset, veh_unit) || veh_unit == 0) {
        out_reason = "not_driving: no active vehicle unit";
        return false;
    }
    uint64_t vtable = 0;
    if (!safe_read_live_memory(veh_unit, vtable) || vtable == 0) {
        out_reason = "not_driving: vehicle vtable unreadable";
        return false;
    }
    uint64_t repair_vfn = 0;
    if (!safe_read_live_memory(vtable + 0x68, repair_vfn) ||
        !cheat::is_in_executable_section(reader, repair_vfn)) {
        out_reason = "not_driving: vehicle repair vtable slot invalid";
        return false;
    }

    // 5) g_economy -> player_u* ([g_economy] -> +0x18)
    uint64_t economy = 0;
    if (!read_ptr_or_live(reader, access.economy_global_va, economy) || economy == 0) {
        out_reason = "not_in_world: economy controller is null";
        return false;
    }
    uint64_t player = 0;
    if (!safe_read_live_memory(economy + access.player_offset, player) || player == 0) {
        out_reason = "not_in_world: player profile pointer is null";
        return false;
    }

    return true;
}

/// Splits a command line into its arguments.
///
/// The game's own tokenizer breaks the line at spaces and removes the quotes
/// around an argument - the mod does the same, so the arguments the engine
/// sees are the ones the mod built.
std::vector<std::string> SplitCommandLine(const std::string& command) {
    std::vector<std::string> parts;
    std::string current;
    bool in_quotes = false;
    bool has_token = false;

    for (char c : command) {
        if (c == '"') {
            in_quotes = !in_quotes;
            has_token = true;
            continue;
        }
        if (c == ' ' && !in_quotes) {
            if (has_token) {
                parts.push_back(current);
                current.clear();
                has_token = false;
            }
            continue;
        }
        current.push_back(c);
        has_token = true;
    }
    if (has_token) parts.push_back(current);
    return parts;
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
using cheat::ImageReader;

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
    if (command.rfind("cheat load_truck ", 0) == 0 ||
        command.rfind("cheat load_trailer ", 0) == 0 ||
        command.rfind("cheat load_bus ", 0) == 0) {
        const std::vector<std::string> load_parts = SplitCommandLine(command);
        const std::string file = (load_parts.size() >= 3) ? load_parts[2] : "";
        if (!IsAllowedLoadPath(file)) {
            log("Cheat command rejected (the path is not inside the staged vehicle folder): " + file);
            return false;
        }
    }

    // ── The direct path ───────────────────────────────────────────────────
    // The retail game does not answer "cheat <sub command>" through its own
    // console: the dispatcher finds the `cheat` node, but the cheat sub
    // dispatcher looks the second word up in its OWN table - and that table is
    // empty in the retail build ("Unknown cheat '%s'." -> -3).
    //
    // The sub handlers themselves are ordinary code though. The mod calls them
    // directly with a hand made command holder - the holder has the exact
    // layout the engine builds (see client/include/cheat_invoke.hpp), so the
    // engine reads the arguments out of it the way it expects.
    //
    // The holder lives in the memory of the mod and every string in it has no
    // owner, so the engine never frees anything of the mod.
    {
        const std::vector<std::string> parts = SplitCommandLine(command);
        if (parts.size() >= 2 && parts[0] == "cheat") {
            const std::string sub = parts[1];
            const std::vector<std::string> args(parts.begin() + 2, parts.end());

            uint64_t handler = 0;
            const bool known = resolve_sub_handler(sub, handler);
            if (known && handler != 0) {
                // Pre-invocation crash guard for `cheat repair`: verifies
                // g_game_ctrl -> actor -> phys_veh -> vehicle_u (+vtable) AND
                // g_economy -> player are all live non-null pointers so calling
                // /fix in the main menu, garage or dealership can NEVER crash.
                if (sub == "repair") {
                    std::string guard_reason;
                    if (!IsRepairTargetReady(handler, guard_reason)) {
                        {
                            std::lock_guard<std::mutex> lock(m_sub_mutex);
                            m_sub_error = guard_reason;
                        }
                        log("Cheat sub command 'repair' blocked by safety guard (" +
                            guard_reason + ")");
                        return false;
                    }
                }

                std::string error;
                const bool ok = cheat::invoke_sub_command(handler, m_node_va, sub, args, error);
                {
                    std::lock_guard<std::mutex> lock(m_sub_mutex);
                    m_sub_error = ok ? "" : error;
                }
                {
                    std::lock_guard<std::mutex> lock(m_queue_mutex);
                    ++m_processed_count;
                }
                log("Cheat sub command '" + sub + "' " +
                    (ok ? "executed" : "failed (" + error + ")"));
                return ok;
            }
            std::string reason;
            {
                std::lock_guard<std::mutex> lock(m_sub_mutex);
                reason = m_sub_error;
            }
            log("The cheat sub command '" + sub + "' is not available in this build (" +
                reason + ").");
            // Never fall back to the retail console dispatcher for `repair`
            // (its sub-table is empty and would silently return -3).
            if (sub == "repair") {
                return false;
            }
        }
    }

    // ── The fallback: the game's own console dispatcher ──────────────────
    // The dispatcher hashes the FIRST word of the line and compares it with
    // the name hash of the command node, so the `cheat` node has to be in the
    // list. The game rebuilds its command table while it loads the profile -
    // the registration is therefore repeated right before the command runs.
    ensure_registered();

    const bool handled = ConsoleCommand::get().execute(command);

    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        ++m_processed_count;
    }

    log("Cheat command handed to the console dispatcher: " + command +
        (handled ? " (handled)" : " (not registered in this build)"));
    return handled;
}

/// Finds the handler of a cheat sub command and remembers it.
///
/// The lookup scans the registration code of the cheat family, so it survives
/// a game update as long as the names stay the same.
bool CheatCommand::resolve_sub_handler(const std::string& sub, uint64_t& handler) {
    {
        std::lock_guard<std::mutex> lock(m_sub_mutex);
        auto found = m_sub_handlers.find(sub);
        if (found != m_sub_handlers.end()) {
            handler = found->second;
            return handler != 0;
        }
    }

    HMODULE game = GetModuleHandleA("eurotrucks2.exe");
    if (!game) game = GetModuleHandleA("amtrucks.exe");
    if (!game) {
        m_sub_error = "the game module was not found";
        return false;
    }

    LoadedModuleReader reader;
    if (!reader.open(game)) {
        m_sub_error = "the game image could not be read";
        return false;
    }

    const cheat::SubCommand found = cheat::find_sub_command(reader, sub);
    uint64_t address = found.handler;

    {
        std::lock_guard<std::mutex> lock(m_sub_mutex);
        m_sub_handlers[sub] = address;
        m_sub_error = found.error;
    }
    handler = address;
    return address != 0;
}

void CheatCommand::log(const std::string& msg) const {
    LogLine(msg);
}

} // namespace TruckRoad

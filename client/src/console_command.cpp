#include "console_command.hpp"
#include "cheat_bridge.hpp"
#include "console_registry.hpp"
#include "dynamic_scanner.hpp"
#include "loaded_module.hpp"
#include "world_access.hpp"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace TruckRoad {

namespace {

// The game's console command dispatcher.
//
//   int __fastcall ets2_exec_cmd(const void* cmd_holder, int queue_id);
//
// RCX points to the command string holder, EDX is the queue id (-1 executes the command
// immediately, any other value queues it for later processing). EAX returns -2
// (0xFFFFFFFE) when the command was handled and -3 (0xFFFFFFFD) when the command name is
// unknown to the game.
//
// The string holder uses the game's MSVC std::string layout:
//
//   +0x00  const char* data      (points at the characters)
//   +0x08  char        pad[8]    (16 byte small string buffer in front of it)
//   +0x10  size_t      size
//   +0x18  size_t      capacity
//
// The client is built against a different STL, so the holder is assembled by hand instead
// of handing a std::string to the game.
//
// The dispatcher MUST be called from the game's main/render thread: the command handlers
// (g_set_time, g_set_weather, ...) operate on the world and render state directly.
//
// The signature is located with a byte-pattern scan. A game update can change the
// function's prologue, so several signatures are tried from the most specific to the
// most generic one and only a pattern that matches EXACTLY ONCE is accepted - binding
// the wrong code would crash the game.
const char* kExecCmdPatterns[] = {
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24 00 F4 FF FF 48 81 EC 00 0D 00 00",
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24 00 F4 FF FF",
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24",
    "48 89 4C 24 08 55 41 54 41 55",
};

/// The commands the mod needs but the retail game does not link into its
/// console command list.
///
/// `g_set_weather` exists in the game - the node carries the name, the handler
/// and the queue id - but the retail build leaves it out of the list the
/// dispatcher walks, so the command is answered with "unknown command" (-3).
/// `g_set_time` IS in the list and works, which proves that the handler itself
/// is fine.
///
/// The mod links the node into the list (the same way it links the `cheat`
/// node) and writes the name hash into it - the dispatcher compares the hash
/// of the FIRST word of the line with that field.
const char* const kExtraCommands[] = {
    "g_set_weather",
};

// Return code of the dispatcher for an unknown command name.
constexpr int kResultUnknownCommand = -3;  // 0xFFFFFFFD

// Maximum length of a console command that is handed to the game.
constexpr size_t kMaxCommandLength = 256;

// MSVC std::string layout as used by the game.
struct GameString {
    const char* data;      // +0x00
    char        pad[8];    // +0x08
    uint64_t    size;      // +0x10
    uint64_t    capacity;  // +0x18
};
static_assert(sizeof(GameString) == 0x20, "unexpected GameString layout");

std::string ToHex(uintptr_t value) {
    char buf[32] = { 0 };
    std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(value));
    return std::string(buf);
}

void LogLine(const std::string& msg) {
    char path[MAX_PATH] = { 0 };
    DWORD n = GetEnvironmentVariableA("APPDATA", path, sizeof(path));
    std::string target;
    if (n > 0 && n < sizeof(path)) {
        target = std::string(path) + "\\truckroad-launcher\\client.log";
    } else {
        target = "truckroad_client.log";
    }
    try {
        std::ofstream ofs(target, std::ios::app);
        if (ofs.is_open()) {
            auto now = std::chrono::system_clock::now();
            std::time_t tt = std::chrono::system_clock::to_time_t(now);
            char buf[32] = { 0 };
            std::strftime(buf, sizeof(buf), "%H:%M:%S", std::localtime(&tt));
            ofs << "[" << buf << "] [ConsoleCommand] " << msg << std::endl;
        }
    } catch (...) {}
}

} // namespace

void ConsoleCommand::log(const std::string& msg) const {
    LogLine(msg);
}

void ConsoleCommand::initialize() {
    if (m_executor != 0) return;
    try_init_throttled();
}

bool ConsoleCommand::scan_and_bind() {
    HMODULE game = GetModuleHandleA("eurotrucks2.exe");
    if (!game) game = GetModuleHandleA("amtrucks.exe");
    if (!game) {
        m_bind_error = "game module not found";
        return false;
    }

    MODULEINFO info{};
    if (!GetModuleInformation(GetCurrentProcess(), game, &info, sizeof(info))) {
        m_bind_error = "module info unavailable";
        return false;
    }
    m_game_base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
    m_game_end = m_game_base + info.SizeOfImage;

    // A game update can change the function prologue, therefore several signatures are
    // tried from the most specific to the most generic one and only a pattern that
    // matches EXACTLY ONCE is accepted - binding the wrong code would crash the game.
    uintptr_t exec = 0;
    for (const char* pattern : kExecCmdPatterns) {
        std::vector<uint8_t> bytes;
        std::string mask;
        if (!Scanner::ParseIdaPattern(pattern, bytes, mask)) continue;

        uintptr_t found = 0;
        int matches = 0;
        for (size_t i = 0; i + bytes.size() <= info.SizeOfImage; ++i) {
            bool ok = true;
            for (size_t j = 0; j < bytes.size(); ++j) {
                if (mask[j] == 'x' &&
                    *reinterpret_cast<const uint8_t*>(m_game_base + i + j) != bytes[j]) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                ++matches;
                if (matches == 1) found = m_game_base + i;
                if (matches > 1) break;
            }
        }

        if (matches == 1) {
            exec = found;
            break;
        }
    }

    if (exec == 0) {
        m_bind_error = "console command dispatcher pattern not found (game update?)";
        return false;
    }
    if (exec < m_game_base || exec >= m_game_end) {
        m_bind_error = "console command dispatcher outside the game image";
        return false;
    }

    m_executor = exec;
    m_bind_error.clear();
    log("Console command dispatcher bound (ets2_exec_cmd=" + ToHex(exec) + ").");
    return true;
}

bool ConsoleCommand::try_init_throttled() {
    if (m_executor != 0) return true;
    if (m_initialized) return m_executor != 0;

    const uint64_t now = GetTickCount64();
    // A failed scan is retried at most every 5 seconds, otherwise the game would
    // scan its own image over and over again.
    if (m_last_scan_attempt_tick != 0 && (now - m_last_scan_attempt_tick) < 5000) {
        return false;
    }
    m_last_scan_attempt_tick = now;
    m_initialized = true;

    if (scan_and_bind()) {
        return true;
    }

    // The failure is reported once per minute instead of once per frame.
    if (m_last_fail_log_tick == 0 || (now - m_last_fail_log_tick) > 60000) {
        m_last_fail_log_tick = now;
        log("Console command dispatcher not found - server environment sync is unavailable (" +
            m_bind_error + ").");
    }
    return false;
}

void ConsoleCommand::enqueue(const std::string& command) {
    if (command.empty()) return;

    std::lock_guard<std::mutex> lock(m_queue_mutex);
    // The queue only carries the latest environment state, so an unbounded growth is not
    // needed - the oldest entry is dropped instead.
    if (m_pending.size() >= 64) {
        m_pending.pop_front();
    }
    m_pending.push_back(command);
}

void ConsoleCommand::process_pending() {
    std::string command;
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        if (m_pending.empty()) return;
        command = std::move(m_pending.front());
        m_pending.pop_front();
    }

    // Every command that leaves the queue counts as processed - even when the
    // dispatcher is not available (then the command is dropped silently instead of
    // spamming the log once per frame).
    m_processed_count.fetch_add(1);

    if (!try_init_throttled()) {
        // The dispatcher is not available - the queued commands are dropped silently
        // (and counted) instead of writing a log line for every frame.
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        const size_t dropped = m_pending.size();
        m_pending.clear();
        m_processed_count.fetch_add(dropped);
        return;
    }
    if (m_executor == 0) {
        return;
    }

    // This runs on the game's main/render thread, which is the only thread the game's
    // console engine may be called from. Exactly 1 command per frame is executed to
    // prevent flooding the engine.
    execute(command);
}

bool ConsoleCommand::execute(const std::string& command) {
    if (m_executor == 0) {
        try_init_throttled();
    }
    if (m_executor == 0) return false;

    if (command.empty() || command.size() >= kMaxCommandLength) {
        log("Console command rejected (empty or too long): " + command);
        return false;
    }

    // The game rebuilds its console command table while it loads the profile -
    // the registration of the extra commands is therefore repeated right
    // before the command runs.
    register_extra_commands();

    // `g_set_weather` writes into the weather controller of the RUNNING world.
    // In the main menu (and in the garage) that controller does not exist and
    // the game crashes on the null pointer - measured in the live test on
    // 21.11.2026 (access violation at RVA 0x4FC2B7).
    // `g_set_weather` and `g_set_time` write into the weather controller of
    // the RUNNING world. In the main menu (and in the garage) that controller
    // does not exist and the game crashes on the null pointer - measured in the
    // live test on 21.11.2026 (access violation at RVA 0x4FC2B7).
    if (command.rfind("g_set_", 0) == 0) {
        if (!is_world_environment_available_now()) {
            static uint64_t s_last_skip_log = 0;
            const uint64_t now = GetTickCount64();
            if (s_last_skip_log == 0 || (now - s_last_skip_log) > 60000) {
                s_last_skip_log = now;
                log("The environment command '" + command +
                    "' stays on hold - the world is not loaded yet.");
            }
            return false;
        }
    }

    using ExecCmdFn = int(__fastcall*)(const void*, int);
    ExecCmdFn fn = reinterpret_cast<ExecCmdFn>(m_executor);

    // The command text has to stay alive for the duration of the call. A thread local
    // buffer keeps the pointer valid for the whole call without touching the heap.
    static thread_local char s_command_text[kMaxCommandLength];

    const size_t length = command.size();
    std::memcpy(s_command_text, command.c_str(), length);
    s_command_text[length] = '\0';

    GameString holder{};
    holder.data = s_command_text;
    holder.size = length;
    holder.capacity = length;

    int result = 0;
    try {
        // queue id -1 -> execute the command right away.
        result = fn(&holder, -1);
    } catch (...) {
        log("Console command execution raised an exception: " + command);
        return false;
    }

    if (result == kResultUnknownCommand) {
        log("Console command rejected by the game (unknown command): " + command);
        return false;
    }

    log("Console command executed: " + command + " (rc=" + std::to_string(result) + ")");
    return true;
}

/// Links the commands the mod needs into the console command list of the game.
///
/// The nodes are complete in the game's command table - they are only missing
/// from the list the dispatcher walks. Linking them in and writing their name
/// hash makes the game find them.
bool ConsoleCommand::register_extra_commands() {
    if (m_executor == 0) return false;

    // The node scan walks the whole data section - it is done once per command
    // and then remembered.
    if (m_extra_node_va != 0) {
        LoadedModuleReader reader;
        if (!reader.open_game()) return false;
        cheat::ConsoleList list;
        std::string error;
        if (!cheat::find_console_list(reader, m_executor, list, error)) return false;
        if (!cheat::register_command_node(reader, m_extra_node_va, list, error)) return false;
        return true;
    }

    LoadedModuleReader reader;
    if (!reader.open_game()) return false;

    cheat::ConsoleList list;
    std::string error;
    if (!cheat::find_console_list(reader, m_executor, list, error)) return false;

    bool all_ok = true;
    for (const char* name : kExtraCommands) {
        const cheat::ScanResult node = cheat::scan_command_node(reader, name);
        if (node.node_va == 0) {
            log(std::string("The console command '") + name + "' was not found (" +
                node.error + ").");
            all_ok = false;
            continue;
        }
        if (!cheat::register_command_node(reader, node.node_va, list, error)) {
            log(std::string("The console command '") + name + "' stays inactive (" +
                error + ").");
            all_ok = false;
            continue;
        }
        if (name == std::string("g_set_weather")) {
            m_weather_handler = node.handler;
        }
        m_extra_node_va = node.node_va;
        if (!m_extra_registered) {
            log(std::string("The console command '") + name +
                "' is registered in the console command table.");
        }
    }
    m_extra_registered = true;
    return all_ok;
}

bool ConsoleCommand::is_world_ready_for_env() {
    return is_world_environment_available_now();
}

bool ConsoleCommand::read_world_clock_and_weather(uint32_t& out_tod_min,
                                                  bool& out_transition_active) {
    LoadedModuleReader reader;
    if (!reader.open_game()) return false;
    if (m_weather_handler == 0) return false;
    return read_world_clock_and_weather_state(reader, m_weather_handler,
                                              out_tod_min, out_transition_active);
}

/// True when the weather controller of the running world exists.
///
/// The check reads the pointers out of the `g_set_weather` handler itself, so
/// it survives a game update that moves them. Uses `read_ptr_or_live` because
/// `world_state` is a heap pointer outside the PE image bounds!
bool ConsoleCommand::is_world_environment_available_now() {
    LoadedModuleReader reader;
    if (!reader.open_game()) return false;
    if (m_weather_handler == 0) return false;

    const WorldAccess access = read_world_access(reader, m_weather_handler);
    if (!access.valid) {
        log("The world access could not be read from the weather handler.");
        return false;
    }

    uint64_t world_state = 0;
    if (!read_ptr_or_live(reader, access.world_state_va, world_state) || world_state == 0) {
        return false;
    }

    uint64_t controller = 0;
    if (!read_ptr_or_live(reader, world_state + access.controller_offset, controller)) {
        return false;
    }

    static uint64_t s_last_debug = 0;
    const uint64_t now = GetTickCount64();
    if (s_last_debug == 0 || (now - s_last_debug) > 5000) {
        s_last_debug = now;
        log("Weather controller: world=" + std::to_string(world_state) +
            " controller=" + std::to_string(controller) +
            " (offset " + std::to_string(access.controller_offset) + ")");
    }
    return controller != 0;
}

} // namespace TruckRoad

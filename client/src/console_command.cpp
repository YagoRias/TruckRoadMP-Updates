#include "console_command.hpp"
#include "dynamic_scanner.hpp"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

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
const char* kExecCmdPattern =
    "48 89 4C 24 08 55 41 54 41 55 48 8D AC 24 00 F4 FF FF 48 81 EC 00 0D 00 00";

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
    if (!scan_and_bind()) {
        log("Console command dispatcher not found - server environment sync is unavailable.");
    }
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

    // Locate the dispatcher by its prologue. The signature is unique in the game image.
    uintptr_t exec = Scanner::FindPattern(game, kExecCmdPattern);
    if (!exec) {
        m_bind_error = "console command dispatcher pattern not found";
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

    if (m_executor == 0) {
        initialize();
        if (m_executor == 0) {
            log("Console command dispatcher unavailable - dropping queued command: " + command);
            m_processed_count.fetch_add(1);
            return;
        }
    }

    // This runs on the game's main/render thread, which is the only thread the game's
    // console engine may be called from. Exactly 1 command per frame is executed to
    // prevent flooding the engine.
    m_processed_count.fetch_add(1);
    execute(command);
}

bool ConsoleCommand::execute(const std::string& command) {
    if (m_executor == 0) {
        initialize();
    }
    if (m_executor == 0) return false;

    if (command.empty() || command.size() >= kMaxCommandLength) {
        log("Console command rejected (empty or too long): " + command);
        return false;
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

} // namespace TruckRoad

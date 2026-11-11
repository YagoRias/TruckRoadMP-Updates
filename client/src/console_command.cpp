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

// Signature of the game's console command executor.
//
//   executor(void** out, const char* command, uint32_t flag, void* context)
//
// The executor parses the command line, resolves the command name against the game's
// command table and finally invokes the command's virtual handler. The `context`
// argument is the address of a global console context inside the game image.
//
// The pattern is taken from the prologue of the executor, which is stable across game
// builds while the surrounding helpers change.
const char* kExecutorPattern =
    "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 30 48 8B D9 49 8B F1";

// The console context global is referenced by the caller of the executor with
//   4C 8D 0D <disp32>(%rip), %r9
// followed by the call to the executor. We look for that instruction sequence and
// recompute the global address from the displacement.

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

    // 1) Locate the console command executor.
    uintptr_t exec = Scanner::FindPattern(game, kExecutorPattern);
    if (!exec) {
        m_bind_error = "executor pattern not found";
        return false;
    }

    // 2) Locate the console context global. The caller of the executor loads the
    //    global's address into the 5th argument right before the call, so we look for
    //    that LEA and resolve the displacement ourselves.
    uintptr_t ctx = 0;
    {
        // The executor is referenced by a direct CALL from its single caller. Instead of
        // scanning the whole image again, we search the image for the LEA that precedes
        // a CALL to the executor.
        MODULEINFO info{};
        if (!GetModuleInformation(GetCurrentProcess(), game, &info, sizeof(info))) {
            m_bind_error = "module info unavailable";
            return false;
        }
        const uint8_t* base = reinterpret_cast<const uint8_t*>(info.lpBaseOfDll);
        const size_t size = info.SizeOfImage;
        m_game_base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
        m_game_end = m_game_base + size;

        // E8 <rel32> -> call executor
        for (size_t off = 0; off + 5 < size; ++off) {
            if (base[off] != 0xE8) continue;
            int32_t disp = *(int32_t*)(base + off + 1);
            uintptr_t target = reinterpret_cast<uintptr_t>(base + off) + 5 + disp;
            if (target != exec) continue;

            // Walk backwards a few bytes to find the LEA that loads the context global.
            // The sequence is: 4C 8D 0D <disp32>  44 89 C3  48 8B D6  E8 <rel32>
            // The LEA is 7 bytes long, so it has to end before the call opcode; the
            // closest LEA in front of the call is the one holding the context.
            for (size_t back = 7; back < 32; ++back) {
                size_t p = off - back;
                if (p + 7 > off || p + 7 > size) continue;
                if (base[p] != 0x4C || base[p + 1] != 0x8D || base[p + 2] != 0x0D) continue;
                int32_t ctx_disp = *(int32_t*)(base + p + 3);
                uintptr_t ctx_addr = reinterpret_cast<uintptr_t>(base + p + 7) + ctx_disp;
                ctx = ctx_addr;
                break;
            }
            if (ctx) break;
        }
    }

    if (!ctx) {
        m_bind_error = "console context global not found";
        return false;
    }

    m_executor = exec;
    m_context = ctx;
    m_bind_error.clear();
    log("Console command dispatcher bound (executor=" + ToHex(exec) +
        ", context=" + ToHex(ctx) + ").");
    return true;
}

bool ConsoleCommand::execute(const std::string& command) {
    if (m_executor == 0) {
        initialize();
    }
    if (m_executor == 0) return false;

    using ExecutorFn = void(__fastcall*)(void**, const char*, uint32_t, void*);
    ExecutorFn fn = reinterpret_cast<ExecutorFn>(m_executor);

    void* result = nullptr;
    try {
        fn(&result, command.c_str(), 0, reinterpret_cast<void*>(m_context));
    } catch (...) {
        log("Console command execution raised an exception: " + command);
        return false;
    }

    if (result) {
        // The command object is owned by the game; release it through its vtable.
        // The vtable slot is only a best guess, so it is validated against the game
        // image before it is called: a wrong slot would crash the game, which is far
        // worse than leaking one small object per command.
        using ReleaseFn = void(__fastcall*)(void*);
        void** vtable = *reinterpret_cast<void***>(result);
        uintptr_t slot = reinterpret_cast<uintptr_t>(vtable[1]);
        bool sane = m_game_end > m_game_base &&
                    reinterpret_cast<uintptr_t>(vtable) >= m_game_base &&
                    reinterpret_cast<uintptr_t>(vtable) < m_game_end &&
                    slot >= m_game_base && slot < m_game_end;
        if (sane) {
            try {
                ReleaseFn release = reinterpret_cast<ReleaseFn>(slot);
                release(result);
            } catch (...) {}
        } else {
            log("Console command object left unreleased (unexpected vtable).");
        }
    }
    return true;
}

} // namespace TruckRoad

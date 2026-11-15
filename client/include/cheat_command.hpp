#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

namespace TruckRoad {

/// Executes the developer's CHEAT commands inside the running game.
///
/// ETS2 / ATS contain the cheat command family in the binary
/// (`export_truck`, `export_trailer`, `load_truck`, `load_bus`, `teleport`,
/// `repair`, ...) but the family is NOT registered in the console command
/// table: `cheat export_truck` is answered with "unknown command".
///
/// The cheat node itself IS in the game's command data - its name pointer and
/// its handler sit in a 0x30 stride node table. The handler takes the command
/// holder in RCX and hands it to the sub command dispatcher, which parses the
/// rest of the line and runs the matching sub handler. So the family is
/// reachable without the console: the mod finds the node at runtime and calls
/// its handler directly.
///
/// The scan is verified against the real game binary by
/// `tools/test_cheat_bridge.cpp` (it has to find EXACTLY ONE node, and the
/// handler has to lie inside the code section).
///
/// THREAD SAFETY - IMPORTANT:
/// The command handlers touch the world and the file system directly, so the
/// commands are QUEUED from any thread and executed from the game's main
/// thread only (the DX11 Present hook does that).
class CheatCommand {
public:
    static CheatCommand& get() {
        static CheatCommand instance;
        return instance;
    }

    /// Locates the cheat handler. Safe to call repeatedly.
    void initialize();

    /// True when the cheat handler was found and commands can be executed.
    bool is_available() const { return m_handler != 0; }

    /// Queues a cheat command ("export_truck", "load_bus ..."). Thread safe.
    void enqueue(const std::string& command);

    /// Executes the queued commands. MUST be called from the game's main thread.
    void process_pending();

    /// Runs a cheat command immediately. MAIN THREAD ONLY.
    bool execute(const std::string& command);

    /// Why the handler could not be bound (empty when it is available).
    const std::string& bind_error() const { return m_bind_error; }

    /// Number of commands that were handed to the handler.
    size_t processed_count() const {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        return m_processed_count;
    }

private:
    CheatCommand() = default;
    ~CheatCommand() = default;

    bool scan_and_bind();
    /// Binds the handler at most every 5 seconds and reports a failure only
    /// once per minute (a failed scan would otherwise spam the log).
    bool try_init_throttled();
    void log(const std::string& msg) const;

    uintptr_t m_handler = 0;
    std::string m_bind_error;
    bool m_initialized = false;
    uint64_t m_last_scan_attempt_tick = 0;
    uint64_t m_last_fail_log_tick = 0;

    mutable std::mutex m_queue_mutex;
    std::deque<std::string> m_pending;
    size_t m_processed_count = 0;
};

} // namespace TruckRoad

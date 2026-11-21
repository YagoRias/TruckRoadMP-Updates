#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

namespace TruckRoad {

/// Executes console commands inside the running ETS2/ATS process.
///
/// The game exposes its developer console as a set of console COMMANDS (`g_set_time`,
/// `g_set_weather`, `exec`, `uset`, ...). Those commands are NOT configuration variables, so
/// they cannot be applied through `config.cfg` - the game only executes `uset` lines from
/// there. Applying the server-authoritative environment therefore requires calling the
/// game's own console command dispatcher from inside the process.
///
/// THREAD SAFETY - IMPORTANT:
/// The game's console engine is NOT thread safe. The command handlers touch the world and
/// render state directly, so calling the dispatcher from the network thread crashes the game
/// with an ACCESS_VIOLATION (0xC0000005). Commands are therefore QUEUED from any thread and
/// executed from the game's main/render thread only (the DX11 Present hook does that).
///
/// The dispatcher is located at runtime with a byte-pattern scan, so a game update that
/// moves the function does not break the mod: the scan simply fails and the feature
/// disables itself instead of crashing.
class ConsoleCommand {
public:
    static ConsoleCommand& get() {
        static ConsoleCommand instance;
        return instance;
    }

    /// Locates the game's console command dispatcher. Safe to call repeatedly.
    void initialize();

    /// True when the dispatcher was found and commands can be executed.
    bool is_available() const { return m_executor != 0; }

    /// The address of the game's dispatcher (0 when it is not bound yet).
    ///
    /// The cheat bridge needs it: the dispatcher is the only place where the
    /// console command list is loaded, so the list can be found there.
    uintptr_t executor_address() const { return m_executor; }

    /// Queues a console command for execution on the game's main thread.
    /// Thread safe - may be called from the network thread.
    void enqueue(const std::string& command);

    /// Executes the queued commands. MUST be called from the game's main/render thread,
    /// otherwise the game crashes.
    void process_pending();

    /// Runs a console command immediately. MAIN THREAD ONLY.
    bool execute(const std::string& command);

    /// True when the running game world's environment controller is loaded
    /// (safe to run `g_set_time` / `g_set_weather`). Safe to call from any thread.
    bool is_world_ready_for_env();

    /// Reads the engine's current time-of-day (0..1439 minutes) and active
    /// weather transition flag directly from the live weather controller.
    bool read_world_clock_and_weather(uint32_t& out_tod_min, bool& out_transition_active);

    /// Human readable reason why the dispatcher could not be bound (empty when available).
    const std::string& bind_error() const { return m_bind_error; }

    /// Number of commands that are waiting to be executed on the main thread.
    size_t pending_count() const {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        return m_pending.size();
    }

    /// Number of commands that were handed to the dispatcher.
    size_t processed_count() const { return m_processed_count.load(); }

private:
    ConsoleCommand() = default;
    ~ConsoleCommand() = default;

    bool scan_and_bind();
    /// Links the commands the mod needs into the console command list.
    ///
    /// `g_set_weather` exists in the game's command table but the retail build
    /// leaves it out of the list the dispatcher walks, so the command is
    /// answered with "unknown command". The mod links the node in and writes
    /// its name hash - the dispatcher compares the hash of the first word of
    /// the line with that field.
    bool register_extra_commands();
    /// True when the environment controller of the running world exists.
    ///
    /// `g_set_weather` and `g_set_time` write into that controller - in the
    /// main menu and in the garage it does not exist and the game would crash
    /// on the null pointer. The pointers are read out of the command handler
    /// itself.
    bool is_world_environment_available_now();
    /// Binds the dispatcher at most every 5 seconds and reports a failure only
    /// once per minute (otherwise a failed scan spams the log every frame).
    bool try_init_throttled();
    void log(const std::string& msg) const;

    uintptr_t m_executor = 0;   // game's console command dispatcher (ets2_exec_cmd)
    uintptr_t m_game_base = 0;  // base address of the game image (for pointer validation)
    uintptr_t m_game_end = 0;   // end address of the game image
    uintptr_t m_weather_handler = 0;  // the g_set_weather handler (0 when unknown)
    uint64_t m_extra_node_va = 0;     // the registered command node (0 when unknown)
    std::string m_bind_error;
    bool m_initialized = false;
    bool m_extra_registered = false;
    uint64_t m_last_scan_attempt_tick = 0;
    uint64_t m_last_fail_log_tick = 0;

    mutable std::mutex m_queue_mutex;
    std::deque<std::string> m_pending;
    std::atomic<size_t> m_processed_count{0};
};

} // namespace TruckRoad

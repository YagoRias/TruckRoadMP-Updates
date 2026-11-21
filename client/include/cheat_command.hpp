#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>

#include "cheat_bridge.hpp"
#include "console_registry.hpp"

namespace TruckRoad {

/// Executes the developer's CHEAT commands inside the running game.
///
/// ETS2 / ATS contain the cheat command family in the binary
/// (`export_truck`, `export_trailer`, `load_truck`, `load_bus`, `teleport`,
/// `repair`, ...) but the family is NOT registered in the console command
/// table of the retail game: `cheat export_truck` is answered with "unknown
/// command".
///
/// The cheat node itself IS in the game's command data - its name pointer and
/// its handler sit in a 0x30 stride node table. The mod registers that node
/// in the console command list (client/include/console_registry.hpp), so the
/// command runs through the game's OWN dispatcher: the game builds the command
/// holder itself and the cheat handler receives it in RCX (it moves it to RDX
/// for the sub command dispatcher). That is why no hand made holder is needed
/// any more - and why the family cannot crash the game.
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

    /// Why the most recent sub-command invocation failed or was refused by a safety guard.
    std::string last_sub_error() const {
        std::lock_guard<std::mutex> lock(m_sub_mutex);
        return m_sub_error;
    }

    /// Number of commands that were handed to the handler.
    size_t processed_count() const {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        return m_processed_count;
    }

private:
    CheatCommand() = default;
    ~CheatCommand() = default;

    bool scan_and_bind();
    /// Links the `cheat` node into the console command list of the game.
    ///
    /// The node is complete in the game's command table - it is only missing
    /// from the list the dispatcher walks. Linking it in makes the game build
    /// the command holder itself, so the family runs on the safe path.
    void register_in_console_table(cheat::ImageReader& reader, uint64_t node_va);
    /// Repeats the registration if the game rebuilt its command table.
    ///
    /// The game rebuilds the console command table while it loads its profile
    /// - the registration made at start up is lost then. The command is
    /// therefore registered again right before it runs.
    bool ensure_registered();
    /// Finds the handler of a cheat sub command ("export_truck", ...).
    ///
    /// The retail game answers the cheat family with "Unknown cheat" because
    /// its own sub command table is empty. The handlers themselves are normal
    /// code though - they are found in the registration code of the family
    /// and called directly (see client/include/cheat_invoke.hpp).
    bool resolve_sub_handler(const std::string& sub, uint64_t& handler);
    /// Binds the handler at most every 5 seconds and reports a failure only
    /// once per minute (a failed scan would otherwise spam the log).
    bool try_init_throttled();
    void log(const std::string& msg) const;

    uintptr_t m_handler = 0;
    uint64_t m_node_va = 0;
    /// The node the mod links into the console command table for a command
    /// with arguments (the dispatcher hashes the WHOLE command line).
    cheat::OwnedCommandNode m_owned_node;
    std::string m_owned_command;
    std::string m_bind_error;
    bool m_initialized = false;
    uint64_t m_last_scan_attempt_tick = 0;
    uint64_t m_last_fail_log_tick = 0;

    /// The cheat sub handlers that were found (name -> address).
    std::map<std::string, uint64_t> m_sub_handlers;
    /// Why the last sub command lookup failed.
    std::string m_sub_error;
    mutable std::mutex m_sub_mutex;

    mutable std::mutex m_queue_mutex;
    std::deque<std::string> m_pending;
    size_t m_processed_count = 0;
};

} // namespace TruckRoad

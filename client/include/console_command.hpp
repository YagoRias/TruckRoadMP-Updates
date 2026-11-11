#pragma once

#include <cstdint>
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

    /// Runs a console command (e.g. "g_set_weather 1 f"). Returns false when the
    /// dispatcher is unavailable or the command was rejected by the game.
    bool execute(const std::string& command);

    /// Human readable reason why the dispatcher could not be bound (empty when available).
    const std::string& bind_error() const { return m_bind_error; }

private:
    ConsoleCommand() = default;
    ~ConsoleCommand() = default;

    bool scan_and_bind();
    void log(const std::string& msg) const;

    uintptr_t m_executor = 0;   // game console command executor
    uintptr_t m_context = 0;    // global console context pointer used by the executor
    uintptr_t m_game_base = 0;  // base address of the game image (for pointer validation)
    uintptr_t m_game_end = 0;   // end address of the game image
    std::string m_bind_error;
};

} // namespace TruckRoad

#pragma once

#include <cstdint>

namespace TruckRoad {

/// One engine entry point with all known byte pattern variants (ETS2 / ATS).
struct EnginePatternInfo {
    const char* name;
    const char* patterns[4];
};

/// Returns the list of engine patterns used by the probe.
const EnginePatternInfo* engine_probe_pattern_list(int& out_count);

/// Engine level entry points of ETS2/ATS that the mod needs for real 3D
/// multiplayer vehicles.
///
/// The addresses are located with unique byte patterns at runtime, so a game
/// update that moves the functions disables the feature instead of crashing the
/// game. The probe never CALLS any of the functions - it only resolves and
/// reports them, which keeps the mod crash free while the remaining call
/// conventions are being verified.
struct EngineBindings {
    /// void mp_world_controller_t::on_player_moved(mp_object_t* const&, position_t* const&, bool)
    uintptr_t mp_world_on_player_moved = 0;
    /// bool mp_server_t::check_create_group(untrusted_buffer_t const&, uint32, int, int, mp_message_create_t::object_create_state_t)
    uintptr_t mp_server_check_create_group = 0;
    /// uint32 mp_client_t::get_next_object_id()
    uintptr_t mp_client_next_object_id = 0;
    /// bool mp_object_t::on_recreate_requested()
    uintptr_t mp_object_on_recreate_requested = 0;
    /// void remote_vehicle_base_u::finalize_vehicle()
    uintptr_t remote_vehicle_finalize = 0;
    /// void physics_soft_actor_bullet_t::_set_placement(placement_t const&)
    uintptr_t physics_set_placement = 0;

    bool any_found = false;
    int  found_count = 0;
    int  total_count = 0;
};

/// Resolves the engine entry points and writes a report into the client log.
class EngineProbe {
public:
    static EngineProbe& get() {
        static EngineProbe instance;
        return instance;
    }

    /// Scans the game image for the engine entry points (safe, idempotent).
    void scan();

    const EngineBindings& bindings() const { return m_bindings; }
    bool is_ready() const { return m_bindings.any_found; }

private:
    EngineProbe() = default;
    ~EngineProbe() = default;

    EngineBindings m_bindings;
    bool m_scanned = false;
};

} // namespace TruckRoad

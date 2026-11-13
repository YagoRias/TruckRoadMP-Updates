#pragma once

#include <cstdint>

namespace TruckRoad {

/// Engine level entry points of ETS2/ATS that the mod needs for real 3D
/// multiplayer vehicles.
///
/// The addresses are resolved at runtime through the engine's own (stable)
/// MSVC mangled name strings, so a game update that moves the functions does
/// not break the feature. The probe never CALLS any of the functions - it only
/// resolves and reports them, which keeps the mod crash free while the
/// remaining call conventions are being verified.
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

/// One engine entry point together with the mangled name that identifies it.
struct EngineTarget {
    const char* name;
    const char* mangled_name;
    uintptr_t EngineBindings::*target;
};

/// Returns the list of engine targets used by the probe.
const EngineTarget* engine_probe_target_list(int& out_count);

/// Resolves the engine entry points and writes a report into the client log.
class EngineProbe {
public:
    static EngineProbe& get() {
        static EngineProbe instance;
        return instance;
    }

    /// Resolves the engine entry points (safe, idempotent).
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

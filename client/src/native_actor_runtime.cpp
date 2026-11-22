#include "native_actor_runtime.hpp"

#include "telemetry.hpp"
#include "loaded_module.hpp"
#include "ncz_zones.hpp"
#include "protocol.hpp"
#include "vehicle_customization.hpp"
#include "vehicle_manager.hpp"
#include "world_access.hpp"

#include <windows.h>
#if !defined(_MSC_VER) && defined(_WIN32)
#include <setjmp.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace TruckRoad {

namespace {

struct PrismString {
    const char* cstr;
};

// Verified x64 __fastcall function pointer types (ETS2 1.62.3.3s & ATS 1.62.2.2s)
using FnLoadUnitTree      = void**(__fastcall*)(void** out_owner_ptr, const PrismString* path);
using FnUnitFactory       = void*(__fastcall*)(void* unit_system);
using FnUnitUninit        = void(__fastcall*)(void* unit);
using FnUnitDestroyFree   = void(__fastcall*)(void* unit);
using FnVehInit           = void(__fastcall*)(void* veh, void* data_unit, uint32_t flags);
using FnVehPump           = void(__fastcall*)(void* veh);
using FnVehSetPlacement   = void(__fastcall*)(void* veh, const native::Placement* placement);
using FnVehSetSimActive   = void(__fastcall*)(void* veh, bool active);
using FnVehSetCollLayer   = void(__fastcall*)(void* veh, uint32_t layer_id, bool apply_to_all);
using FnGpvCoupleTrailer  = void(__fastcall*)(void* gpv, bool couple, void* gta);
using FnAlignTruckTrailer = void(__fastcall*)(void* gpv, void* gta, const native::Placement* placement);
using FnGpvApplyLights    = void(__fastcall*)(void* gpv, float dt_sec);
using FnSceneAdd          = void(__fastcall*)(void* scene, void* unit, void* scene_node, const PrismString* name);
using FnSceneRemove       = void(__fastcall*)(void* scene, void** entry_ptr_inout);
using FnPhysSetCollLayer  = void(__fastcall*)(void* phys_actor, uint32_t layer_id);
using FnGetCabinData      = void*(__fastcall*)(void* cabin_holder);
using FnFindAccByType     = void*(__fastcall*)(const void* type_desc, void* acc_list);
using FnLoadAnimPma       = void*(__fastcall*)(const char* const* p_anim_path);
using FnModelInstAddAnim  = int32_t(__fastcall*)(void* wiper_inst, void* pma, uint8_t flag0, uint32_t mask0x10, uint32_t zero);
using FnGpvSetExtAnimPhase = void(__fastcall*)(void* unused_rcx, void** p_wiper_inst, uint32_t anim_idx, float phase_0_1);

void LogNative(const std::string& msg) {
    OutputDebugStringA(("[NativeActorRuntime] " + msg + "\n").c_str());
    const char* app_data = std::getenv("APPDATA");
    if (!app_data) return;
    const std::string path = std::string(app_data) + "\\truckroad-launcher\\client.log";
    try {
        std::ofstream ofs(path, std::ios::app);
        if (ofs.is_open()) {
            ofs << "[NativeActorRuntime] " << msg << std::endl;
        }
    } catch (...) {}
}

std::string NativeToggleConfigPath() {
    const char* app_data = std::getenv("APPDATA");
    if (!app_data || !*app_data) return std::string();
    return std::string(app_data) + "\\truckroad-launcher\\native_spawn.cfg";
}

bool IsExecutableAddress(uint64_t addr) {
    if (addr < 0x10000ULL) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(addr)),
                     &mbi, sizeof(mbi)) != sizeof(mbi)) {
        return false;
    }
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    const DWORD prot = mbi.Protect & 0xFFu;
    return prot == PAGE_EXECUTE || prot == PAGE_EXECUTE_READ ||
           prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
}

bool IsWritableAddress(uint64_t addr, size_t len) {
    if (addr < 0x10000ULL) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(addr)),
                     &mbi, sizeof(mbi)) != sizeof(mbi)) {
        return false;
    }
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    const DWORD prot = mbi.Protect & 0xFFu;
    const bool writable = prot == PAGE_READWRITE || prot == PAGE_WRITECOPY ||
                          prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
    if (!writable) return false;
    const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t req = static_cast<uintptr_t>(addr);
    return req >= base && (req + len) <= (base + mbi.RegionSize);
}

bool ReadVtableSlot(void* obj, size_t slot_index, uint64_t& out_fn) {
    out_fn = 0;
    if (!obj) return false;
    uint64_t vtbl = 0;
    if (!safe_read_live_memory(reinterpret_cast<uint64_t>(obj), vtbl) || vtbl < 0x10000ULL) {
        return false;
    }
    uint64_t fn = 0;
    if (!safe_read_live_memory(vtbl + slot_index * sizeof(uint64_t), fn)) {
        return false;
    }
    if (!IsExecutableAddress(fn)) return false;
    out_fn = fn;
    return true;
}

/// Validates that a Prism3D `unit_t` (`game_physics_vehicle` / `game_trailer_actor`
/// / `vehicle_u` / `trailer_u`) is readable, has an executable vtable slot 0, and
/// still carries its `kRefAliveBit` (`[unit + 0x08] & 0x80000000`, verified at
/// `0x140642104` and `0x140873C3A`) or non-zero refcount.
bool IsUnitAlive(void* unit) {
    if (!unit) return false;
    const uint64_t addr = reinterpret_cast<uint64_t>(unit);
    if (addr < 0x10000ULL) return false;
    uint64_t vtbl = 0;
    if (!safe_read_live_memory(addr, vtbl) || vtbl < 0x10000ULL) return false;
    uint64_t fn0 = 0;
    if (!safe_read_live_memory(vtbl, fn0) || !IsExecutableAddress(fn0)) return false;
    uint32_t ref_word = 0;
    if (!safe_read_live_memory(addr + native::offsets::kUnitRefCount, ref_word)) return false;
    if ((ref_word & native::offsets::kRefAliveBit) == 0 &&
        (ref_word & native::offsets::kRefCountMask) == 0) {
        return false;
    }
    return true;
}

/// Validates that a `game_physics_vehicle` or `game_trailer_actor` has completed
/// async loading (`[veh + 0xC68] >= 6`), is alive, and owns a valid chassis rigid
/// body (`[veh + 0x30]`, which `gpv::set_placement` / `physics_vehicle::set_placement`
/// unconditionally dereference at `0x1408576DC` and `0x140642050`).
bool IsVehicleReadyForPlacement(void* veh) {
    if (!IsUnitAlive(veh)) return false;
    const uint64_t addr = reinterpret_cast<uint64_t>(veh);
    int32_t load_state = 0;
    if (!safe_read_live_memory(addr + native::offsets::kVehLoadState, load_state) ||
        load_state < native::offsets::kVehLoadStateReady) {
        return false;
    }
    uint64_t chassis_body = 0;
    if (!safe_read_live_memory(addr + native::offsets::kVehChassisBody, chassis_body) ||
        chassis_body < 0x10000ULL) {
        return false;
    }
    uint64_t body_vtbl = 0;
    uint64_t body_fn0 = 0;
    if (!safe_read_live_memory(chassis_body, body_vtbl) || body_vtbl < 0x10000ULL ||
        !safe_read_live_memory(body_vtbl, body_fn0) || !IsExecutableAddress(body_fn0)) {
        return false;
    }
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
//  Cross-Compiler SEH Guard for Native Engine Calls (MSVC & MinGW-w64 x64)
//
//  Every native call into `eurotrucks2.exe` / `amtrucks.exe` runs inside
//  `SafeNativeCall()` so an unexpected access violation, corrupt `.sii` assert
//  (`int3`), or world-teardown race NEVER crashes the game process.
// ─────────────────────────────────────────────────────────────────────────────

void LogNativeFaultRateLimited(const char* op, DWORD code, uintptr_t addr) {
    static std::atomic<uint64_t> s_last_log_ms{0};
    const uint64_t now_ms = GetTickCount64();
    const uint64_t prev = s_last_log_ms.load(std::memory_order_relaxed);
    if (prev == 0 || (now_ms - prev) >= 1000ULL) {
        s_last_log_ms.store(now_ms, std::memory_order_relaxed);
        char buf[256];
        snprintf(buf, sizeof(buf),
                 "SEH caught native exception in '%s' (code=0x%08lX, addr=0x%llX) — recovered safely.",
                 op ? op : "unknown",
                 static_cast<unsigned long>(code),
                 static_cast<unsigned long long>(addr));
        LogNative(buf);
    }
}

#if defined(_MSC_VER)

void InstallNativeSehGuard() {}
void RemoveNativeSehGuard() {}

bool SafeNativeCallRaw(const char* op, void (*thunk)(void*), void* ctx) {
    DWORD caught_code = 0;
    uintptr_t caught_addr = 0;
    __try {
        thunk(ctx);
        return true;
    } __except (caught_code = GetExceptionCode(),
                caught_addr = reinterpret_cast<uintptr_t>(
                    (GetExceptionInformation() && GetExceptionInformation()->ExceptionRecord)
                        ? GetExceptionInformation()->ExceptionRecord->ExceptionAddress
                        : nullptr),
                EXCEPTION_EXECUTE_HANDLER) {
        LogNativeFaultRateLimited(op, caught_code, caught_addr);
        return false;
    }
}

#elif defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))

struct alignas(16) MinGwSehState {
    jmp_buf env{};
    bool active = false;
    DWORD last_code = 0;
    uintptr_t last_addr = 0;
};

thread_local MinGwSehState t_native_seh;
std::atomic<PVOID> g_native_veh_handle{nullptr};

LONG WINAPI NativeActorVehHandler(EXCEPTION_POINTERS* info) {
    if (!t_native_seh.active || !info || !info->ExceptionRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    // Catch only hardware faults & engine `int3` asserts; never swallow C++ EH (`0xE06D7363`).
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_IN_PAGE_ERROR:
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_PRIV_INSTRUCTION:
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_STACK_OVERFLOW:
        case EXCEPTION_BREAKPOINT:
        case EXCEPTION_DATATYPE_MISALIGNMENT:
            break;
        default:
            return EXCEPTION_CONTINUE_SEARCH;
    }

    t_native_seh.active = false;
    t_native_seh.last_code = code;
    t_native_seh.last_addr =
        reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress);

    auto* jb = reinterpret_cast<_JUMP_BUFFER*>(&t_native_seh.env);
    jb->Frame = 0;
    longjmp(t_native_seh.env, 1);
    return EXCEPTION_CONTINUE_SEARCH;
}

void InstallNativeSehGuard() {
    if (g_native_veh_handle.load(std::memory_order_acquire) != nullptr) return;
    PVOID h = AddVectoredExceptionHandler(1, NativeActorVehHandler);
    PVOID expected = nullptr;
    if (!g_native_veh_handle.compare_exchange_strong(expected, h, std::memory_order_acq_rel)) {
        if (h) RemoveVectoredExceptionHandler(h);
    }
}

void RemoveNativeSehGuard() {
    PVOID h = g_native_veh_handle.exchange(nullptr, std::memory_order_acq_rel);
    if (h) {
        RemoveVectoredExceptionHandler(h);
    }
}

__attribute__((noinline))
bool SafeNativeCallRaw(const char* op, void (*thunk)(void*), void* ctx) {
    InstallNativeSehGuard();
    // Support nested guarded calls cleanly by saving outer state.
    if (t_native_seh.active) {
        thunk(ctx);
        return true;
    }
    t_native_seh.last_code = 0;
    t_native_seh.last_addr = 0;
    if (_setjmp(t_native_seh.env, nullptr) == 0) {
        t_native_seh.active = true;
        thunk(ctx);
        t_native_seh.active = false;
        return true;
    }
    t_native_seh.active = false;
    LogNativeFaultRateLimited(op, t_native_seh.last_code, t_native_seh.last_addr);
    return false;
}

#else

void InstallNativeSehGuard() {}
void RemoveNativeSehGuard() {}

bool SafeNativeCallRaw(const char* op, void (*thunk)(void*), void* ctx) {
    (void)op;
    thunk(ctx);
    return true;
}

#endif

template <typename Fn>
bool SafeNativeCall(const char* op, Fn&& fn) {
    auto thunk = [](void* p) { (*static_cast<Fn*>(p))(); };
    return SafeNativeCallRaw(op, thunk, &fn);
}

bool BlinkerPhaseOn() {
    static const auto start = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
    return ((ms / 360) % 2) == 0;
}

} // namespace

bool NativeActorRuntime::read_initial_enabled_setting() const {
    // Priority 1: Explicit environment variable `TRMP_NATIVE_SPAWN=1|0`
    char env_buf[32] = {0};
    if (GetEnvironmentVariableA("TRMP_NATIVE_SPAWN", env_buf, sizeof(env_buf)) > 0) {
        if (env_buf[0] == '1' || env_buf[0] == 't' || env_buf[0] == 'T' ||
            _stricmp(env_buf, "on") == 0 || _stricmp(env_buf, "yes") == 0) {
            return true;
        }
        if (env_buf[0] == '0' || env_buf[0] == 'f' || env_buf[0] == 'F' ||
            _stricmp(env_buf, "off") == 0 || _stricmp(env_buf, "no") == 0) {
            return false;
        }
    }

    // Priority 2: User toggle file `%APPDATA%\truckroad-launcher\native_spawn.cfg`
    const std::string cfg = NativeToggleConfigPath();
    if (!cfg.empty()) {
        std::ifstream ifs(cfg);
        if (ifs.is_open()) {
            std::string val;
            ifs >> val;
            if (val == "1" || _stricmp(val.c_str(), "on") == 0 || _stricmp(val.c_str(), "true") == 0) {
                return true;
            }
            if (val == "0" || _stricmp(val.c_str(), "off") == 0 || _stricmp(val.c_str(), "false") == 0) {
                return false;
            }
        }
    }

    return kDefaultNativeSpawnEnabled;
}

bool NativeActorRuntime::initialize() {
    if (m_initialized) return m_bindings.valid;
    m_initialized = true;
    m_enabled.store(read_initial_enabled_setting(), std::memory_order_relaxed);
    m_ai_toggle_cfg = native_ai::NativeAiToggleConfig();
    m_ai_enabled.store(m_ai_toggle_cfg.load(/*allow_env=*/true), std::memory_order_relaxed);

    // Optional pool size override `TRMP_NATIVE_AI_MAX=1..20` (default 16)
    char ai_max_buf[32] = {0};
    size_t ai_cap = native_ai::kDefaultMaxNativeAiActors;
    if (GetEnvironmentVariableA("TRMP_NATIVE_AI_MAX", ai_max_buf, sizeof(ai_max_buf)) > 0) {
        const long parsed = std::strtol(ai_max_buf, nullptr, 10);
        if (parsed > 0) {
            ai_cap = native_ai::NativeAiPoolManager::clamp_pool_cap(static_cast<size_t>(parsed));
        }
    }
    m_ai_pool.set_max_actors(ai_cap);
    m_ai_max_actors.store(ai_cap, std::memory_order_relaxed);
    InstallNativeSehGuard();

    LoadedModuleReader reader;
    if (!reader.open_game()) {
        m_bindings.valid = false;
        m_bindings.error = "game executable module not loaded";
        LogNative("Skipped native probe: game module not found.");
        return false;
    }

    m_bindings = native::probe_native_actor_bindings(reader);
    if (m_bindings.valid) {
        char buf[320];
        snprintf(buf, sizeof(buf),
                 "Native 3D vehicle bindings resolved %d/%d (world=0x%llX, gpv=0x%llX, "
                 "set_pl=0x%llX, scene_add=0x%llX, toggle=%s).",
                 m_bindings.resolved_count, m_bindings.total_count,
                 static_cast<unsigned long long>(m_bindings.g_world_va),
                 static_cast<unsigned long long>(m_bindings.gpv_factory_va),
                 static_cast<unsigned long long>(m_bindings.gpv_set_placement_va),
                 static_cast<unsigned long long>(m_bindings.scene_add_va),
                 is_enabled() ? "ON" : "OFF");
        LogNative(buf);
    } else {
        LogNative("Native 3D bindings incomplete (" +
                  std::to_string(m_bindings.resolved_count) + "/" +
                  std::to_string(m_bindings.total_count) + "): " + m_bindings.error +
                  " — native spawning stays disabled.");
    }
    return m_bindings.valid;
}

void NativeActorRuntime::shutdown() {
    m_world_ready.store(false, std::memory_order_relaxed);
    teardown_all_entries();
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        m_pending_truck_defs.clear();
        m_pending_trailer_defs.clear();
        m_pending_despawns.clear();
        m_active_native_ids.clear();
        m_active_native_ai_ids.clear();
    }
    {
        std::lock_guard<std::mutex> ai_lock(m_ai_mutex);
        m_ai_tracks.clear();
    }
    m_ai_pool.clear();
    m_ai_templates_staged = false;
    m_ai_ats_fallback_vfs.clear();
    m_bound_world = nullptr;
    m_bound_scene = nullptr;
    m_bound_phys_scene = nullptr;
    RemoveNativeSehGuard();
    m_initialized = false;
}

void NativeActorRuntime::set_enabled(bool enabled, bool persist) {
    const bool prev = m_enabled.exchange(enabled, std::memory_order_relaxed);
    if (prev && !enabled) {
        m_teardown_all_requested.store(true, std::memory_order_relaxed);
    }
    if (persist) {
        const std::string cfg = NativeToggleConfigPath();
        if (!cfg.empty()) {
            try {
                std::filesystem::create_directories(std::filesystem::path(cfg).parent_path());
                std::ofstream ofs(cfg, std::ios::trunc);
                if (ofs.is_open()) {
                    ofs << (enabled ? "1\n" : "0\n");
                }
            } catch (...) {}
        }
    }
    LogNative(std::string("Native 3D vehicle spawn switched ") + (enabled ? "ON" : "OFF") +
              " (bindings=" + std::to_string(m_bindings.resolved_count) + "/" +
              std::to_string(m_bindings.total_count) + ").");
}

std::string NativeActorRuntime::get_status_summary() const {
    char buf[320];
    snprintf(buf, sizeof(buf),
             "Native3D=%s | Bindings=%d/%d (%s) | ActiveActors=%zu | NativeAI=%s (%zu/%zu)",
             is_enabled() ? "ON" : "OFF",
             m_bindings.resolved_count, m_bindings.total_count,
             m_bindings.valid ? "READY" : "UNAVAILABLE",
             active_native_count(),
             is_ai_enabled() ? "ON" : "OFF",
             active_native_ai_count(),
             max_native_ai_actors());
    return std::string(buf);
}

void NativeActorRuntime::set_ai_enabled(bool enabled, bool persist) {
    const bool prev = m_ai_enabled.exchange(enabled, std::memory_order_relaxed);
    if (prev && !enabled) {
        m_teardown_ai_requested.store(true, std::memory_order_relaxed);
    }
    m_ai_toggle_cfg.set_enabled(enabled, persist);
    LogNative(std::string("Native 3D AI traffic switched ") + (enabled ? "ON" : "OFF") +
              " (cap=" + std::to_string(max_native_ai_actors()) + ").");
}

std::string NativeActorRuntime::get_ai_status_summary() const {
    char buf[256];
    snprintf(buf, sizeof(buf),
             "Native3D AI=%s | ActiveAI=%zu/%zu | Native3D=%s | Bindings=%d/%d (%s)",
             is_ai_enabled() ? "ON" : "OFF",
             active_native_ai_count(),
             max_native_ai_actors(),
             is_enabled() ? "ON" : "OFF",
             m_bindings.resolved_count, m_bindings.total_count,
             m_bindings.valid ? "READY" : "UNAVAILABLE");
    return std::string(buf);
}

void NativeActorRuntime::on_ai_traffic_batch(const AiTrafficSyncPacket& pkt) {
    const uint8_t n = (std::min)(pkt.count, static_cast<uint8_t>(MAX_AI_TRAFFIC_PER_PACKET));
    const auto now = std::chrono::steady_clock::now();

    std::lock_guard<std::mutex> ai_lock(m_ai_mutex);
    for (uint8_t i = 0; i < n; ++i) {
        const AiTrafficVehicleEntry& e = pkt.vehicles[i];
        if (e.ai_id == 0) continue;
        AiTrackRecord& rec = m_ai_tracks[e.ai_id];
        rec.vehicle_type = e.vehicle_type;
        rec.last_seen = now;
        rec.track.push_ai_update(e.pos_x, e.pos_y, e.pos_z,
                                 e.heading, e.speed_kph, e.flags, now);
    }
}

size_t NativeActorRuntime::active_native_ai_count() const {
    std::lock_guard<std::mutex> lock(m_queue_mutex);
    return m_active_native_ai_ids.size();
}

void NativeActorRuntime::on_staged_definition(uint32_t player_id, bool is_trailer,
                                              const std::string& vfs_path) {
    if (player_id == 0 || vfs_path.empty()) return;
    std::lock_guard<std::mutex> lock(m_queue_mutex);
    if (is_trailer) {
        m_pending_trailer_defs[player_id] = vfs_path;
    } else {
        m_pending_truck_defs[player_id] = vfs_path;
    }
}

void NativeActorRuntime::queue_despawn(uint32_t player_id) {
    if (player_id == 0) return;
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        m_pending_despawns.push_back(player_id);
        m_pending_truck_defs.erase(player_id);
        m_pending_trailer_defs.erase(player_id);
    }
    {
        std::lock_guard<std::mutex> ai_lock(m_ai_mutex);
        m_ai_tracks.erase(player_id);
    }
}

bool NativeActorRuntime::is_player_active_native(uint32_t player_id) const {
    if (!is_enabled() || !m_bindings.valid) return false;
    std::lock_guard<std::mutex> lock(m_queue_mutex);
    return m_active_native_ids.count(player_id) > 0 ||
           m_active_native_ai_ids.count(player_id) > 0;
}

size_t NativeActorRuntime::active_native_count() const {
    std::lock_guard<std::mutex> lock(m_queue_mutex);
    return m_active_native_ids.size();
}

void NativeActorRuntime::refresh_active_id_cache() {
    std::unordered_set<uint32_t> active;
    for (const auto& kv : m_entries) {
        if (kv.second.truck_phase == LoadPhase::Active && kv.second.truck_in_scene && kv.second.gpv) {
            active.insert(kv.first);
        }
    }
    std::unordered_set<uint32_t> active_ai;
    for (const auto& kv : m_ai_entries) {
        if (kv.second.truck_phase == LoadPhase::Active && kv.second.truck_in_scene && kv.second.gpv) {
            active_ai.insert(kv.first);
        }
    }
    std::lock_guard<std::mutex> lock(m_queue_mutex);
    m_active_native_ids.swap(active);
    m_active_native_ai_ids.swap(active_ai);
}

void* NativeActorRuntime::read_live_world() const {
    if (!m_bindings.valid || m_bindings.g_world_va == 0) return nullptr;
    uint64_t world = 0;
    if (!safe_read_live_memory(m_bindings.g_world_va, world) || world < 0x10000ULL) {
        return nullptr;
    }
    // Verify world object itself is readable committed memory.
    uint64_t probe = 0;
    if (!safe_read_live_memory(world, probe)) return nullptr;
    return reinterpret_cast<void*>(static_cast<uintptr_t>(world));
}

void* NativeActorRuntime::read_live_phys_scene(void* world) const {
    if (!world) return nullptr;
    uint64_t phys_scene = 0;
    if (!safe_read_live_memory(
            reinterpret_cast<uint64_t>(world) + native::offsets::kWorldPhysicsScene, phys_scene) ||
        phys_scene < 0x10000ULL) {
        return nullptr;
    }
    uint64_t vtbl = 0;
    if (!safe_read_live_memory(phys_scene, vtbl) || vtbl < 0x10000ULL) {
        return nullptr;
    }
    return reinterpret_cast<void*>(static_cast<uintptr_t>(phys_scene));
}

void* NativeActorRuntime::read_live_scene(void* world) const {
    if (!world) return nullptr;
    uint64_t holder = 0;
    if (!safe_read_live_memory(reinterpret_cast<uint64_t>(world) + native::offsets::kWorldSceneHolder, holder) ||
        holder < 0x10000ULL) {
        return nullptr;
    }
    uint64_t scene = 0;
    if (!safe_read_live_memory(holder + native::offsets::kSceneHolderScene, scene) ||
        scene < 0x10000ULL) {
        return nullptr;
    }
    uint64_t head_probe = 0;
    if (!safe_read_live_memory(scene + native::offsets::kSceneListHead, head_probe)) {
        return nullptr;
    }
    return reinterpret_cast<void*>(static_cast<uintptr_t>(scene));
}

void* NativeActorRuntime::read_default_unit_system() const {
    if (!m_bindings.valid) return nullptr;
    uint32_t idx = 4;
    if (!safe_read_live_memory(m_bindings.g_default_unit_sys_idx_va, idx) || idx >= 4) {
        return nullptr;
    }
    uint64_t us = 0;
    if (!safe_read_live_memory(m_bindings.g_unit_sys_table_va + static_cast<uint64_t>(idx) * 8ULL, us) ||
        us < 0x10000ULL) {
        return nullptr;
    }
    uint64_t probe = 0;
    if (!safe_read_live_memory(us, probe)) return nullptr;
    return reinterpret_cast<void*>(static_cast<uintptr_t>(us));
}

void NativeActorRuntime::detach_from_scene(void* scene, void* unit) const {
    if (!scene || !unit || !IsExecutableAddress(m_bindings.scene_remove_va)) return;

    const uint64_t scene_addr = reinterpret_cast<uint64_t>(scene);
    const uint64_t sentinel = scene_addr + native::offsets::kSceneListSentinel;
    uint64_t curr = 0;
    if (!safe_read_live_memory(scene_addr + native::offsets::kSceneListHead, curr)) return;

    // Guarded intrusive doubly-linked list traversal (hard cap prevents infinite loop)
    for (int guard = 0; guard < 8192 && curr >= 0x10000ULL && curr != sentinel; ++guard) {
        uint64_t next = 0;
        uint64_t entry_unit = 0;
        if (!safe_read_live_memory(curr, next)) break;
        if (!safe_read_live_memory(curr + native::offsets::kSceneEntryUnit, entry_unit)) break;
        if (entry_unit == reinterpret_cast<uint64_t>(unit)) {
            void* entry_ptr = reinterpret_cast<void*>(static_cast<uintptr_t>(curr));
            auto fn_remove = reinterpret_cast<FnSceneRemove>(static_cast<uintptr_t>(m_bindings.scene_remove_va));
            SafeNativeCall("scene_remove", [&]() {
                fn_remove(scene, &entry_ptr);
            });
            return;
        }
        curr = next;
    }
}

void NativeActorRuntime::destroy_unit(void* unit) const {
    if (!unit || !IsUnitAlive(unit)) return;
    uint64_t uninit_fn = 0;
    if (ReadVtableSlot(unit, native::offsets::kVtUninit, uninit_fn)) {
        SafeNativeCall("unit::uninit", [&]() {
            reinterpret_cast<FnUnitUninit>(static_cast<uintptr_t>(uninit_fn))(unit);
        });
    }

    const uint64_t ref_addr = reinterpret_cast<uint64_t>(unit) + native::offsets::kUnitRefCount;
    if (!IsWritableAddress(ref_addr, sizeof(LONG))) return;

    LONG prev = InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(static_cast<uintptr_t>(ref_addr)), -1);
    if (((static_cast<uint32_t>(prev - 1)) & native::offsets::kRefCountMask) == 0) {
        if (IsExecutableAddress(m_bindings.unit_destroy_free_va)) {
            SafeNativeCall("unit_destroy_free", [&]() {
                reinterpret_cast<FnUnitDestroyFree>(
                    static_cast<uintptr_t>(m_bindings.unit_destroy_free_va))(unit);
            });
        }
    }
}

void NativeActorRuntime::teardown_trailer(NativeVehicleEntry& entry, void* scene) {
    if (entry.trailer_coupled && entry.gpv && IsUnitAlive(entry.gpv) &&
        IsExecutableAddress(m_bindings.gpv_couple_trailer_va)) {
        SafeNativeCall("gpv::uncouple_trailer", [&]() {
            reinterpret_cast<FnGpvCoupleTrailer>(
                static_cast<uintptr_t>(m_bindings.gpv_couple_trailer_va))(entry.gpv, false, nullptr);
        });
        entry.trailer_coupled = false;
    }

    if (scene) {
        for (void* node : entry.trailer_scene_nodes) {
            detach_from_scene(scene, node);
        }
    }
    entry.trailer_scene_nodes.clear();

    // Destroy head `game_trailer_actor` (its `uninit()` unlinks & cleans children;
    // releasing our ref on head frees the unit cleanly).
    if (entry.gta_head) {
        destroy_unit(entry.gta_head);
        entry.gta_head = nullptr;
    }
    if (entry.trailer_u) {
        destroy_unit(entry.trailer_u);
        entry.trailer_u = nullptr;
    }
    entry.trailer_phase = LoadPhase::None;
}

void NativeActorRuntime::teardown_entry(NativeVehicleEntry& entry, void* scene) {
    teardown_trailer(entry, scene);

    if (entry.truck_in_scene && entry.gpv && scene) {
        detach_from_scene(scene, entry.gpv);
        entry.truck_in_scene = false;
    }
    if (entry.gpv) {
        destroy_unit(entry.gpv);
        entry.gpv = nullptr;
    }
    if (entry.vehicle_u) {
        destroy_unit(entry.vehicle_u);
        entry.vehicle_u = nullptr;
    }
    entry.truck_phase = LoadPhase::None;
    entry.wiper_anim_idx = -1;
    entry.wiper_anim_attempted = false;
    entry.wiper_cycle_t = 0.0f;
    entry.last_wiper_phase = -1.0f;
}

void NativeActorRuntime::drop_stale_entries_after_world_change() {
    const size_t dropped = m_entries.size() + m_ai_entries.size();
    if (dropped > 0) {
        LogNative("World/scene identity changed — dropping " + std::to_string(dropped) +
                  " stale native actor handle(s) (" + std::to_string(m_entries.size()) +
                  " players, " + std::to_string(m_ai_entries.size()) +
                  " AI) without touching old world memory.");
        m_entries.clear();
        m_ai_entries.clear();
    }
    m_ai_pool.clear();
    m_bound_world = nullptr;
    m_bound_scene = nullptr;
    m_bound_phys_scene = nullptr;
    m_overlapping_vehicle_count.store(0, std::memory_order_relaxed);
    refresh_active_id_cache();
}

void NativeActorRuntime::teardown_all_ai_entries(void* scene) {
    if (!m_ai_entries.empty()) {
        for (auto& kv : m_ai_entries) {
            teardown_entry(kv.second, scene);
        }
        m_ai_entries.clear();
    }
    m_ai_pool.clear();
    refresh_active_id_cache();
}

void NativeActorRuntime::teardown_all_entries() {
    void* world = read_live_world();
    void* phys_scene = read_live_phys_scene(world);
    void* scene = read_live_scene(world);

    // Only invoke engine teardown (`scene_remove` / `uninit` / `unit_destroy_free`)
    // if the EXACT same world, scene, and physics scene are still live. If the
    // engine already unloaded or replaced the world (quick travel, F7, ferry,
    // main menu), touching old pointers would be a use-after-free.
    const bool same_live_world =
        (world != nullptr && scene != nullptr && phys_scene != nullptr &&
         world == m_bound_world && scene == m_bound_scene && phys_scene == m_bound_phys_scene);

    if (same_live_world) {
        for (auto& kv : m_entries) {
            teardown_entry(kv.second, scene);
        }
        m_entries.clear();
        for (auto& kv : m_ai_entries) {
            teardown_entry(kv.second, scene);
        }
        m_ai_entries.clear();
        m_ai_pool.clear();
        m_overlapping_vehicle_count.store(0, std::memory_order_relaxed);
        refresh_active_id_cache();
    } else {
        drop_stale_entries_after_world_change();
    }
}

bool NativeActorRuntime::begin_truck_spawn(NativeVehicleEntry& entry, void* unit_sys) {
    if (entry.truck_vfs_path.empty() || !unit_sys) return false;
    if (!IsExecutableAddress(m_bindings.load_unit_tree_vehicle_va) ||
        !IsExecutableAddress(m_bindings.gpv_factory_va)) {
        return false;
    }

    void* loaded_veh = nullptr;
    void** ret = nullptr;
    PrismString path_str{ entry.truck_vfs_path.c_str() };
    auto fn_load = reinterpret_cast<FnLoadUnitTree>(
        static_cast<uintptr_t>(m_bindings.load_unit_tree_vehicle_va));
    if (!SafeNativeCall("load_unit_tree<vehicle_u>", [&]() {
            ret = fn_load(&loaded_veh, &path_str);
        }) || !ret || !loaded_veh || !IsUnitAlive(loaded_veh)) {
        LogNative("load_unit_tree<vehicle_u> failed or returned null for '" + entry.truck_vfs_path + "'.");
        entry.truck_phase = LoadPhase::Failed;
        return false;
    }

    // Clear owner bits (`0x60000000`) exactly as ETS2 `0x1405C1144` does when transferring ownership.
    const uint64_t veh_ref_addr = reinterpret_cast<uint64_t>(loaded_veh) + native::offsets::kUnitRefCount;
    if (IsWritableAddress(veh_ref_addr, sizeof(LONG))) {
        InterlockedXor(reinterpret_cast<volatile LONG*>(static_cast<uintptr_t>(veh_ref_addr)),
                       static_cast<LONG>(native::offsets::kRefOwnerToggleMask));
    }

    void* gpv = nullptr;
    auto fn_factory = reinterpret_cast<FnUnitFactory>(
        static_cast<uintptr_t>(m_bindings.gpv_factory_va));
    if (!SafeNativeCall("gpv::factory", [&]() {
            gpv = fn_factory(unit_sys);
        }) || !gpv || !IsUnitAlive(gpv)) {
        destroy_unit(loaded_veh);
        entry.truck_phase = LoadPhase::Failed;
        return false;
    }

    const uint64_t gpv_ref_addr = reinterpret_cast<uint64_t>(gpv) + native::offsets::kUnitRefCount;
    if (IsWritableAddress(gpv_ref_addr, sizeof(LONG))) {
        InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(static_cast<uintptr_t>(gpv_ref_addr)),
                               static_cast<LONG>(native::offsets::kRefOwnerAddValue));
    }

    uint64_t init_fn = 0;
    if (!ReadVtableSlot(gpv, native::offsets::kVtInit, init_fn)) {
        destroy_unit(gpv);
        destroy_unit(loaded_veh);
        entry.truck_phase = LoadPhase::Failed;
        return false;
    }

    // Flags 0x801 matches `replay_preview_game_actor` (standalone vehicle without player takeover).
    if (!SafeNativeCall("gpv::init", [&]() {
            reinterpret_cast<FnVehInit>(static_cast<uintptr_t>(init_fn))(gpv, loaded_veh, 0x801u);
        })) {
        destroy_unit(gpv);
        destroy_unit(loaded_veh);
        entry.truck_phase = LoadPhase::Failed;
        return false;
    }

    entry.vehicle_u = loaded_veh;
    entry.gpv = gpv;
    entry.truck_phase = LoadPhase::Loading;
    entry.load_start_tp = std::chrono::steady_clock::now();
    entry.spawn_tp = entry.load_start_tp;
    entry.is_ghost = true;
    entry.has_applied_initial_layer = false;
    entry.wiper_anim_idx = -1;
    entry.wiper_anim_attempted = false;
    entry.wiper_cycle_t = 0.0f;
    entry.last_wiper_phase = -1.0f;

    LogNative("Spawned native game_physics_vehicle for player #" +
              std::to_string(entry.player_id) + " from '" + entry.truck_vfs_path + "' (async loading).");
    return true;
}

bool NativeActorRuntime::pump_truck_loading(NativeVehicleEntry& entry, void* scene,
                                            const RemoteVehicleState& state,
                                            std::chrono::steady_clock::time_point now) {
    if (!entry.gpv || !scene || !IsUnitAlive(entry.gpv)) return false;

    int32_t load_state = 0;
    if (!safe_read_live_memory(
            reinterpret_cast<uint64_t>(entry.gpv) + native::offsets::kVehLoadState, load_state)) {
        return false;
    }

    if (load_state < native::offsets::kVehLoadStateReady) {
        if (std::chrono::duration_cast<std::chrono::seconds>(now - entry.load_start_tp).count() > 10) {
            LogNative("Async load timed out (state=" + std::to_string(load_state) +
                      ") for player #" + std::to_string(entry.player_id) + ".");
            teardown_entry(entry, scene);
            entry.truck_phase = LoadPhase::Failed;
            return false;
        }
        if (load_state >= 1) {
            uint64_t pump_a = 0, pump_b = 0;
            bool ok = true;
            if (ReadVtableSlot(entry.gpv, native::offsets::kVtPumpA, pump_a)) {
                ok = SafeNativeCall("gpv::pump_a", [&]() {
                    reinterpret_cast<FnVehPump>(static_cast<uintptr_t>(pump_a))(entry.gpv);
                });
            }
            if (ok && ReadVtableSlot(entry.gpv, native::offsets::kVtPumpB, pump_b)) {
                ok = SafeNativeCall("gpv::pump_b", [&]() {
                    reinterpret_cast<FnVehPump>(static_cast<uintptr_t>(pump_b))(entry.gpv);
                });
            }
            if (!ok) {
                teardown_entry(entry, scene);
                entry.truck_phase = LoadPhase::Failed;
            }
        }
        return false;
    }

    if (!IsVehicleReadyForPlacement(entry.gpv)) {
        return false;
    }

    // 1. Freeze dynamic physics (`DISABLE_SIMULATION` on BOTH Bullet & PhysX)
    uint64_t sim_fn = 0;
    if (ReadVtableSlot(entry.gpv, native::offsets::kVtSetSimActive, sim_fn)) {
        if (!SafeNativeCall("gpv::set_sim_active", [&]() {
                reinterpret_cast<FnVehSetSimActive>(static_cast<uintptr_t>(sim_fn))(entry.gpv, false);
            })) {
            teardown_entry(entry, scene);
            entry.truck_phase = LoadPhase::Failed;
            return false;
        }
    }

    // 2. Start in 10 s Ghost Mode (collision layer 0)
    apply_collision_layer(entry, /*ghost_mode=*/true);

    // 3. Apply initial 32-byte `placement_t` BEFORE scene attach
    if (std::isfinite(state.pos_x) && std::isfinite(state.pos_y) && std::isfinite(state.pos_z)) {
        const native::Quat rot{state.orientation.w, state.orientation.x,
                               state.orientation.y, state.orientation.z};
        const native::Placement pl =
            native::pack_placement(state.pos_x, state.pos_y, state.pos_z, rot, m_bindings.grid_scale);
        uint64_t set_pl_fn = 0;
        if (ReadVtableSlot(entry.gpv, native::offsets::kVtSetPlacement, set_pl_fn)) {
            SafeNativeCall("gpv::set_placement_init", [&]() {
                reinterpret_cast<FnVehSetPlacement>(static_cast<uintptr_t>(set_pl_fn))(entry.gpv, &pl);
            });
        }
    }

    // 4. Mount into live 3D rendering scene (`scene_add`)
    if (IsExecutableAddress(m_bindings.scene_add_va)) {
        char name_buf[48];
        snprintf(name_buf, sizeof(name_buf), "trmp_veh_%u", entry.player_id);
        PrismString scene_name{ name_buf };
        void* scene_node = reinterpret_cast<uint8_t*>(entry.gpv) + native::offsets::kUnitSceneNode;
        if (SafeNativeCall("scene_add_truck", [&]() {
                reinterpret_cast<FnSceneAdd>(static_cast<uintptr_t>(m_bindings.scene_add_va))(
                    scene, entry.gpv, scene_node, &scene_name);
            })) {
            entry.truck_in_scene = true;
        } else {
            teardown_entry(entry, scene);
            entry.truck_phase = LoadPhase::Failed;
            return false;
        }
    }

    entry.truck_phase = LoadPhase::Active;
    entry.spawn_tp = now;
    LogNative("Player #" + std::to_string(entry.player_id) +
              " native 3D truck mounted to live scene (10s Ghost Mode active).");
    return true;
}

bool NativeActorRuntime::begin_trailer_spawn(NativeVehicleEntry& entry, void* unit_sys) {
    if (entry.trailer_vfs_path.empty() || !unit_sys || !entry.gpv || !IsUnitAlive(entry.gpv)) return false;
    if (!IsExecutableAddress(m_bindings.load_unit_tree_trailer_va) ||
        !IsExecutableAddress(m_bindings.gta_factory_va)) {
        return false;
    }

    void* loaded_trl = nullptr;
    void** ret = nullptr;
    PrismString path_str{ entry.trailer_vfs_path.c_str() };
    auto fn_load = reinterpret_cast<FnLoadUnitTree>(
        static_cast<uintptr_t>(m_bindings.load_unit_tree_trailer_va));
    if (!SafeNativeCall("load_unit_tree<trailer_u>", [&]() {
            ret = fn_load(&loaded_trl, &path_str);
        }) || !ret || !loaded_trl || !IsUnitAlive(loaded_trl)) {
        entry.trailer_phase = LoadPhase::Failed;
        return false;
    }

    const uint64_t trl_ref_addr = reinterpret_cast<uint64_t>(loaded_trl) + native::offsets::kUnitRefCount;
    if (IsWritableAddress(trl_ref_addr, sizeof(LONG))) {
        InterlockedXor(reinterpret_cast<volatile LONG*>(static_cast<uintptr_t>(trl_ref_addr)),
                       static_cast<LONG>(native::offsets::kRefOwnerToggleMask));
    }

    void* gta = nullptr;
    auto fn_factory = reinterpret_cast<FnUnitFactory>(
        static_cast<uintptr_t>(m_bindings.gta_factory_va));
    if (!SafeNativeCall("gta::factory", [&]() {
            gta = fn_factory(unit_sys);
        }) || !gta || !IsUnitAlive(gta)) {
        destroy_unit(loaded_trl);
        entry.trailer_phase = LoadPhase::Failed;
        return false;
    }

    const uint64_t gta_ref_addr = reinterpret_cast<uint64_t>(gta) + native::offsets::kUnitRefCount;
    if (IsWritableAddress(gta_ref_addr, sizeof(LONG))) {
        InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(static_cast<uintptr_t>(gta_ref_addr)),
                               static_cast<LONG>(native::offsets::kRefOwnerAddValue));
    }

    uint64_t init_fn = 0;
    if (!ReadVtableSlot(gta, native::offsets::kVtInit, init_fn)) {
        destroy_unit(gta);
        destroy_unit(loaded_trl);
        entry.trailer_phase = LoadPhase::Failed;
        return false;
    }

    if (!SafeNativeCall("gta::init", [&]() {
            reinterpret_cast<FnVehInit>(static_cast<uintptr_t>(init_fn))(gta, loaded_trl, 0x801u);
        })) {
        destroy_unit(gta);
        destroy_unit(loaded_trl);
        entry.trailer_phase = LoadPhase::Failed;
        return false;
    }

    entry.trailer_u = loaded_trl;
    entry.gta_head = gta;
    entry.trailer_phase = LoadPhase::Loading;
    entry.trailer_load_start_tp = std::chrono::steady_clock::now();
    return true;
}

bool NativeActorRuntime::pump_trailer_loading(NativeVehicleEntry& entry, void* scene,
                                              const RemoteVehicleState& state,
                                              std::chrono::steady_clock::time_point now) {
    if (!entry.gta_head || !entry.gpv || !scene ||
        !IsUnitAlive(entry.gta_head) || !IsUnitAlive(entry.gpv)) {
        return false;
    }

    int32_t load_state = 0;
    if (!safe_read_live_memory(
            reinterpret_cast<uint64_t>(entry.gta_head) + native::offsets::kVehLoadState, load_state)) {
        return false;
    }

    if (load_state < native::offsets::kVehLoadStateReady) {
        if (std::chrono::duration_cast<std::chrono::seconds>(now - entry.trailer_load_start_tp).count() > 10) {
            teardown_trailer(entry, scene);
            entry.trailer_phase = LoadPhase::Failed;
            return false;
        }
        if (load_state >= 1) {
            uint64_t pump_a = 0, pump_b = 0;
            bool ok = true;
            if (ReadVtableSlot(entry.gta_head, native::offsets::kVtPumpA, pump_a)) {
                ok = SafeNativeCall("gta::pump_a", [&]() {
                    reinterpret_cast<FnVehPump>(static_cast<uintptr_t>(pump_a))(entry.gta_head);
                });
            }
            if (ok && ReadVtableSlot(entry.gta_head, native::offsets::kVtPumpB, pump_b)) {
                ok = SafeNativeCall("gta::pump_b", [&]() {
                    reinterpret_cast<FnVehPump>(static_cast<uintptr_t>(pump_b))(entry.gta_head);
                });
            }
            if (!ok) {
                teardown_trailer(entry, scene);
                entry.trailer_phase = LoadPhase::Failed;
            }
        }
        return false;
    }

    if (!IsVehicleReadyForPlacement(entry.gta_head) || !IsVehicleReadyForPlacement(entry.gpv)) {
        return false;
    }

    // Walk full `slave_trailer` (+0x1058) chain: freeze physics, set layer, mount to scene.
    void* curr = entry.gta_head;
    int chain_idx = 0;
    while (curr && chain_idx < 8 && IsUnitAlive(curr)) {
        uint64_t sim_fn = 0;
        if (ReadVtableSlot(curr, native::offsets::kVtSetSimActive, sim_fn)) {
            SafeNativeCall("gta::set_sim_active", [&]() {
                reinterpret_cast<FnVehSetSimActive>(static_cast<uintptr_t>(sim_fn))(curr, false);
            });
        }
        uint64_t coll_fn = 0;
        if (ReadVtableSlot(curr, native::offsets::kVtSetCollisionLayer, coll_fn)) {
            const uint32_t layer = entry.is_ghost ? native::offsets::kCollLayerGhostNcz
                                                  : native::offsets::kCollLayerTrailer;
            SafeNativeCall("gta::set_coll_layer", [&]() {
                reinterpret_cast<FnVehSetCollLayer>(static_cast<uintptr_t>(coll_fn))(curr, layer, true);
            });
        }
        if (IsExecutableAddress(m_bindings.scene_add_va)) {
            char name_buf[48];
            snprintf(name_buf, sizeof(name_buf), "trmp_trl_%u_%d", entry.player_id, chain_idx);
            PrismString scene_name{ name_buf };
            void* scene_node = reinterpret_cast<uint8_t*>(curr) + native::offsets::kUnitSceneNode;
            if (SafeNativeCall("scene_add_trailer", [&]() {
                    reinterpret_cast<FnSceneAdd>(static_cast<uintptr_t>(m_bindings.scene_add_va))(
                        scene, curr, scene_node, &scene_name);
                })) {
                entry.trailer_scene_nodes.push_back(curr);
            }
        }

        uint64_t next_slave = 0;
        if (!safe_read_live_memory(
                reinterpret_cast<uint64_t>(curr) + native::offsets::kGtaSlaveTrailer,
                next_slave) || next_slave < 0x10000ULL) {
            break;
        }
        curr = reinterpret_cast<void*>(static_cast<uintptr_t>(next_slave));
        ++chain_idx;
    }

    // Couple cables/air lines & align truck + full trailer chain
    if (IsExecutableAddress(m_bindings.gpv_couple_trailer_va)) {
        if (SafeNativeCall("gpv::couple_trailer", [&]() {
                reinterpret_cast<FnGpvCoupleTrailer>(
                    static_cast<uintptr_t>(m_bindings.gpv_couple_trailer_va))(entry.gpv, true, entry.gta_head);
            })) {
            entry.trailer_coupled = true;
        }
    }
    if (IsExecutableAddress(m_bindings.align_truck_and_trailer_va) &&
        std::isfinite(state.pos_x) && std::isfinite(state.pos_y) && std::isfinite(state.pos_z)) {
        const native::Quat rot{state.orientation.w, state.orientation.x,
                               state.orientation.y, state.orientation.z};
        const native::Placement pl =
            native::pack_placement(state.pos_x, state.pos_y, state.pos_z, rot, m_bindings.grid_scale);
        SafeNativeCall("align_truck_and_trailer", [&]() {
            reinterpret_cast<FnAlignTruckTrailer>(
                static_cast<uintptr_t>(m_bindings.align_truck_and_trailer_va))(entry.gpv, entry.gta_head, &pl);
        });
    }

    entry.trailer_phase = LoadPhase::Active;
    LogNative("Mounted native trailer chain (" + std::to_string(entry.trailer_scene_nodes.size()) +
              " unit(s)) for player #" + std::to_string(entry.player_id) + ".");
    return true;
}

void NativeActorRuntime::apply_collision_layer(NativeVehicleEntry& entry, bool ghost_mode) {
    if (!entry.gpv || !IsVehicleReadyForPlacement(entry.gpv)) return;

    uint64_t coll_fn = 0;
    if (ReadVtableSlot(entry.gpv, native::offsets::kVtSetCollisionLayer, coll_fn)) {
        const uint32_t truck_layer = ghost_mode ? native::offsets::kCollLayerGhostNcz
                                                : native::offsets::kCollLayerTruckChassis;
        SafeNativeCall("gpv::set_coll_layer", [&]() {
            reinterpret_cast<FnVehSetCollLayer>(static_cast<uintptr_t>(coll_fn))(
                entry.gpv, truck_layer, true);
        });
    }

    // Restore cabin's own solid layer (7) when exiting Ghost Mode.
    if (!ghost_mode && IsExecutableAddress(m_bindings.phys_actor_set_coll_layer_va)) {
        uint64_t cabin_body = 0;
        if (safe_read_live_memory(
                reinterpret_cast<uint64_t>(entry.gpv) + native::offsets::kGpvCabinBody, cabin_body) &&
            cabin_body >= 0x10000ULL) {
            uint64_t cabin_vtbl = 0;
            if (safe_read_live_memory(cabin_body, cabin_vtbl) && cabin_vtbl >= 0x10000ULL) {
                SafeNativeCall("phys_actor::set_coll_layer_cabin", [&]() {
                    reinterpret_cast<FnPhysSetCollLayer>(
                        static_cast<uintptr_t>(m_bindings.phys_actor_set_coll_layer_va))(
                        reinterpret_cast<void*>(static_cast<uintptr_t>(cabin_body)),
                        native::offsets::kCollLayerTruckCabin);
                });
            }
        }
    }

    // Apply matching collision layer to every trailer in the `slave_trailer` chain.
    void* curr = entry.gta_head;
    for (int depth = 0; depth < 8 && curr != nullptr && IsUnitAlive(curr); ++depth) {
        uint64_t trl_coll_fn = 0;
        if (ReadVtableSlot(curr, native::offsets::kVtSetCollisionLayer, trl_coll_fn)) {
            const uint32_t trl_layer = ghost_mode ? native::offsets::kCollLayerGhostNcz
                                                  : native::offsets::kCollLayerTrailer;
            SafeNativeCall("gta::set_coll_layer_chain", [&]() {
                reinterpret_cast<FnVehSetCollLayer>(static_cast<uintptr_t>(trl_coll_fn))(
                    curr, trl_layer, true);
            });
        }
        uint64_t next_slave = 0;
        if (!safe_read_live_memory(
                reinterpret_cast<uint64_t>(curr) + native::offsets::kGtaSlaveTrailer,
                next_slave) || next_slave < 0x10000ULL) {
            break;
        }
        curr = reinterpret_cast<void*>(static_cast<uintptr_t>(next_slave));
    }

    entry.is_ghost = ghost_mode;
    entry.has_applied_initial_layer = true;
}

void NativeActorRuntime::apply_visual_replication(NativeVehicleEntry& entry,
                                                  const RemoteVehicleState& state,
                                                  float dt_sec,
                                                  bool blink_on) {
    if (!entry.gpv || !IsVehicleReadyForPlacement(entry.gpv)) return;

    // 1. Lights (headlights, brake, left/right blinkers, hazard, reverse, beacon, DRL)
    const uint32_t prism_mask =
        native::map_trmp_lights_to_prism(state.flags, state.light_state, blink_on);
    const uint64_t light_addr =
        reinterpret_cast<uint64_t>(entry.gpv) + native::offsets::kVehLightsMask;
    if (IsWritableAddress(light_addr, sizeof(uint32_t))) {
        *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(light_addr)) = prism_mask;
        if (IsExecutableAddress(m_bindings.gpv_apply_lights_va)) {
            SafeNativeCall("gpv::apply_lights", [&]() {
                reinterpret_cast<FnGpvApplyLights>(
                    static_cast<uintptr_t>(m_bindings.gpv_apply_lights_va))(entry.gpv, dt_sec);
            });
        }
    }

    // Mirror brake/blinker/reverse/parking lights onto attached trailer chain
    void* curr_trl = entry.gta_head;
    for (int depth = 0; depth < 8 && curr_trl != nullptr && IsUnitAlive(curr_trl); ++depth) {
        const uint64_t trl_light_addr =
            reinterpret_cast<uint64_t>(curr_trl) + native::offsets::kVehLightsMask;
        if (IsWritableAddress(trl_light_addr, sizeof(uint32_t))) {
            *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(trl_light_addr)) = prism_mask;
        }
        uint64_t next_slave = 0;
        if (!safe_read_live_memory(
                reinterpret_cast<uint64_t>(curr_trl) + native::offsets::kGtaSlaveTrailer,
                next_slave) || next_slave < 0x10000ULL) {
            break;
        }
        curr_trl = reinterpret_cast<void*>(static_cast<uintptr_t>(next_slave));
    }
    entry.last_lights_mask = prism_mask;

    // 2. Wheel spin rotation (`wheels_ctrl + 0x310` float[] array, bounds-checked)
    uint64_t wheels_ctrl = 0;
    if (safe_read_live_memory(
            reinterpret_cast<uint64_t>(entry.gpv) + native::offsets::kVehWheelsCtrl, wheels_ctrl) &&
        wheels_ctrl >= 0x10000ULL) {
        uint64_t rot_data = 0;
        uint64_t rot_count = 0;
        if (safe_read_live_memory(wheels_ctrl + native::offsets::kWheelsRotData, rot_data) &&
            safe_read_live_memory(wheels_ctrl + native::offsets::kWheelsRotCount, rot_count) &&
            rot_data >= 0x10000ULL && rot_count > 0 && rot_count <= 24) {
            const size_t bytes = static_cast<size_t>(rot_count) * sizeof(float);
            if (IsWritableAddress(rot_data, bytes) && std::isfinite(state.wheel_rotation)) {
                float* rots = reinterpret_cast<float*>(static_cast<uintptr_t>(rot_data));
                for (uint64_t i = 0; i < rot_count; ++i) {
                    rots[i] = state.wheel_rotation;
                }
            }
        }
    }

    // 3. Front steering angle (`steer_ctrl + 0x38` float[] array, bounds-checked)
    uint64_t steer_ctrl = 0;
    if (safe_read_live_memory(
            reinterpret_cast<uint64_t>(entry.gpv) + native::offsets::kVehSteerCtrl, steer_ctrl) &&
        steer_ctrl >= 0x10000ULL) {
        uint64_t ang_data = 0;
        uint64_t ang_count = 0;
        if (safe_read_live_memory(steer_ctrl + native::offsets::kSteerAnglesData, ang_data) &&
            safe_read_live_memory(steer_ctrl + native::offsets::kSteerAnglesCount, ang_count) &&
            ang_data >= 0x10000ULL && ang_count > 0 && ang_count <= 8) {
            const size_t bytes = static_cast<size_t>(ang_count) * sizeof(float);
            if (IsWritableAddress(ang_data, bytes) && std::isfinite(state.steer_angle)) {
                constexpr float kMaxSteerRad = 0.62f; // ~35.5 deg max truck front-wheel angle
                const float clamped_steer = std::clamp(state.steer_angle, -1.0f, 1.0f) * kMaxSteerRad;
                float* angles = reinterpret_cast<float*>(static_cast<uintptr_t>(ang_data));
                for (uint64_t i = 0; i < ang_count; ++i) {
                    angles[i] = clamped_steer;
                }
            }
        }
    }

    // 4. Exterior windshield wiper animation on standalone `game_physics_vehicle` (`[gpv + 0xFE0]`)
    //    Dual-verified ETS2 1.62.3.3s & ATS 1.62.2.2s (`model_inst_u` API, works with `set_sim_active(false)`).
    const bool wipers_on = (state.flags & FLAG_WIPERS) != 0 || (state.light_state & LSTATE_WIPERS) != 0;
    if (m_bindings.wipers_valid &&
        (wipers_on || entry.wiper_cycle_t > 0.0f || entry.last_wiper_phase > 0.0f)) {
        const uint64_t gpv_addr = reinterpret_cast<uint64_t>(entry.gpv);
        int32_t load_state = 0;
        uint64_t wiper_inst = 0;
        if (safe_read_live_memory(gpv_addr + native::offsets::kVehLoadState, load_state) &&
            load_state >= native::offsets::kVehLoadStateReady &&
            safe_read_live_memory(gpv_addr + native::offsets::kGpvWiperModelInst, wiper_inst) &&
            wiper_inst >= 0x10000ULL) {

            // One-time `.pma` registration per spawned `game_physics_vehicle`
            if (!entry.wiper_anim_attempted && wipers_on) {
                entry.wiper_anim_attempted = true;
                uint64_t cabin_holder = 0;
                if (safe_read_live_memory(gpv_addr + native::offsets::kGpvCabinHolder, cabin_holder) &&
                    cabin_holder >= 0x10000ULL &&
                    IsExecutableAddress(m_bindings.get_cabin_data_va) &&
                    IsExecutableAddress(m_bindings.load_anim_pma_va) &&
                    IsExecutableAddress(m_bindings.model_inst_add_anim_va)) {

                    void* cabin_data = nullptr;
                    SafeNativeCall("get_cabin_data", [&]() {
                        cabin_data = reinterpret_cast<FnGetCabinData>(
                            static_cast<uintptr_t>(m_bindings.get_cabin_data_va))(
                            reinterpret_cast<void*>(static_cast<uintptr_t>(cabin_holder)));
                    });
                    const uint64_t cabin_addr = reinterpret_cast<uint64_t>(cabin_data);
                    if (cabin_addr >= 0x10000ULL) {
                        bool is_uk = false;
                        uint64_t veh_u = 0;
                        uint64_t acc_list = 0;
                        if (safe_read_live_memory(gpv_addr + native::offsets::kVehDataUnit, veh_u) &&
                            veh_u >= 0x10000ULL &&
                            safe_read_live_memory(veh_u + native::offsets::kVehDataAccList, acc_list) &&
                            acc_list >= 0x10000ULL &&
                            m_bindings.interior_type_desc_va >= 0x10000ULL &&
                            IsExecutableAddress(m_bindings.find_accessory_by_type_va)) {
                            void* int_data = nullptr;
                            SafeNativeCall("find_accessory_by_type", [&]() {
                                int_data = reinterpret_cast<FnFindAccByType>(
                                    static_cast<uintptr_t>(m_bindings.find_accessory_by_type_va))(
                                    reinterpret_cast<const void*>(static_cast<uintptr_t>(m_bindings.interior_type_desc_va)),
                                    reinterpret_cast<void*>(static_cast<uintptr_t>(acc_list)));
                            });
                            uint8_t uk_flag = 0;
                            if (int_data &&
                                safe_read_live_memory(
                                    reinterpret_cast<uint64_t>(int_data) + native::offsets::kIntDataIsUkFlag,
                                    uk_flag)) {
                                is_uk = (uk_flag != 0);
                            }
                        }

                        uint64_t anim_slot = cabin_addr + (is_uk ? native::offsets::kCabinWiperAnimUk
                                                                 : native::offsets::kCabinWiperAnimLhd);
                        uint64_t anim_cstr = 0;
                        uint8_t first_ch = 0;
                        if (!safe_read_live_memory(anim_slot, anim_cstr) ||
                            anim_cstr < 0x10000ULL ||
                            !safe_read_live_memory(anim_cstr, first_ch) ||
                            first_ch == 0) {
                            // Fallback to LHD wiper animation path if UK slot is empty
                            anim_slot = cabin_addr + native::offsets::kCabinWiperAnimLhd;
                            anim_cstr = 0;
                            first_ch = 0;
                            safe_read_live_memory(anim_slot, anim_cstr);
                            if (anim_cstr >= 0x10000ULL) {
                                safe_read_live_memory(anim_cstr, first_ch);
                            }
                        }

                        if (anim_cstr >= 0x10000ULL && first_ch != 0) {
                            void* pma = nullptr;
                            SafeNativeCall("load_anim_pma", [&]() {
                                pma = reinterpret_cast<FnLoadAnimPma>(
                                    static_cast<uintptr_t>(m_bindings.load_anim_pma_va))(
                                    reinterpret_cast<const char* const*>(static_cast<uintptr_t>(anim_slot)));
                            });
                            if (pma) {
                                int32_t added_idx = -1;
                                if (SafeNativeCall("model_inst::add_anim", [&]() {
                                        added_idx = reinterpret_cast<FnModelInstAddAnim>(
                                            static_cast<uintptr_t>(m_bindings.model_inst_add_anim_va))(
                                            reinterpret_cast<void*>(static_cast<uintptr_t>(wiper_inst)),
                                            pma, 0, 0x10u, 0u);
                                    })) {
                                    entry.wiper_anim_idx = added_idx;
                                }
                            }
                        }
                    }
                }
            }

            // Drive exterior wiper animation phase with mandatory `[wiper_inst + 0x218]` bounds check
            uint64_t anim_count = 0;
            if (entry.wiper_anim_idx >= 0 &&
                safe_read_live_memory(wiper_inst + native::offsets::kModelInstAnimCount, anim_count) &&
                static_cast<uint64_t>(entry.wiper_anim_idx) < anim_count &&
                IsExecutableAddress(m_bindings.gpv_set_ext_anim_phase_va)) {
                const float phase = native::advance_wiper_phase_0_1(entry.wiper_cycle_t, wipers_on, dt_sec);
                if (std::fabs(phase - entry.last_wiper_phase) > 1e-4f || (phase == 0.0f && entry.last_wiper_phase != 0.0f)) {
                    void** p_wiper_inst = reinterpret_cast<void**>(
                        static_cast<uintptr_t>(gpv_addr + native::offsets::kGpvWiperModelInst));
                    if (SafeNativeCall("gpv::set_ext_anim_phase", [&]() {
                            reinterpret_cast<FnGpvSetExtAnimPhase>(
                                static_cast<uintptr_t>(m_bindings.gpv_set_ext_anim_phase_va))(
                                nullptr, p_wiper_inst, static_cast<uint32_t>(entry.wiper_anim_idx), phase);
                        })) {
                        entry.last_wiper_phase = phase;
                    }
                }
            }
        }
    }
}

void NativeActorRuntime::tick(double delta_time_sec,
                              const VehicleTelemetryData& local_telemetry,
                              bool net_connected) {
    if (!m_initialized) {
        initialize();
    }

    if (m_teardown_all_requested.exchange(false, std::memory_order_relaxed)) {
        teardown_all_entries();
    }

    // Probe live engine pointers FIRST (even before checking net_connected) so
    // `is_world_ready()` accurately gates `cheat export_truck` / `export_trailer`
    // and world-unload / quick-travel / F7 / ferry transitions are caught immediately.
    void* world = read_live_world();
    void* phys_scene = read_live_phys_scene(world);
    void* scene = read_live_scene(world);
    void* unit_sys = read_default_unit_system();

    const bool world_transitioning =
        local_telemetry.special_ferry || local_telemetry.special_train;
    const bool engine_world_live =
        local_telemetry.in_game && !world_transitioning &&
        (world != nullptr) && (phys_scene != nullptr) &&
        (scene != nullptr) && (unit_sys != nullptr);

    m_world_ready.store(engine_world_live && !local_telemetry.game_paused, std::memory_order_relaxed);

    // Trigger immediate truck & trailer export on world entry and trailer couple.
    if (engine_world_live && !local_telemetry.game_paused) {
        const bool local_has_trailer =
            (local_telemetry.flags & FLAG_TRAILER_ATTACHED) != 0 || local_telemetry.trailer_measured;
        VehicleCustomizationSync::get().request_export(true, local_has_trailer);
    } else if (!local_telemetry.in_game || !world || !scene || !phys_scene) {
        VehicleCustomizationSync::get().request_export(false, false);
    }

    // Detect world/scene/physics-scene pointer replacement (quick travel, F7,
    // ferry, garage/profile reload). Never touch freed actors from the old world!
    if ((m_bound_world != nullptr || m_bound_scene != nullptr || m_bound_phys_scene != nullptr) &&
        (world != m_bound_world || scene != m_bound_scene || phys_scene != m_bound_phys_scene)) {
        drop_stale_entries_after_world_change();
    }

    // Leaving driving world, ferry/train teleport, disconnecting, or disabling -> clean despawn all.
    if (!is_enabled() || !m_bindings.valid || !net_connected || !local_telemetry.in_game ||
        world_transitioning) {
        m_overlapping_vehicle_count.store(0, std::memory_order_relaxed);
        if (!m_entries.empty() || !m_ai_entries.empty()) {
            teardown_all_entries();
        }
        return;
    }

    if (local_telemetry.game_paused) return;

    if (!world || !scene || !phys_scene || !unit_sys) {
        static auto s_last_null_log = std::chrono::steady_clock::time_point{};
        const auto now_diag = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::seconds>(now_diag - s_last_null_log).count() >= 10) {
            s_last_null_log = now_diag;
            LogNative("Waiting for live engine pointers (world=" + std::string(world ? "ok" : "null") +
                      ", phys_scene=" + std::string(phys_scene ? "ok" : "null") +
                      ", scene=" + std::string(scene ? "ok" : "null") +
                      ", unit_sys=" + std::string(unit_sys ? "ok" : "null") + ").");
        }
        if (!m_entries.empty() || !m_ai_entries.empty()) {
            drop_stale_entries_after_world_change();
        }
        return;
    }

    // Bind current live world/scene/physics-scene identity.
    m_bound_world = world;
    m_bound_scene = scene;
    m_bound_phys_scene = phys_scene;

    // 1. Drain cross-thread queues (staged definitions & despawns).
    std::vector<uint32_t> despawns;
    std::unordered_map<uint32_t, std::string> new_trucks;
    std::unordered_map<uint32_t, std::string> new_trailers;
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        despawns.swap(m_pending_despawns);
        new_trucks.swap(m_pending_truck_defs);
        new_trailers.swap(m_pending_trailer_defs);
    }

    for (uint32_t pid : despawns) {
        auto it = m_entries.find(pid);
        if (it != m_entries.end()) {
            teardown_entry(it->second, scene);
            m_entries.erase(it);
        }
        auto ait = m_ai_entries.find(pid);
        if (ait != m_ai_entries.end()) {
            teardown_entry(ait->second, scene);
            m_ai_entries.erase(ait);
        }
    }

    for (const auto& kv : new_trucks) {
        auto& e = m_entries[kv.first];
        e.player_id = kv.first;
        if (e.truck_vfs_path != kv.second) {
            if (e.gpv) {
                teardown_entry(e, scene);
            }
            e.truck_vfs_path = kv.second;
            e.truck_phase = LoadPhase::None;
        }
    }
    for (const auto& kv : new_trailers) {
        auto& e = m_entries[kv.first];
        e.player_id = kv.first;
        if (e.trailer_vfs_path != kv.second) {
            if (e.gta_head) {
                teardown_trailer(e, scene);
            }
            e.trailer_vfs_path = kv.second;
            e.trailer_phase = LoadPhase::None;
        }
    }

    // 2. Collect interpolated remote player states (60 Hz Hermite + SLERP + 250 ms Bounded DR).
    const std::vector<RemoteVehicleState> remotes = RemoteVehicleManager::get().get_active_vehicles();
    std::unordered_map<uint32_t, const RemoteVehicleState*> remote_map;
    remote_map.reserve(remotes.size());
    for (const auto& r : remotes) {
        if (!r.is_ai_traffic && r.spawned) {
            remote_map[r.player_id] = &r;
        }
    }

    const auto now = std::chrono::steady_clock::now();
    const float dt_f = static_cast<float>(std::clamp(delta_time_sec, 0.001, 0.1));
    const bool blink_on = BlinkerPhaseOn();

    // 3. Despawn any native actor whose player left OR moved outside 520 m AOI hysteresis.
    for (auto it = m_entries.begin(); it != m_entries.end(); ) {
        auto rm_it = remote_map.find(it->first);
        bool keep = (rm_it != remote_map.end());
        if (keep) {
            const RemoteVehicleState& st = *rm_it->second;
            const double dx = st.pos_x - local_telemetry.pos_x;
            const double dz = st.pos_z - local_telemetry.pos_z;
            if (std::hypot(dx, dz) > interp::kNativeAoiDespawnMeters) {
                keep = false;
            }
        }
        if (!keep) {
            teardown_entry(it->second, scene);
            it = m_entries.erase(it);
        } else {
            ++it;
        }
    }

    // 3b. Immediate real-3D vanilla SCS fallback: if an in-AOI remote player has not
    // delivered a 0x12 VehicleDefinition yet (or /home/exported_truck.sii does not
    // exist yet on disk), stage our verified vanilla SCS base-game truck template
    // (`/home/truckroad_fallback_truck.sii`, 55/55 paths verified in ETS2 `def.scs`)
    // — falling back to `/home/exported_truck.sii` on ATS — so a real Prism3D 3D
    // truck spawns immediately, then hot-swaps seamlessly when 0x12 arrives!
    {
        static std::string s_fallback_vfs_path;
        static auto s_last_fallback_check = std::chrono::steady_clock::time_point{};
        if (s_fallback_vfs_path.empty() &&
            (s_last_fallback_check == std::chrono::steady_clock::time_point{} ||
             std::chrono::duration_cast<std::chrono::seconds>(now - s_last_fallback_check).count() >= 3)) {
            s_last_fallback_check = now;
            // Priority 1: Guaranteed-valid vanilla SCS base-game truck (ETS2 `def.scs`).
            s_fallback_vfs_path = VehicleCustomizationSync::ensure_vanilla_fallback_truck_staged();
            // Priority 2 (ATS or if fallback write failed): local `/home/exported_truck.sii`.
            if (s_fallback_vfs_path.empty()) {
                const std::string home = get_game_home_dir();
                if (!home.empty()) {
                    std::error_code ec;
                    const std::string exp_path = home + "\\exported_truck.sii";
                    if (std::filesystem::exists(exp_path, ec) &&
                        std::filesystem::file_size(exp_path, ec) > 64) {
                        s_fallback_vfs_path = "/home/exported_truck.sii";
                    }
                }
            }
        }

        if (!s_fallback_vfs_path.empty()) {
            for (const auto& rkv : remote_map) {
                const uint32_t pid = rkv.first;
                const RemoteVehicleState& st = *rkv.second;
                const double dx = st.pos_x - local_telemetry.pos_x;
                const double dz = st.pos_z - local_telemetry.pos_z;
                if (std::hypot(dx, dz) > interp::kNativeAoiDespawnMeters) continue;

                auto& e = m_entries[pid];
                if (e.player_id == 0) e.player_id = pid;
                if (e.truck_vfs_path.empty() && e.truck_phase == LoadPhase::None) {
                    e.truck_vfs_path = s_fallback_vfs_path;
                    LogNative("Using immediate vanilla 3D fallback '" + s_fallback_vfs_path +
                              "' for player #" + std::to_string(pid) +
                              " until their 0x12 definition arrives.");
                }
            }
        }
    }

    // 4. Spawn, pump, and drive every active in-AOI remote player at 60 Hz.
    int tick_overlap_count = 0;
    const bool local_protected =
        (local_telemetry.flags & (FLAG_IN_NCZ | FLAG_GHOST_MODE)) != 0;

    for (auto& kv : m_entries) {
        NativeVehicleEntry& entry = kv.second;
        auto rm_it = remote_map.find(entry.player_id);
        if (rm_it == remote_map.end()) continue;
        const RemoteVehicleState& st = *rm_it->second;

        if (entry.truck_phase == LoadPhase::None && !entry.truck_vfs_path.empty()) {
            begin_truck_spawn(entry, unit_sys);
        }
        if (entry.truck_phase == LoadPhase::Loading) {
            pump_truck_loading(entry, scene, st, now);
        }
        if (entry.truck_phase != LoadPhase::Active || !entry.gpv ||
            !IsVehicleReadyForPlacement(entry.gpv)) {
            continue;
        }

        // Handle attached trailer lifecycle (`export_trailer` + `slave_trailer` chain)
        const bool wants_trailer =
            ((st.flags & FLAG_TRAILER_ATTACHED) != 0 || st.appearance.has_trailer) &&
            !entry.trailer_vfs_path.empty();
        if (wants_trailer) {
            if (entry.trailer_phase == LoadPhase::None) {
                begin_trailer_spawn(entry, unit_sys);
            }
            if (entry.trailer_phase == LoadPhase::Loading) {
                pump_trailer_loading(entry, scene, st, now);
            }
        } else if (entry.gta_head) {
            teardown_trailer(entry, scene);
        }

        // 10 s Spawn Ghost Mode + Overlap Separation + NCZ + Desync Ghost (>250 ms stale)
        const double remote_half_l = wants_trailer ? 8.5 : 3.6;
        const bool local_has_trailer =
            (local_telemetry.flags & FLAG_TRAILER_ATTACHED) != 0 || local_telemetry.trailer_measured;
        const double local_half_l = local_has_trailer ? 8.5 : 3.6;
        const bool overlapping = interp::vehicles_overlap_xz(
            local_telemetry.pos_x, local_telemetry.pos_z, local_telemetry.heading, 1.35, local_half_l,
            st.pos_x, st.pos_z, st.heading, 1.35, remote_half_l, 0.75);
        if (overlapping) {
            ++tick_overlap_count;
        }
        const bool remote_spatial_ncz =
            ncz::LocalGhostNczHub::get().is_point_in_ncz(st.pos_x, st.pos_z);
        const bool in_ncz = local_protected ||
                            remote_spatial_ncz ||
                            (st.flags & FLAG_IN_NCZ) != 0 ||
                            (st.flags & FLAG_GHOST_MODE) != 0 ||
                            ((st.flags & FLAG_COLLISION_ALLOWED) == 0 && (st.flags & FLAG_GHOST_MODE) != 0);

        const interp::GhostStateDecision gd = interp::evaluate_ghost_mode(
            now, entry.spawn_tp, entry.is_ghost, overlapping, in_ncz, st.desync_ghost);
        if (!entry.has_applied_initial_layer || gd.is_ghost != entry.is_ghost) {
            apply_collision_layer(entry, gd.is_ghost);
        }

        // 60 Hz Kinematic Placement (`vtable[+0x110]`, zero stalls, zero camera interference)
        if (std::isfinite(st.pos_x) && std::isfinite(st.pos_y) && std::isfinite(st.pos_z)) {
            const native::Quat rot{st.orientation.w, st.orientation.x,
                                   st.orientation.y, st.orientation.z};
            const native::Placement truck_pl =
                native::pack_placement(st.pos_x, st.pos_y, st.pos_z, rot, m_bindings.grid_scale);
            uint64_t set_pl_fn = 0;
            if (ReadVtableSlot(entry.gpv, native::offsets::kVtSetPlacement, set_pl_fn)) {
                SafeNativeCall("gpv::set_placement", [&]() {
                    reinterpret_cast<FnVehSetPlacement>(static_cast<uintptr_t>(set_pl_fn))(
                        entry.gpv, &truck_pl);
                });
            }
        }

        // Drive trailer placement (automatically propagates down `slave_trailer` `+0x1058`)
        if (entry.trailer_phase == LoadPhase::Active && entry.gta_head && st.has_extended &&
            IsVehicleReadyForPlacement(entry.gta_head) &&
            std::isfinite(st.trailer_pos_x) && std::isfinite(st.trailer_pos_y) &&
            std::isfinite(st.trailer_pos_z) &&
            (std::fabs(st.trailer_pos_x) > 0.01 || std::fabs(st.trailer_pos_z) > 0.01)) {
            const double tdx = st.trailer_pos_x - st.pos_x;
            const double tdz = st.trailer_pos_z - st.pos_z;
            if (std::hypot(tdx, tdz) < 80.0) {
                const float clamped_yaw = std::isfinite(st.trailer_yaw)
                    ? std::clamp(st.trailer_yaw, -110.0f, 110.0f)
                    : 0.0f;
                const float trl_heading = st.heading + clamped_yaw;
                const native::Placement trl_pl = native::pack_placement(
                    st.trailer_pos_x, st.trailer_pos_y, st.trailer_pos_z,
                    trl_heading, st.trailer_pitch, st.roll, m_bindings.grid_scale);
                uint64_t trl_set_pl = 0;
                if (ReadVtableSlot(entry.gta_head, native::offsets::kVtSetPlacement, trl_set_pl)) {
                    SafeNativeCall("gta::set_placement", [&]() {
                        reinterpret_cast<FnVehSetPlacement>(static_cast<uintptr_t>(trl_set_pl))(
                            entry.gta_head, &trl_pl);
                    });
                }
            }
        }

        // Replicate 3D lights, wheel spin, front steering angle, and exterior wipers
        apply_visual_replication(entry, st, dt_f, blink_on);
    }

    // 5. Drive Native 3D Synchronized AI Traffic Pool (0x0D, nearest 16..20, staggered spawn)
    tick_ai_traffic(dt_f, now, local_telemetry, scene, unit_sys, blink_on,
                    local_protected, tick_overlap_count);

    m_overlapping_vehicle_count.store(tick_overlap_count, std::memory_order_relaxed);
    refresh_active_id_cache();
}

bool NativeActorRuntime::ensure_ai_templates_staged(std::chrono::steady_clock::time_point now) {
    if (m_ai_templates_staged) return true;
    if (m_last_ai_stage_attempt != std::chrono::steady_clock::time_point{} &&
        std::chrono::duration_cast<std::chrono::seconds>(now - m_last_ai_stage_attempt).count() < 5) {
        return false;
    }
    m_last_ai_stage_attempt = now;

    const std::string home = get_game_home_dir();
    if (home.empty()) return false;

    // ATS uses its own truck DLC defs; fall back safely to `/home/exported_truck.sii` on ATS
    // so ATS never attempts to load ETS2-only `/def/vehicle/truck/*` definitions.
    const bool is_ats = (home.find("American Truck Simulator") != std::string::npos);
    m_ai_is_ats = is_ats;
    if (is_ats) {
        std::error_code ec;
        const std::string exp_path = home + "\\exported_truck.sii";
        if (std::filesystem::exists(exp_path, ec) && std::filesystem::file_size(exp_path, ec) > 64) {
            m_ai_ats_fallback_vfs = "/home/exported_truck.sii";
            m_ai_templates_staged = true;
            LogNative("ATS detected: using /home/exported_truck.sii for native 3D AI traffic.");
            return true;
        }
        return false;
    }

    const native_ai::AiStageResult staged = native_ai::stage_ai_vehicle_templates(home);
    if (staged.ok) {
        m_ai_templates_staged = true;
        LogNative("Staged " + std::to_string(staged.staged_count) +
                  " verified vanilla ETS2 3D AI templates to '" + home +
                  "\\truckroad_ai_type_<0..3>.sii'.");
        return true;
    }
    LogNative("Failed to stage vanilla 3D AI templates: " + staged.error);
    return false;
}

void NativeActorRuntime::tick_ai_traffic(float dt_f,
                                         std::chrono::steady_clock::time_point now,
                                         const VehicleTelemetryData& local_telemetry,
                                         void* scene,
                                         void* unit_sys,
                                         bool blink_on,
                                         bool local_protected,
                                         int& tick_overlap_count) {
    if (m_teardown_ai_requested.exchange(false, std::memory_order_relaxed) || !is_ai_enabled()) {
        if (!m_ai_entries.empty()) {
            teardown_all_ai_entries(scene);
        }
        return;
    }

    if (!ensure_ai_templates_staged(now)) {
        return;
    }

    // 1. Snapshot & evaluate 60 Hz Hermite+SLERP poses for all fresh 0x0D AI tracks,
    //    pruning stale tracks silent for > 2.5 seconds.
    struct EvalAi {
        uint32_t ai_id = 0;
        uint8_t vehicle_type = 0;
        native_ai::AiKinematicPose pose{};
    };
    std::vector<native_ai::AiCandidate> candidates;
    std::unordered_map<uint32_t, EvalAi> eval_map;
    {
        std::lock_guard<std::mutex> ai_lock(m_ai_mutex);
        candidates.reserve(m_ai_tracks.size());
        eval_map.reserve(m_ai_tracks.size());
        for (auto it = m_ai_tracks.begin(); it != m_ai_tracks.end(); ) {
            const auto age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    now - it->second.last_seen).count();
            if (age_ms > 2500) {
                it = m_ai_tracks.erase(it);
                continue;
            }
            native_ai::AiKinematicPose pose;
            if (it->second.track.evaluate_at(now, pose)) {
                candidates.push_back(native_ai::AiCandidate{
                    it->first, it->second.vehicle_type,
                    pose.pos_x, pose.pos_y, pose.pos_z
                });
                eval_map[it->first] = EvalAi{it->first, it->second.vehicle_type, pose};
            }
            ++it;
        }
    }

    // 2. Run nearest-N (16..20) pool selection with 450m/520m AOI & 35m swap hysteresis
    const native_ai::AiPoolDecision decision = m_ai_pool.update(
        local_telemetry.pos_x, local_telemetry.pos_y, local_telemetry.pos_z,
        candidates, /*enabled=*/true);

    // 3. Leak-free teardown for any evicted or out-of-AOI AI actor
    for (uint32_t drop_id : decision.to_despawn) {
        auto it = m_ai_entries.find(drop_id);
        if (it != m_ai_entries.end()) {
            teardown_entry(it->second, scene);
            m_ai_entries.erase(it);
        }
    }
    for (auto it = m_ai_entries.begin(); it != m_ai_entries.end(); ) {
        if (m_ai_pool.active_ids().count(it->first) == 0 || eval_map.count(it->first) == 0) {
            teardown_entry(it->second, scene);
            it = m_ai_entries.erase(it);
        } else {
            ++it;
        }
    }

    // 4. Staggered spawn (max 2 new native AI spawns per tick for FPS protection),
    //    async pump (`[+0xC68] >= 6`), 60 Hz placement, Ghost/NCZ layer, lights & wheel spin.
    constexpr int kMaxAiSpawnsPerTick = 2;
    constexpr float kTwoPi = 6.28318530717958647692f;
    constexpr float kTruckWheelRadiusM = 0.50f;
    int spawns_this_tick = 0;

    const bool local_has_trailer =
        (local_telemetry.flags & FLAG_TRAILER_ATTACHED) != 0 || local_telemetry.trailer_measured;
    const double local_half_l = local_has_trailer ? 8.5 : 3.6;

    for (uint32_t ai_id : decision.selected_ids) {
        auto ev_it = eval_map.find(ai_id);
        if (ev_it == eval_map.end()) continue;
        const EvalAi& ev = ev_it->second;
        const native_ai::AiKinematicPose& pose = ev.pose;

        auto& entry = m_ai_entries[ai_id];
        if (entry.player_id == 0) {
            entry.player_id = ai_id;
            entry.is_ai = true;
            entry.ai_vehicle_type = ev.vehicle_type;
            entry.truck_vfs_path = m_ai_is_ats
                ? m_ai_ats_fallback_vfs
                : std::string(native_ai::ai_template_vfs_path(ev.vehicle_type));
            entry.truck_phase = LoadPhase::None;
        }

        // Integrate wheel rotation angle from AI speed
        if (std::isfinite(pose.speed_kph) && std::fabs(pose.speed_kph) > 0.1f) {
            const float speed_mps = pose.speed_kph / 3.6f;
            entry.ai_wheel_rotation = std::fmod(
                entry.ai_wheel_rotation + (speed_mps / kTruckWheelRadiusM) * dt_f, kTwoPi);
            if (entry.ai_wheel_rotation < 0.0f) entry.ai_wheel_rotation += kTwoPi;
        }

        // Map `0x0D` AI flags into standard TruckRoadMP light masks for `apply_lights`
        RemoteVehicleState synth{};
        synth.player_id = ai_id;
        synth.is_ai_traffic = true;
        synth.ai_vehicle_type = ev.vehicle_type;
        synth.pos_x = pose.pos_x;
        synth.pos_y = pose.pos_y;
        synth.pos_z = pose.pos_z;
        synth.heading = pose.heading_deg;
        synth.pitch = pose.pitch_deg;
        synth.roll = pose.roll_deg;
        synth.orientation = pose.orientation;
        synth.speed_kph = pose.speed_kph;
        synth.wheel_rotation = entry.ai_wheel_rotation;
        synth.steer_angle = 0.0f;
        synth.desync_ghost = pose.stale_ghost;

        uint32_t flg = 0;
        uint32_t lstate = LSTATE_ENGINE_ON;
        if (pose.ai_flags & native_ai::kAiFlagHeadlights) {
            flg |= FLAG_LIGHTS_BEAM_LOW | FLAG_LIGHTS_PARKING;
            lstate |= LSTATE_HEADLIGHT_LOW | LSTATE_PARKING;
        }
        if (pose.ai_flags & native_ai::kAiFlagBrakeLights) {
            flg |= FLAG_LIGHTS_BRAKE;
            lstate |= LSTATE_BRAKE_LIGHT;
        }
        if (pose.ai_flags & native_ai::kAiFlagBlinkerLeft) {
            flg |= FLAG_BLINKER_LEFT;
            lstate |= LSTATE_BLINKER_LEFT_TRL;
        }
        if (pose.ai_flags & native_ai::kAiFlagBlinkerRight) {
            flg |= FLAG_BLINKER_RIGHT;
            lstate |= LSTATE_BLINKER_RIGHT_TRL;
        }
        synth.flags = flg;
        synth.light_state = lstate;

        if (entry.truck_phase == LoadPhase::None && !entry.truck_vfs_path.empty()) {
            if (spawns_this_tick < kMaxAiSpawnsPerTick) {
                ++spawns_this_tick;
                begin_truck_spawn(entry, unit_sys);
            }
        }
        if (entry.truck_phase == LoadPhase::Loading) {
            pump_truck_loading(entry, scene, synth, now);
        }
        if (entry.truck_phase != LoadPhase::Active || !entry.gpv ||
            !IsVehicleReadyForPlacement(entry.gpv)) {
            continue;
        }

        // Ghost Mode on spawn / SAT overlap / NCZ / stale desync (`0`=ghost, `6/7`=solid)
        const bool overlapping = interp::vehicles_overlap_xz(
            local_telemetry.pos_x, local_telemetry.pos_z, local_telemetry.heading, 1.35, local_half_l,
            synth.pos_x, synth.pos_z, synth.heading, 1.35, 3.6, 0.75);
        if (overlapping) {
            ++tick_overlap_count;
        }
        const bool ai_in_ncz = local_protected ||
            ncz::LocalGhostNczHub::get().is_point_in_ncz(synth.pos_x, synth.pos_z);
        const interp::GhostStateDecision gd = interp::evaluate_ghost_mode(
            now, entry.spawn_tp, entry.is_ghost, overlapping, ai_in_ncz, synth.desync_ghost);
        if (!entry.has_applied_initial_layer || gd.is_ghost != entry.is_ghost) {
            apply_collision_layer(entry, gd.is_ghost);
        }

        // 60 Hz Kinematic Placement (`vt+0x110`, SEH-guarded)
        if (std::isfinite(synth.pos_x) && std::isfinite(synth.pos_y) && std::isfinite(synth.pos_z)) {
            const native::Quat rot{synth.orientation.w, synth.orientation.x,
                                   synth.orientation.y, synth.orientation.z};
            const native::Placement ai_pl =
                native::pack_placement(synth.pos_x, synth.pos_y, synth.pos_z, rot, m_bindings.grid_scale);
            uint64_t set_pl_fn = 0;
            if (ReadVtableSlot(entry.gpv, native::offsets::kVtSetPlacement, set_pl_fn)) {
                SafeNativeCall("gpv::set_placement_ai", [&]() {
                    reinterpret_cast<FnVehSetPlacement>(static_cast<uintptr_t>(set_pl_fn))(
                        entry.gpv, &ai_pl);
                });
            }
        }

        // Replicate 3D lights (low beam, brake, left/right blinkers) & integrated wheel spin
        apply_visual_replication(entry, synth, dt_f, blink_on);
    }
}

} // namespace TruckRoad

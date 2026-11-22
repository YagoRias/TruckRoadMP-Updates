#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  Real Prism3D Active Camera Matrix Reader (ETS2 & ATS — Zero Hardcoded VAs)
///
///  Reads Prism3D's live active `core_camera_u` directly out of `g_world`:
///
///      g_world -> *world
///        -> [world + 0x960]              camera_manager_u*
///           if [cam_mgr + 0x70] != 0:    override camera stack (photo mode / cutscene)
///             top = ([cam_mgr + 0x68])[count - 1]
///           else:                        standard camera slot (Cam 0..8, etc.)
///             mode = *(int32_t*)(cam_mgr + 0x10)
///             cam  = ([cam_mgr + 0x38])[mode]
///
///  Every `core_camera_u` subclass in Prism3D (Cam 1 interior, Cam 2 chase/orbit,
///  Cam 3 top, Cam 4 roof, Cam 5 window, Cam 6 bumper, Cam 7 wheel, Cam 8
///  cinematic, Cam 0 free/dev cam, photo mode) shares the exact base layout:
///
///      +0x20  float       fov (base FOV degrees)
///      +0x24  float       near_plane
///      +0x28  float       far_plane
///      +0x2C  uint8_t     fov_mode (0 = 4:3 ref, 1 = 16:10 ref)
///      +0x38  float       fov_h (effective horizontal FOV degrees)
///      +0x3C  float       fov_v (effective vertical FOV degrees)
///      +0x40  position_t  local[3] (float) + grid[2] (int16 * 512.0f)
///      +0x50  quat_t      {w, x, y, z} camera-to-world orientation
///      +0x60  float[16]   4x4 row-major OpenGL-style RH Projection matrix
///      +0xA0  float[16]   4x4 Inverse Projection matrix
///
///  ALL globals and struct offsets are resolved dynamically at runtime via
///  unique (`count == 1`) signature scans across both ETS2 and ATS.
///  All live memory dereferences are guarded by `VirtualQuery` (`safe_read_live_memory`).
/// ─────────────────────────────────────────────────────────────────────────────

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "actor_probe.hpp"
#include "cheat_bridge.hpp"
#include "vehicle_render_math.hpp"
#include "world_access.hpp"

#ifdef _WIN32
#include "loaded_module.hpp"
#endif

namespace TruckRoad {
namespace camera {

/// Dynamically resolved globals and struct offsets for Prism3D's active camera.
struct CameraBindings {
    // Resolved code / global virtual addresses
    uint64_t g_world_va                    = 0;
    uint64_t render_main_view_cam_fetch_va = 0;
    uint64_t cam_mgr_get_camera_va         = 0;
    uint64_t core_cam_update_proj_va       = 0;
    uint64_t core_cam_fill_ctx_va          = 0;

    // Dynamically extracted struct offsets
    uint32_t world_camera_manager_offset   = 0;  ///< world -> camera_manager_u* (0x960)
    uint32_t cam_mgr_mode_offset           = 0;  ///< camera_manager_u -> int32 mode (0x10)
    uint32_t cam_mgr_cameras_array_offset  = 0;  ///< camera_manager_u -> array_t<core_camera_u*> (0x30, data at +0x38)
    uint32_t cam_mgr_cameras_count_offset  = 0;  ///< camera_manager_u -> uint64 count (0x40)
    uint32_t cam_mgr_override_data_offset  = 0;  ///< camera_manager_u -> override stack data ptr (0x68)
    uint32_t cam_mgr_override_count_offset = 0;  ///< camera_manager_u -> override stack count (0x70)

    uint32_t core_cam_fov_offset           = 0;  ///< core_camera_u -> float base fov (0x20)
    uint32_t core_cam_near_offset          = 0;  ///< core_camera_u -> float near_plane (0x24)
    uint32_t core_cam_far_offset           = 0;  ///< core_camera_u -> float far_plane (0x28)
    uint32_t core_cam_fov_mode_offset      = 0;  ///< core_camera_u -> uint8 fov_mode (0x2C)
    uint32_t core_cam_fov_h_offset         = 0;  ///< core_camera_u -> float fov_h deg (0x38)
    uint32_t core_cam_fov_v_offset         = 0;  ///< core_camera_u -> float fov_v deg (0x3C)
    uint32_t core_cam_pos_offset           = 0;  ///< core_camera_u -> position_t (0x40)
    uint32_t core_cam_quat_offset          = 0;  ///< core_camera_u -> quat_t {w,x,y,z} (0x50)
    uint32_t core_cam_proj_mat_offset      = 0;  ///< core_camera_u -> float[16] projection (0x60)
    uint32_t core_cam_inv_proj_mat_offset  = 0;  ///< core_camera_u -> float[16] inv_proj (0xA0)

    float    grid_scale                    = 0.0f; ///< position_t grid cell size (512.0f)

    int      resolved_count                = 0;
    int      total_count                   = 0;
    bool     valid                         = false;
    std::string error;
};

/// Live per-frame snapshot of Prism3D's active camera.
struct ActiveCameraSnapshot {
    vrm::MatrixCamera camera{};
    uint64_t world_ptr              = 0;
    uint64_t camera_manager_ptr     = 0;
    uint64_t active_camera_ptr      = 0;
    int32_t  camera_mode            = -1;
    bool     is_override_camera     = false;
    bool     used_live_proj_matrix  = false;
    bool     valid                  = false;
};

/// Scans a game PE image (live module or offline file on disk) and dynamically
/// resolves all active-camera globals and struct offsets via unique (`count == 1`)
/// signature matches. Never uses hardcoded VAs or offsets.
inline CameraBindings probe_camera(const cheat::ImageReader& reader) {
    CameraBindings b;

    auto set_err = [&](const std::string& msg) {
        if (b.error.empty()) b.error = msg;
    };

    auto match_unique = [&](const char* pat, const char* label, uint64_t& out_va) -> bool {
        ++b.total_count;
        const std::vector<uint64_t> hits = native::find_ida_pattern(reader, pat);
        if (hits.size() != 1) {
            set_err(std::string(label) + " matched " + std::to_string(hits.size()) + " times (expected 1)");
            return false;
        }
        out_va = hits[0];
        ++b.resolved_count;
        return true;
    };

    // 1. g_world (`physics_vehicle_u::uninit_base` -> `48 8B 05 rel32` at +0x22)
    uint64_t g_world_fn_va = 0;
    if (match_unique(
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 "
            "48 8B D9 E8 ? ? ? ? 48 8B 05 ? ? ? ? 48 8B 8B 78 0F 00 00 4C 8B B0 90 2D 00 00 "
            "48 85 C9 74 0A 48 8B 01",
            "g_world (physics_vehicle_u::uninit_base)", g_world_fn_va)) {
        b.g_world_va = native::rip_target(reader, g_world_fn_va + 0x22, 3, 7);
    }

    // 2. base_ctrl_u::render_main_view active camera fetch:
    //    +0x00: 49 8B 85 [u32]   mov rax, [r13 + world_cam_mgr_off]
    //    +0x07: 4C 39 60 [u8]    cmp [rax + ovr_cnt_off], r12
    //    +0x0B: 75 0D            jne +0x0D
    //    +0x0D: 8B 50 [u8]       mov edx, [rax + mode_off]
    //    +0x10: 48 8B C8         mov rcx, rax
    //    +0x13: E8 [i32]         call camera_manager_u::get_camera
    //    +0x18: EB 0D            jmp +0x0D
    //    +0x1A: 48 8B 48 [u8]    mov rcx, [rax + ovr_cnt_off]
    //    +0x1E: 48 8B 40 [u8]    mov rax, [rax + ovr_data_off]
    //    +0x22: 48 8B 44 C8 F8   mov rax, [rax + rcx*8 - 8]
    uint64_t expected_get_cam_va = 0;
    if (match_unique(
            "49 8B 85 ? ? ? ? 4C 39 60 ? 75 0D 8B 50 ? 48 8B C8 E8 ? ? ? ? "
            "EB 0D 48 8B 48 ? 48 8B 40 ? 48 8B 44 C8 F8",
            "render_main_view::active_camera_fetch", b.render_main_view_cam_fetch_va)) {
        const uint8_t* code = reader.at(b.render_main_view_cam_fetch_va);
        if (code) {
            std::memcpy(&b.world_camera_manager_offset, code + 3, 4);
            const uint8_t ovr_cnt_1 = code[10];
            const uint8_t ovr_cnt_2 = code[29];
            b.cam_mgr_mode_offset = code[15];
            b.cam_mgr_override_data_offset = code[33];
            if (ovr_cnt_1 == ovr_cnt_2) {
                b.cam_mgr_override_count_offset = ovr_cnt_1;
            } else {
                set_err("override count offset mismatch in render_main_view");
            }
            expected_get_cam_va = native::rip_target(reader, b.render_main_view_cam_fetch_va + 19, 1, 5);
        }
    }

    // 3. camera_manager_u::get_camera:
    //    +0x00: 48 83 EC 48 4C 63 C2
    //    +0x07: 4C 3B 41 [u8]    cmp r8, [rcx + cameras_count_off]
    //    ...
    //    +0x14: 48 83 C1 [u8]    add rcx, cameras_array_off (data at +0x08, count at +0x10)
    if (match_unique(
            "48 83 EC 48 4C 63 C2 4C 3B 41 ? 72 07 33 C0 48 83 C4 48 C3 "
            "48 83 C1 ? 4C 3B 41 10 73 0D 48 8B 41 08 4A 8B 04 C0",
            "camera_manager_u::get_camera", b.cam_mgr_get_camera_va)) {
        const uint8_t* code = reader.at(b.cam_mgr_get_camera_va);
        if (code) {
            b.cam_mgr_cameras_count_offset = code[10];
            b.cam_mgr_cameras_array_offset = code[23];
            if (expected_get_cam_va != 0 && b.cam_mgr_get_camera_va != expected_get_cam_va) {
                set_err("cam_mgr_get_camera VA mismatch with render_main_view call target");
            }
            if (b.cam_mgr_cameras_array_offset + 0x10u != b.cam_mgr_cameras_count_offset) {
                set_err("cam_mgr cameras array/count layout mismatch");
            }
        }
    }

    // 4. core_camera_u::update_proj (`vt+0x80`):
    //    +0x00: 0F B6 41 [fov_mode]  movzx eax, byte ptr [rcx + 0x2C]
    //    +0x04: 48 8D 51 [fov_v]     lea rdx, [rcx + 0x3C]
    //    +0x08: F3 0F 5E CA          divss xmm1, xmm2
    //    +0x0C: 48 8B D9             mov rbx, rcx
    //    +0x0F: 88 44 24 20          mov [rsp+0x20], al
    //    +0x13: F3 0F 10 51 [fov]    movss xmm2, [rcx + 0x20]
    //    +0x18: 48 83 C1 [fov_h]     add rcx, 0x38
    //    and in +0x40..+0x88:
    //      F3 0F 10 53 [far]         movss xmm2, [rbx + 0x28]
    //      F3 0F 10 4B [near]        movss xmm1, [rbx + 0x24]
    //      48 8D 53 [proj_mat]       lea rdx, [rbx + 0x60]
    //      48 8D 8B [inv_proj_u32]   lea rcx, [rbx + 0xA0]
    if (match_unique(
            "0F B6 41 ? 48 8D 51 ? F3 0F 5E CA 48 8B D9 88 44 24 20 "
            "F3 0F 10 51 ? 48 83 C1 ? 0F 28 D9 E8",
            "core_camera_u::update_proj", b.core_cam_update_proj_va)) {
        const uint8_t* code = reader.at(b.core_cam_update_proj_va);
        if (code) {
            b.core_cam_fov_mode_offset = code[3];
            b.core_cam_fov_v_offset    = code[7];
            b.core_cam_fov_offset      = code[23];
            b.core_cam_fov_h_offset    = code[27];
            for (uint32_t i = 0x40; i <= 0x80; ++i) {
                if (b.core_cam_far_offset == 0 &&
                    code[i] == 0xF3 && code[i + 1] == 0x0F && code[i + 2] == 0x10 && code[i + 3] == 0x53) {
                    b.core_cam_far_offset = code[i + 4];
                }
                if (b.core_cam_near_offset == 0 &&
                    code[i] == 0xF3 && code[i + 1] == 0x0F && code[i + 2] == 0x10 && code[i + 3] == 0x4B) {
                    b.core_cam_near_offset = code[i + 4];
                }
                if (b.core_cam_proj_mat_offset == 0 &&
                    code[i] == 0x48 && code[i + 1] == 0x8D && code[i + 2] == 0x53) {
                    b.core_cam_proj_mat_offset = code[i + 3];
                }
                if (b.core_cam_inv_proj_mat_offset == 0 &&
                    code[i] == 0x48 && code[i + 1] == 0x8D && code[i + 2] == 0x8B) {
                    std::memcpy(&b.core_cam_inv_proj_mat_offset, code + i + 3, 4);
                }
            }
        }
    }

    // 5. core_camera_u::fill_draw_context (`vt+0x88`):
    //    +0x00: 0F 10 41 [pos_off]   movups xmm0, [rcx + 0x40]
    //    +0x0E: 8B 41 [quat_off]     mov eax, [rcx + 0x50]
    if (match_unique(
            "0F 10 41 ? 48 8B D9 48 8B FA 0F 11 42 ? 8B 41 ? 89 42 ? "
            "8B 41 ? 89 42 ? 8B 41 ? 89 42 ? 8B 41 ? 48 8B CA 89 42 ?",
            "core_camera_u::fill_draw_context", b.core_cam_fill_ctx_va)) {
        const uint8_t* code = reader.at(b.core_cam_fill_ctx_va);
        if (code) {
            b.core_cam_pos_offset  = code[3];
            b.core_cam_quat_offset = code[16];
            if (b.core_cam_quat_offset != b.core_cam_pos_offset + 0x10u) {
                set_err("core_camera_u placement_t pos/quat offset mismatch");
            }
        }
    }

    // 6. position_t grid scale (512.0f) via `game_actor_u::init`
    ++b.total_count;
    {
        const std::vector<uint64_t> refs = native::find_actor_init_refs(reader);
        float scale = 0.0f;
        if (native::read_grid_scale(reader, refs, scale) && scale > 1.0f && std::isfinite(scale)) {
            b.grid_scale = scale;
            ++b.resolved_count;
        } else {
            set_err("position_t grid_scale could not be resolved");
        }
    }

    const bool offsets_ok =
        b.g_world_va != 0 &&
        b.world_camera_manager_offset != 0 &&
        b.cam_mgr_mode_offset != 0 &&
        b.cam_mgr_cameras_array_offset != 0 &&
        b.cam_mgr_cameras_count_offset != 0 &&
        b.cam_mgr_override_data_offset != 0 &&
        b.cam_mgr_override_count_offset != 0 &&
        b.core_cam_fov_offset != 0 &&
        b.core_cam_near_offset != 0 &&
        b.core_cam_far_offset != 0 &&
        b.core_cam_fov_h_offset != 0 &&
        b.core_cam_fov_v_offset != 0 &&
        b.core_cam_pos_offset != 0 &&
        b.core_cam_quat_offset != 0 &&
        b.core_cam_proj_mat_offset != 0 &&
        b.grid_scale > 1.0f;

    b.valid = (b.resolved_count == b.total_count) && offsets_ok && b.error.empty();
    if (!b.valid && b.error.empty()) {
        b.error = "one or more camera offsets failed validation";
    }
    return b;
}

namespace detail {

template <typename ReadFn>
inline bool read_active_camera_impl(const CameraBindings& b,
                                    float viewport_w, float viewport_h,
                                    ReadFn&& read_mem,
                                    ActiveCameraSnapshot& out) {
    out = ActiveCameraSnapshot{};
    if (!b.valid || !(viewport_w > 1.0f) || !(viewport_h > 1.0f)) return false;

    uint64_t world_ptr = 0;
    if (!read_mem(b.g_world_va, world_ptr) || world_ptr < 0x10000ULL) return false;
    out.world_ptr = world_ptr;

    uint64_t cam_mgr_ptr = 0;
    if (!read_mem(world_ptr + b.world_camera_manager_offset, cam_mgr_ptr) ||
        cam_mgr_ptr < 0x10000ULL) {
        return false;
    }
    out.camera_manager_ptr = cam_mgr_ptr;

    // 1. Check override camera stack first (photo mode / cutscene / special cameras),
    //    matching `base_ctrl_u::render_main_view` (`0x14048b664`) verbatim.
    uint64_t ovr_count = 0;
    uint64_t active_cam_ptr = 0;
    if (read_mem(cam_mgr_ptr + b.cam_mgr_override_count_offset, ovr_count) &&
        ovr_count > 0 && ovr_count <= 32) {
        uint64_t ovr_data = 0;
        if (read_mem(cam_mgr_ptr + b.cam_mgr_override_data_offset, ovr_data) &&
            ovr_data >= 0x10000ULL) {
            if (read_mem(ovr_data + (ovr_count - 1) * sizeof(uint64_t), active_cam_ptr) &&
                active_cam_ptr >= 0x10000ULL) {
                out.is_override_camera = true;
            }
        }
    }

    // 2. Otherwise index into `camera_manager_u::cameras[mode]` (Cam 0..8, etc.)
    int32_t mode = -1;
    if (read_mem(cam_mgr_ptr + b.cam_mgr_mode_offset, mode)) {
        out.camera_mode = mode;
    }
    if (active_cam_ptr < 0x10000ULL) {
        if (mode < 0 || mode >= 64) return false;
        uint64_t cam_count = 0;
        if (!read_mem(cam_mgr_ptr + b.cam_mgr_cameras_count_offset, cam_count) ||
            cam_count == 0 || cam_count > 64 || static_cast<uint64_t>(mode) >= cam_count) {
            return false;
        }
        uint64_t cam_data = 0;
        if (!read_mem(cam_mgr_ptr + b.cam_mgr_cameras_array_offset + 8, cam_data) ||
            cam_data < 0x10000ULL) {
            return false;
        }
        if (!read_mem(cam_data + static_cast<uint64_t>(mode) * sizeof(uint64_t), active_cam_ptr) ||
            active_cam_ptr < 0x10000ULL) {
            return false;
        }
    }
    out.active_camera_ptr = active_cam_ptr;

    // 3. Read core_camera_u placement (`position_t` + `quat_t`), FOV, near/far, & 4x4 projection
    native::Position raw_pos{};
    vrm::Quat raw_quat{};
    if (!read_mem(active_cam_ptr + b.core_cam_pos_offset, raw_pos)) return false;
    if (!read_mem(active_cam_ptr + b.core_cam_quat_offset, raw_quat)) return false;

    if (!std::isfinite(raw_pos.local[0]) || !std::isfinite(raw_pos.local[1]) ||
        !std::isfinite(raw_pos.local[2])) {
        return false;
    }
    const float qn2 = raw_quat.w * raw_quat.w + raw_quat.x * raw_quat.x +
                      raw_quat.y * raw_quat.y + raw_quat.z * raw_quat.z;
    if (!std::isfinite(qn2) || qn2 < 0.25f || qn2 > 4.0f) return false;

    double cam_x = 0.0, cam_y = 0.0, cam_z = 0.0;
    native::unpack_position(raw_pos, b.grid_scale, cam_x, cam_y, cam_z);
    if (!std::isfinite(cam_x) || !std::isfinite(cam_y) || !std::isfinite(cam_z)) return false;

    float base_fov = 65.0f;
    float near_p   = 0.1f;
    float far_p    = 10000.0f;
    float fov_h    = 0.0f;
    float fov_v    = 0.0f;
    uint8_t fov_mode = 0;
    read_mem(active_cam_ptr + b.core_cam_fov_offset, base_fov);
    read_mem(active_cam_ptr + b.core_cam_near_offset, near_p);
    read_mem(active_cam_ptr + b.core_cam_far_offset, far_p);
    if (b.core_cam_fov_mode_offset != 0) {
        read_mem(active_cam_ptr + b.core_cam_fov_mode_offset, fov_mode);
    }
    read_mem(active_cam_ptr + b.core_cam_fov_h_offset, fov_h);
    read_mem(active_cam_ptr + b.core_cam_fov_v_offset, fov_v);

    vrm::Mat4 live_proj{};
    const bool has_proj_mem = read_mem(active_cam_ptr + b.core_cam_proj_mat_offset, live_proj);
    const bool live_proj_ok = has_proj_mem && vrm::is_valid_prism_projection(live_proj);
    out.used_live_proj_matrix = live_proj_ok;

    if (!live_proj_ok) {
        if (!(fov_h > 1.0f && fov_h < 178.0f) || !(fov_v > 1.0f && fov_v < 178.0f)) {
            vrm::compute_prism_fov_hv(base_fov, viewport_w / viewport_h, fov_mode != 0, fov_h, fov_v);
        }
    }

    out.camera = vrm::make_matrix_camera(
        cam_x, cam_y, cam_z, raw_quat,
        live_proj_ok ? &live_proj : nullptr,
        fov_h, fov_v, near_p, far_p,
        viewport_w, viewport_h);
    out.valid = out.camera.valid;
    return out.valid;
}

} // namespace detail

/// Reads the live active Prism3D camera directly from in-process memory using
/// `VirtualQuery`-guarded `safe_read_live_memory`. Safe when in menus, loading,
/// or if any pointer in the chain is null/invalid.
inline bool read_active_camera(const CameraBindings& bindings,
                               float viewport_w, float viewport_h,
                               ActiveCameraSnapshot& out_cam) {
    return detail::read_active_camera_impl(
        bindings, viewport_w, viewport_h,
        [](uint64_t addr, auto& val) -> bool {
            return safe_read_live_memory(addr, val);
        },
        out_cam);
}

/// Overload using an `ImageReader` first (for offline/synthetic unit tests) and
/// falling back to `safe_read_live_memory` for heap addresses.
inline bool read_active_camera(const cheat::ImageReader& reader,
                               const CameraBindings& bindings,
                               float viewport_w, float viewport_h,
                               ActiveCameraSnapshot& out_cam) {
    return detail::read_active_camera_impl(
        bindings, viewport_w, viewport_h,
        [&reader](uint64_t addr, auto& val) -> bool {
            return read_ptr_or_live(reader, addr, val);
        },
        out_cam);
}

/// Projects a 64-bit world coordinate `(world_x, world_y, world_z)` to screen
/// coordinates using the live active Prism3D camera snapshot, with strict
/// near-plane rejection (`z_cam > near_clip`, default `0.5f`).
inline bool project_world_to_screen(const ActiveCameraSnapshot& cam,
                                    double world_x, double world_y, double world_z,
                                    float& out_sx, float& out_sy, float& out_depth,
                                    float near_clip = vrm::kDefaultNearClipM) {
    out_sx = 0.0f;
    out_sy = 0.0f;
    out_depth = 0.0f;
    if (!cam.valid) return false;
    const vrm::Projected p = vrm::project_world_point(
        cam.camera, world_x, world_y, world_z, near_clip, false, 0.0f);
    out_depth = p.depth;
    if (!p.valid) return false;
    out_sx = p.x;
    out_sy = p.y;
    return true;
}

/// Clips a 3D world-space segment against the camera near plane (`z_cam > near_clip`)
/// and viewport rectangle so behind-camera / off-screen endpoints never produce
/// screen-spanning artifacts.
inline bool clip_and_project_segment(const ActiveCameraSnapshot& cam,
                                     double ax, double ay, double az,
                                     double bx, double by, double bz,
                                     float& out_ax, float& out_ay,
                                     float& out_bx, float& out_by,
                                     float near_clip = vrm::kDefaultNearClipM,
                                     float screen_margin = 4.0f) {
    if (!cam.valid) return false;
    vrm::ScreenPoint sa, sb;
    if (!vrm::clip_and_project_segment(
            cam.camera, ax, ay, az, bx, by, bz, sa, sb, near_clip, screen_margin)) {
        return false;
    }
    out_ax = sa.x;
    out_ay = sa.y;
    out_bx = sb.x;
    out_by = sb.y;
    return true;
}

/// Per-frame singleton provider used on the render/main thread by `gui.cpp` and
/// `world_events.cpp`. Probes the loaded game binary once, then refreshes the
/// live `ActiveCameraSnapshot` at most once per ImGui frame.
class ActiveCameraProvider {
public:
    static ActiveCameraProvider& get() {
        static ActiveCameraProvider instance;
        return instance;
    }

    void ensure_initialized() {
        if (m_probed) return;
        m_probed = true;
#ifdef _WIN32
        LoadedModuleReader reader;
        if (reader.open_game()) {
            m_bindings = probe_camera(reader);
        }
#endif
    }

    /// Refreshes the live active camera snapshot for the current frame.
    /// If `frame_id >= 0` matches the last updated frame with identical viewport
    /// size, returns the cached snapshot without redundant memory reads.
    const ActiveCameraSnapshot& update(float viewport_w, float viewport_h, int frame_id = -1) {
        ensure_initialized();
        if (frame_id >= 0 && frame_id == m_last_frame_id &&
            viewport_w == m_last_vw && viewport_h == m_last_vh) {
            return m_snapshot;
        }
        m_last_frame_id = frame_id;
        m_last_vw = viewport_w;
        m_last_vh = viewport_h;
        if (!m_bindings.valid) {
            m_snapshot = ActiveCameraSnapshot{};
            return m_snapshot;
        }
        read_active_camera(m_bindings, viewport_w, viewport_h, m_snapshot);
        return m_snapshot;
    }

    const ActiveCameraSnapshot& current() const { return m_snapshot; }
    const CameraBindings& bindings() const { return m_bindings; }
    bool is_bindings_valid() const { return m_bindings.valid; }
    bool is_live_camera_valid() const { return m_snapshot.valid; }

private:
    ActiveCameraProvider() = default;
    ~ActiveCameraProvider() = default;

    bool                 m_probed = false;
    CameraBindings       m_bindings{};
    ActiveCameraSnapshot m_snapshot{};
    int                  m_last_frame_id = -1;
    float                m_last_vw = 0.0f;
    float                m_last_vh = 0.0f;
};

} // namespace camera
} // namespace TruckRoad

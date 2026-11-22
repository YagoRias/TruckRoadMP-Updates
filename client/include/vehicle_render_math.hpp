#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  3D remote vehicle rendering - pure maths (NO ImGui, NO Windows, NO game).
///
///  The mod cannot call the ETS2 engine to spawn a real 3D actor (the engine
///  calling convention of the actor factory / matrix writer could never be
///  verified - see client/src/actor_injector.cpp), so the remote vehicles are
///  drawn by the mod itself: the vehicle is assembled from primitives in
///  VEHICLE-LOCAL space, every vertex is projected into the screen with the
///  very same pinhole projection the nametag uses (client/src/gui.cpp) and the
///  resulting polygons are filled through the ImGui draw list.
///
///  Everything in this header is deliberately free of any platform dependency
///  so that it can be unit tested standalone:
///
///     g++ -std=c++17 -I client/include -o tools/test_vehicle_render_math.exe
///         tools/test_vehicle_render_math.cpp
///
///  Conventions (identical to the nametag projection in gui.cpp):
///    * world space   : ETS2 coordinates, +X = east, +Z = south, +Y = up
///    * heading       : degrees, 0 = north (-Z), growing clockwise
///    * camera space  : fwd  = dx*sin(h) - dz*cos(h)   (forward is -Z at h=0)
///                      right= dx*cos(h) + dz*sin(h)   (right  is +X at h=0)
///                      up   = dy                      (up    is +Y)
///    * projection    : sx = cx + (right/fwd) * fov_scale
///                      sy = cy - (up  /fwd) * fov_scale
///  A point with fwd <= 0 is BEHIND the camera and is rejected.
/// ─────────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "protocol.hpp"   // FLAG_* / LSTATE_* lamp bits
#include "vehicle_appearance.hpp"  // the visible configuration of a vehicle

namespace TruckRoad {
namespace vrm {

constexpr float kPi        = 3.14159265358979323846f;
constexpr float kDegToRad  = kPi / 180.0f;
constexpr float kRadToDeg  = 180.0f / kPi;

/// The nametag of a remote driver floats 2.6 m above the vehicle origin
/// (client/src/gui.cpp - `local_up = dy + 2.6f`). The vehicle BODY itself is
/// drawn with an up offset of 0, i.e. exactly at its real world height.
constexpr float kNametagHeightOffset = 2.6f;

// ---------------------------------------------------------------------------
//  Small vector maths
// ---------------------------------------------------------------------------

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

/// 64-bit world-space vector used to preserve sub-millimetre precision at
/// extreme ETS2/ATS map coordinates (±150,000 m and beyond).
struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

/// World tile size (metres) used to rebase `RenderModel` vertices into a local
/// frame before narrowing to `float`, matching Prism3D's 512 m `position_t` grid.
constexpr double kRenderTileSize = 512.0;

inline Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(const Vec3& a, float s)        { return {a.x * s, a.y * s, a.z * s}; }

inline float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y,
            a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}

inline float length(const Vec3& v) { return std::sqrt(dot(v, v)); }

inline Vec3 normalize(const Vec3& v) {
    const float len = length(v);
    if (len < 1e-6f) return {0.0f, 0.0f, 0.0f};
    return {v.x / len, v.y / len, v.z / len};
}

/// Wraps an angle into [0, 360).
inline float wrap_360(float deg) {
    deg = std::fmod(deg, 360.0f);
    if (deg < 0.0f) deg += 360.0f;
    return deg;
}

/// Wraps an angle into (-180, 180].
inline float wrap_pi(float rad) {
    rad = std::fmod(rad + kPi, 2.0f * kPi);
    if (rad <= 0.0f) rad += 2.0f * kPi;
    return rad - kPi;
}

/// Unwraps a (possibly wrapped) angle against a previously unwrapped one so
/// that a continuously spinning value never jumps backwards by 2*pi.
inline float unwrap_angle(float previous_unwrapped, float new_wrapped) {
    const float prev_wrapped = std::fmod(previous_unwrapped, 2.0f * kPi);
    return previous_unwrapped + wrap_pi(new_wrapped - prev_wrapped);
}

// ---------------------------------------------------------------------------
//  Camera + projection
// ---------------------------------------------------------------------------

/// The local camera used for the projection. `heading_deg` already contains
/// the accumulated mouse-look offset (GuiOverlay::get_camera_yaw_offset()).
struct Camera {
    double pos_x = 0.0;
    double pos_y = 0.0;
    double pos_z = 0.0;
    float  heading_deg = 0.0f;
    float  fov_scale = 1.0f;     ///< screen_width * 0.85 (same as the nametag)
    float  center_x = 0.0f;      ///< screen_width  * 0.5
    float  center_y = 0.0f;      ///< screen_height * 0.5

    /// Cached heading basis - filled by prepare_camera(). The renderer calls
    /// it once per frame so that the projection of thousands of vertices does
    /// not evaluate sin()/cos() again and again.
    float  sin_h = 0.0f;
    float  cos_h = 1.0f;
    bool   basis_valid = false;
};

/// Precomputes the heading basis of the camera.
inline void prepare_camera(Camera& cam) {
    const float rad = cam.heading_deg * kDegToRad;
    cam.sin_h = std::sin(rad);
    cam.cos_h = std::cos(rad);
    cam.basis_valid = true;
}

struct CameraSpace {
    float fwd = 0.0f;
    float right = 0.0f;
    float up = 0.0f;
    bool  valid = false;         ///< false when the point is behind the camera
};

/// World -> camera space. Identical to the maths used by the nametag.
inline CameraSpace to_camera_space(const Camera& cam, double wx, double wy, double wz) {
    float sin_h = cam.sin_h;
    float cos_h = cam.cos_h;
    if (!cam.basis_valid) {
        const float rad = cam.heading_deg * kDegToRad;
        sin_h = std::sin(rad);
        cos_h = std::cos(rad);
    }

    const double dx = wx - cam.pos_x;
    const double dy = wy - cam.pos_y;
    const double dz = wz - cam.pos_z;

    CameraSpace cs;
    cs.fwd   = static_cast<float>(dx * sin_h - dz * cos_h);
    cs.right = static_cast<float>(dx * cos_h + dz * sin_h);
    cs.up    = static_cast<float>(dy);
    cs.valid = cs.fwd > 0.0f;    ///< behind the camera (fwd <= 0) is rejected
    return cs;
}

struct Projected {
    float x = 0.0f;              ///< screen pixel
    float y = 0.0f;              ///< screen pixel
    float depth = 0.0f;          ///< distance in front of the camera (metres)
    bool  valid = false;
};

/// World -> screen. `up_offset` raises the projected point (the nametag uses
/// 2.6 m, the vehicle body uses 0 so it stays at its real world height).
inline Projected project_point(const Camera& cam, double wx, double wy, double wz,
                               float up_offset = 0.0f) {
    const CameraSpace cs = to_camera_space(cam, wx, wy, wz);
    Projected p;
    p.depth = cs.fwd;
    p.valid = cs.valid;
    if (!cs.valid) return p;

    const float up = cs.up + up_offset;
    p.x = cam.center_x + (cs.right / cs.fwd) * cam.fov_scale;
    p.y = cam.center_y - (up / cs.fwd) * cam.fov_scale;
    return p;
}

// ---------------------------------------------------------------------------
//  Real 4x4 Prism3D active camera matrix projection + strict clipping
// ---------------------------------------------------------------------------
//
//  Verified directly against Prism3D (`eurotrucks2.exe` 1.62.3.3s &
//  `amtrucks.exe` 1.62.2.2s):
//    * `quat_t` memory layout: `{w, x, y, z}` (`0x140167720` quat_to_mat4)
//    * Camera-to-world rotation `R(q)`: columns are world-space Right (+X),
//      Up (+Y), Back (+Z); camera looks along `-Z_cam` (`fwd_w = -col2`).
//    * Projection matrix `P` (`core_camera_u + 0x60`, built by `0x1413f3b40` +
//      `0x1413f3a40`): row-major 4x4 OpenGL-style right-handed perspective
//      with `P[0] = 1/tan(fov_h/2)`, `P[5] = 1/tan(fov_v/2)`, `P[14] = -1.0f`.
//    * Camera-relative double subtraction `(world - cam_pos)` eliminates all
//      floating-point jitter at large ETS2/ATS map coordinates (+-150,000 m).

constexpr float kDefaultNearClipM = 0.5f;

struct Quat {
    float w = 1.0f;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Mat4 {
    float m[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
};

struct ScreenPoint {
    float x = 0.0f;
    float y = 0.0f;
};

struct MatrixCamera {
    double pos_x = 0.0;
    double pos_y = 0.0;
    double pos_z = 0.0;
    Quat   orientation{};
    Vec3   right_w{1.0f, 0.0f,  0.0f};
    Vec3   up_w   {0.0f, 1.0f,  0.0f};
    Vec3   fwd_w  {0.0f, 0.0f, -1.0f};
    Mat4   view_rot{};    ///< Camera-relative 4x4 View matrix (world_delta -> view)
    Mat4   proj{};        ///< Prism3D 4x4 Projection matrix (view -> clip)
    Mat4   view_proj{};   ///< Camera-relative 4x4 ViewProjection = proj * view_rot
    float  fov_h_deg  = 75.0f;
    float  fov_v_deg  = 46.0f;
    float  near_plane = 0.1f;
    float  far_plane  = 10000.0f;
    float  viewport_w = 1920.0f;
    float  viewport_h = 1080.0f;
    bool   valid      = false;
};

inline Mat4 mat4_mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            r.m[row * 4 + col] =
                a.m[row * 4 + 0] * b.m[0 * 4 + col] +
                a.m[row * 4 + 1] * b.m[1 * 4 + col] +
                a.m[row * 4 + 2] * b.m[2 * 4 + col] +
                a.m[row * 4 + 3] * b.m[3 * 4 + col];
        }
    }
    return r;
}

/// Converts a Prism3D camera quaternion `{w, x, y, z}` (camera-to-world) into
/// orthonormal world-space Right (+X), Up (+Y), and Forward (-Z) basis vectors.
/// Exact match to Prism3D `quat_to_mat4` (`0x140167720`) & `build_frustum` (`0x14053ca10`).
inline bool quat_to_camera_basis(const Quat& q_in, Vec3& right_w, Vec3& up_w, Vec3& fwd_w) {
    if (!std::isfinite(q_in.w) || !std::isfinite(q_in.x) ||
        !std::isfinite(q_in.y) || !std::isfinite(q_in.z)) {
        return false;
    }
    const float n2 = q_in.w * q_in.w + q_in.x * q_in.x + q_in.y * q_in.y + q_in.z * q_in.z;
    if (!(n2 > 0.01f) || !std::isfinite(n2)) return false;
    const float inv_n = 1.0f / std::sqrt(n2);
    const float w = q_in.w * inv_n;
    const float x = q_in.x * inv_n;
    const float y = q_in.y * inv_n;
    const float z = q_in.z * inv_n;

    const float xx = x * x, yy = y * y, zz = z * z;
    const float xy = x * y, xz = x * z, yz = y * z;
    const float wx = w * x, wy = w * y, wz = w * z;

    // Columns of R(q):
    right_w = {1.0f - 2.0f * (yy + zz), 2.0f * (xy + wz), 2.0f * (xz - wy)};
    up_w    = {2.0f * (xy - wz), 1.0f - 2.0f * (xx + zz), 2.0f * (yz + wx)};
    const Vec3 back_w = {2.0f * (xz + wy), 2.0f * (yz - wx), 1.0f - 2.0f * (xx + yy)};
    fwd_w   = {-back_w.x, -back_w.y, -back_w.z};
    return true;
}

/// Constructs Prism3D's exact OpenGL-style right-handed perspective projection
/// matrix from horizontal & vertical full FOV in degrees (`0x1413f3b40` + `0x1413f3a40`).
inline Mat4 build_prism_projection(float fov_h_deg, float fov_v_deg,
                                   float near_plane = 0.1f, float far_plane = 10000.0f) {
    Mat4 p{};
    for (int i = 0; i < 16; ++i) p.m[i] = 0.0f;

    const float fh = (fov_h_deg > 1.0f && fov_h_deg < 178.0f) ? fov_h_deg : 75.0f;
    const float fv = (fov_v_deg > 1.0f && fov_v_deg < 178.0f) ? fov_v_deg : 46.0f;
    const float n  = (near_plane > 1e-4f && std::isfinite(near_plane)) ? near_plane : 0.1f;
    const float f  = (far_plane > n + 1.0f && std::isfinite(far_plane)) ? far_plane : 10000.0f;

    const float tan_h = std::tan(fh * 0.5f * kDegToRad);
    const float tan_v = std::tan(fv * 0.5f * kDegToRad);

    p.m[0]  = 1.0f / tan_h;
    p.m[5]  = 1.0f / tan_v;
    p.m[10] = (n + f) / (n - f);
    p.m[11] = (2.0f * n * f) / (n - f);
    p.m[14] = -1.0f;
    return p;
}

/// Validates a live 4x4 projection matrix read from Prism3D `core_camera_u + 0x60`.
inline bool is_valid_prism_projection(const Mat4& p) {
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(p.m[i])) return false;
    }
    if (!(p.m[0] > 0.05f && p.m[0] < 50.0f)) return false;
    if (!(p.m[5] > 0.05f && p.m[5] < 50.0f)) return false;
    if (std::fabs(p.m[14] + 1.0f) > 0.05f) return false;
    if (std::fabs(p.m[12]) > 0.05f || std::fabs(p.m[13]) > 0.05f || std::fabs(p.m[15]) > 0.05f) {
        return false;
    }
    return true;
}

/// Computes horizontal & vertical FOV (degrees) from Prism3D's base FOV (degrees)
/// and viewport aspect ratio (`0x1413f3cd0` exact formula).
inline void compute_prism_fov_hv(float base_fov_deg, float aspect, bool fov_mode_16_10,
                                 float& out_fov_h_deg, float& out_fov_v_deg) {
    const float fov = (base_fov_deg > 1.0f && base_fov_deg < 178.0f) ? base_fov_deg : 65.0f;
    const float asp = (aspect > 0.1f && aspect < 20.0f) ? aspect : (16.0f / 9.0f);
    const float tan_base = std::tan(fov * 0.5f * kDegToRad);
    float tan_h = tan_base;
    float tan_v = tan_base * 0.75f;
    const float ref_aspect = fov_mode_16_10 ? 1.6f : (4.0f / 3.0f);
    if (fov_mode_16_10) tan_h *= 1.2f;
    if (asp >= ref_aspect) {
        tan_h = tan_v * asp;
    } else {
        tan_v = tan_h / asp;
    }
    out_fov_h_deg = 2.0f * std::atan(tan_h) * kRadToDeg;
    out_fov_v_deg = 2.0f * std::atan(tan_v) * kRadToDeg;
}

/// Builds a `MatrixCamera` from live Prism3D camera parameters.
inline MatrixCamera make_matrix_camera(double pos_x, double pos_y, double pos_z,
                                       const Quat& orientation,
                                       const Mat4* live_proj,
                                       float fov_h_deg, float fov_v_deg,
                                       float near_plane, float far_plane,
                                       float viewport_w, float viewport_h) {
    MatrixCamera cam;
    if (!std::isfinite(pos_x) || !std::isfinite(pos_y) || !std::isfinite(pos_z)) return cam;
    if (!(viewport_w > 1.0f) || !(viewport_h > 1.0f)) return cam;

    Vec3 right_w, up_w, fwd_w;
    if (!quat_to_camera_basis(orientation, right_w, up_w, fwd_w)) return cam;

    cam.pos_x = pos_x;
    cam.pos_y = pos_y;
    cam.pos_z = pos_z;
    cam.orientation = orientation;
    cam.right_w = right_w;
    cam.up_w = up_w;
    cam.fwd_w = fwd_w;
    cam.viewport_w = viewport_w;
    cam.viewport_h = viewport_h;
    cam.near_plane = (near_plane > 1e-4f && std::isfinite(near_plane)) ? near_plane : 0.1f;
    cam.far_plane  = (far_plane > cam.near_plane + 1.0f && std::isfinite(far_plane)) ? far_plane : 10000.0f;

    // Camera-relative View rotation matrix (rows = right_w, up_w, back_w = -fwd_w)
    cam.view_rot = Mat4{{
         right_w.x,  right_w.y,  right_w.z, 0.0f,
         up_w.x,     up_w.y,     up_w.z,    0.0f,
        -fwd_w.x,   -fwd_w.y,   -fwd_w.z,   0.0f,
         0.0f,       0.0f,       0.0f,      1.0f
    }};

    if (live_proj && is_valid_prism_projection(*live_proj)) {
        cam.proj = *live_proj;
        cam.fov_h_deg = (fov_h_deg > 1.0f && fov_h_deg < 178.0f)
            ? fov_h_deg : (2.0f * std::atan(1.0f / cam.proj.m[0]) * kRadToDeg);
        cam.fov_v_deg = (fov_v_deg > 1.0f && fov_v_deg < 178.0f)
            ? fov_v_deg : (2.0f * std::atan(1.0f / cam.proj.m[5]) * kRadToDeg);
    } else {
        float fh = fov_h_deg;
        float fv = fov_v_deg;
        if (!(fh > 1.0f && fh < 178.0f) || !(fv > 1.0f && fv < 178.0f)) {
            compute_prism_fov_hv(65.0f, viewport_w / viewport_h, false, fh, fv);
        }
        cam.fov_h_deg = fh;
        cam.fov_v_deg = fv;
        cam.proj = build_prism_projection(fh, fv, cam.near_plane, cam.far_plane);
    }

    cam.view_proj = mat4_mul(cam.proj, cam.view_rot);
    cam.valid = true;
    return cam;
}

/// Converts a legacy telemetry-estimated pinhole `Camera` into a `MatrixCamera`
/// so fallback rendering shares identical strict near-plane & frustum clipping.
inline MatrixCamera make_fallback_matrix_camera(const Camera& legacy_cam,
                                                float viewport_w, float viewport_h) {
    // Legacy heading_deg: 0 = North (-Z), clockwise (+90 = East +X).
    // Right-handed rotation around +Y by theta = -heading_deg maps (0,0,-1) to (sin(h),0,-cos(h)).
    const float half_theta = -legacy_cam.heading_deg * 0.5f * kDegToRad;
    const Quat q{std::cos(half_theta), 0.0f, std::sin(half_theta), 0.0f};

    Mat4 proj{};
    for (int i = 0; i < 16; ++i) proj.m[i] = 0.0f;
    const float w = (viewport_w > 1.0f) ? viewport_w : (legacy_cam.center_x * 2.0f);
    const float h = (viewport_h > 1.0f) ? viewport_h : (legacy_cam.center_y * 2.0f);
    const float fs = (legacy_cam.fov_scale > 1.0f) ? legacy_cam.fov_scale : (w * 0.85f);
    // Match legacy: sx = cx + (right/fwd)*fs => ndc_x = (right/fwd)*(2*fs/w)
    proj.m[0]  = (2.0f * fs) / w;
    proj.m[5]  = (2.0f * fs) / h;
    proj.m[10] = -1.00002f;
    proj.m[11] = -0.200002f;
    proj.m[14] = -1.0f;

    const float fh = 2.0f * std::atan(1.0f / proj.m[0]) * kRadToDeg;
    const float fv = 2.0f * std::atan(1.0f / proj.m[5]) * kRadToDeg;
    return make_matrix_camera(legacy_cam.pos_x, legacy_cam.pos_y, legacy_cam.pos_z,
                              q, &proj, fh, fv, 0.1f, 10000.0f, w, h);
}

/// World -> camera space using camera-relative 64-bit subtraction.
/// `cs.fwd` is positive distance in front of the camera (`-z_view`).
inline CameraSpace world_to_matrix_camera_space(const MatrixCamera& cam,
                                                double wx, double wy, double wz,
                                                float near_clip = kDefaultNearClipM) {
    CameraSpace cs;
    if (!cam.valid || !std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz)) {
        return cs;
    }
    const float dx = static_cast<float>(wx - cam.pos_x);
    const float dy = static_cast<float>(wy - cam.pos_y);
    const float dz = static_cast<float>(wz - cam.pos_z);

    cs.right = cam.view_rot.m[0] * dx + cam.view_rot.m[1] * dy + cam.view_rot.m[2] * dz;
    cs.up    = cam.view_rot.m[4] * dx + cam.view_rot.m[5] * dy + cam.view_rot.m[6] * dz;
    const float z_view = cam.view_rot.m[8] * dx + cam.view_rot.m[9] * dy + cam.view_rot.m[10] * dz;
    cs.fwd   = -z_view;
    cs.valid = std::isfinite(cs.right) && std::isfinite(cs.up) &&
               std::isfinite(cs.fwd) && (cs.fwd > near_clip);
    return cs;
}

/// Projects a camera-space point `(cx = right, cy = up, cfwd = -z_view)` through
/// `cam.proj` into screen pixel coordinates. Rejects `cfwd <= near_clip`.
inline Projected project_camera_space_point(const MatrixCamera& cam,
                                            float cx, float cy, float cfwd,
                                            float near_clip = kDefaultNearClipM) {
    Projected out;
    out.depth = cfwd;
    if (!cam.valid || !(cfwd > near_clip) || !std::isfinite(cx) ||
        !std::isfinite(cy) || !std::isfinite(cfwd)) {
        return out;
    }
    const float cz = -cfwd;
    const float* P = cam.proj.m;
    const float clip_x = P[0] * cx + P[1] * cy + P[2] * cz + P[3];
    const float clip_y = P[4] * cx + P[5] * cy + P[6] * cz + P[7];
    const float clip_w = P[12] * cx + P[13] * cy + P[14] * cz + P[15];
    if (!(clip_w > near_clip) || !std::isfinite(clip_x) ||
        !std::isfinite(clip_y) || !std::isfinite(clip_w)) {
        return out;
    }
    const float inv_w = 1.0f / clip_w;
    const float ndc_x = clip_x * inv_w;
    const float ndc_y = clip_y * inv_w;
    if (!std::isfinite(ndc_x) || !std::isfinite(ndc_y)) return out;

    out.x = (ndc_x * 0.5f + 0.5f) * cam.viewport_w;
    out.y = (0.5f - ndc_y * 0.5f) * cam.viewport_h;
    out.depth = cfwd;
    out.valid = std::isfinite(out.x) && std::isfinite(out.y);
    return out;
}

/// Projects a 64-bit world coordinate `(wx, wy, wz)` using `MatrixCamera` with
/// strict near-plane clipping (`z_cam > near_clip`, default 0.5 m) and optional
/// screen frustum bounds check.
inline Projected project_world_point(const MatrixCamera& cam,
                                     double wx, double wy, double wz,
                                     float near_clip = kDefaultNearClipM,
                                     bool require_in_frustum = false,
                                     float margin_px = 0.0f) {
    const CameraSpace cs = world_to_matrix_camera_space(cam, wx, wy, wz, near_clip);
    if (!cs.valid) {
        Projected invalid;
        invalid.depth = cs.fwd;
        return invalid;
    }
    Projected p = project_camera_space_point(cam, cs.right, cs.up, cs.fwd, near_clip);
    if (!p.valid) return p;

    if (require_in_frustum) {
        if (p.x < margin_px || p.x > cam.viewport_w - margin_px ||
            p.y < margin_px || p.y > cam.viewport_h - margin_px) {
            p.valid = false;
        }
    }
    return p;
}

/// 2D Liang-Barsky clip of a screen segment against `[xmin, xmax] x [ymin, ymax]`.
inline bool clip_screen_segment_2d(float& x0, float& y0, float& x1, float& y1,
                                   float xmin, float ymin, float xmax, float ymax) {
    if (!std::isfinite(x0) || !std::isfinite(y0) ||
        !std::isfinite(x1) || !std::isfinite(y1)) {
        return false;
    }
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    float t0 = 0.0f;
    float t1 = 1.0f;

    auto clip_edge = [&](float p, float q) -> bool {
        if (std::fabs(p) < 1e-8f) {
            return q >= 0.0f;
        }
        const float r = q / p;
        if (p < 0.0f) {
            if (r > t1) return false;
            if (r > t0) t0 = r;
        } else {
            if (r < t0) return false;
            if (r < t1) t1 = r;
        }
        return true;
    };

    if (!clip_edge(-dx, x0 - xmin)) return false;
    if (!clip_edge( dx, xmax - x0)) return false;
    if (!clip_edge(-dy, y0 - ymin)) return false;
    if (!clip_edge( dy, ymax - y0)) return false;

    const float nx0 = x0 + t0 * dx;
    const float ny0 = y0 + t0 * dy;
    const float nx1 = x0 + t1 * dx;
    const float ny1 = y0 + t1 * dy;
    x0 = nx0; y0 = ny0;
    x1 = nx1; y1 = ny1;
    return std::isfinite(x0) && std::isfinite(y0) && std::isfinite(x1) && std::isfinite(y1);
}

/// Clips a 3D world-space segment against the camera near plane (`z_cam >= near_clip`),
/// projects it to screen space, and clips it cleanly to the viewport rect.
/// Guarantees zero screen-spanning / behind-camera line artifacts.
inline bool clip_and_project_segment(const MatrixCamera& cam,
                                     double ax, double ay, double az,
                                     double bx, double by, double bz,
                                     ScreenPoint& out_a, ScreenPoint& out_b,
                                     float near_clip = kDefaultNearClipM,
                                     float screen_margin = 4.0f) {
    if (!cam.valid) return false;
    const CameraSpace ca = world_to_matrix_camera_space(cam, ax, ay, az, near_clip);
    const CameraSpace cb = world_to_matrix_camera_space(cam, bx, by, bz, near_clip);
    if (!std::isfinite(ca.fwd) || !std::isfinite(cb.fwd)) return false;
    if (ca.fwd <= near_clip && cb.fwd <= near_clip) return false;

    float ar = ca.right, au = ca.up, af = ca.fwd;
    float br = cb.right, bu = cb.up, bf = cb.fwd;
    const float clip_plane = near_clip + 1e-4f;

    if (af <= near_clip) {
        const float denom = bf - af;
        if (std::fabs(denom) < 1e-6f) return false;
        const float t = (clip_plane - af) / denom;
        ar = ar + t * (br - ar);
        au = au + t * (bu - au);
        af = clip_plane;
    } else if (bf <= near_clip) {
        const float denom = af - bf;
        if (std::fabs(denom) < 1e-6f) return false;
        const float t = (clip_plane - bf) / denom;
        br = br + t * (ar - br);
        bu = bu + t * (au - bu);
        bf = clip_plane;
    }

    const Projected pa = project_camera_space_point(cam, ar, au, af, near_clip * 0.5f);
    const Projected pb = project_camera_space_point(cam, br, bu, bf, near_clip * 0.5f);
    if (!pa.valid || !pb.valid) return false;

    float x0 = pa.x, y0 = pa.y, x1 = pb.x, y1 = pb.y;
    if (!clip_screen_segment_2d(x0, y0, x1, y1,
                                -screen_margin, -screen_margin,
                                cam.viewport_w + screen_margin,
                                cam.viewport_h + screen_margin)) {
        return false;
    }
    out_a = {x0, y0};
    out_b = {x1, y1};
    return true;
}

/// Clips a 3D convex polygon against the camera near plane (`z_cam >= near_clip`),
/// projects the surviving vertices, and applies 2D Sutherland-Hodgman viewport clipping.
/// Returns the number of output vertices (`0` if culled, otherwise `>= 3` and `<= max_out_pts`).
/// Every returned vertex is guaranteed finite and strictly inside the padded viewport.
inline int clip_and_project_polygon(const MatrixCamera& cam,
                                    const Vec3d* world_verts, int vert_count,
                                    ScreenPoint* out_pts, int max_out_pts,
                                    float near_clip = kDefaultNearClipM,
                                    float screen_margin = 4.0f) {
    if (!cam.valid || !world_verts || !out_pts || vert_count < 3 || vert_count > 8 || max_out_pts < 3) {
        return 0;
    }

    struct CamVert { float r, u, f; };
    CamVert in_cam[8];
    bool any_in_front = false;
    for (int i = 0; i < vert_count; ++i) {
        const CameraSpace cs = world_to_matrix_camera_space(
            cam, world_verts[i].x, world_verts[i].y, world_verts[i].z, near_clip);
        if (!std::isfinite(cs.right) || !std::isfinite(cs.up) || !std::isfinite(cs.fwd)) {
            return 0;
        }
        in_cam[i] = {cs.right, cs.up, cs.fwd};
        if (cs.fwd > near_clip) any_in_front = true;
    }
    if (!any_in_front) return 0;

    // 1. 3D Sutherland-Hodgman clip against near plane `f >= clip_plane`
    const float clip_plane = near_clip + 1e-4f;
    CamVert clipped_cam[12];
    int cam_cnt = 0;
    for (int i = 0; i < vert_count; ++i) {
        const CamVert& a = in_cam[i];
        const CamVert& b = in_cam[(i + 1) % vert_count];
        const bool a_in = (a.f >= clip_plane);
        const bool b_in = (b.f >= clip_plane);
        if (a_in && cam_cnt < 12) {
            clipped_cam[cam_cnt++] = a;
        }
        if (a_in != b_in && cam_cnt < 12) {
            const float denom = b.f - a.f;
            if (std::fabs(denom) > 1e-6f) {
                const float t = (clip_plane - a.f) / denom;
                clipped_cam[cam_cnt++] = {
                    a.r + t * (b.r - a.r),
                    a.u + t * (b.u - a.u),
                    clip_plane
                };
            }
        }
    }
    if (cam_cnt < 3) return 0;

    // 2. Project near-clipped 3D polygon to 2D screen space
    ScreenPoint buf_a[16];
    ScreenPoint buf_b[16];
    int cnt = 0;
    for (int i = 0; i < cam_cnt && cnt < 16; ++i) {
        const Projected p = project_camera_space_point(
            cam, clipped_cam[i].r, clipped_cam[i].u, clipped_cam[i].f, near_clip * 0.5f);
        if (!p.valid) return 0;
        buf_a[cnt++] = {p.x, p.y};
    }
    if (cnt < 3) return 0;

    // 3. 2D Sutherland-Hodgman clip against padded viewport rectangle
    const float xmin = -screen_margin;
    const float ymin = -screen_margin;
    const float xmax = cam.viewport_w + screen_margin;
    const float ymax = cam.viewport_h + screen_margin;

    auto clip_2d_edge = [](const ScreenPoint* src, int src_n, ScreenPoint* dst, int max_n,
                           auto inside_fn, auto intersect_fn) -> int {
        if (src_n < 3) return 0;
        int out_n = 0;
        for (int i = 0; i < src_n; ++i) {
            const ScreenPoint& a = src[i];
            const ScreenPoint& b = src[(i + 1) % src_n];
            const bool a_in = inside_fn(a);
            const bool b_in = inside_fn(b);
            if (a_in && out_n < max_n) {
                dst[out_n++] = a;
            }
            if (a_in != b_in && out_n < max_n) {
                dst[out_n++] = intersect_fn(a, b);
            }
        }
        return out_n;
    };

    // Left: x >= xmin
    cnt = clip_2d_edge(buf_a, cnt, buf_b, 16,
        [xmin](const ScreenPoint& p) { return p.x >= xmin; },
        [xmin](const ScreenPoint& a, const ScreenPoint& b) {
            const float dx = b.x - a.x;
            const float t = (std::fabs(dx) > 1e-6f) ? ((xmin - a.x) / dx) : 0.0f;
            return ScreenPoint{xmin, a.y + t * (b.y - a.y)};
        });
    if (cnt < 3) return 0;

    // Right: x <= xmax
    cnt = clip_2d_edge(buf_b, cnt, buf_a, 16,
        [xmax](const ScreenPoint& p) { return p.x <= xmax; },
        [xmax](const ScreenPoint& a, const ScreenPoint& b) {
            const float dx = b.x - a.x;
            const float t = (std::fabs(dx) > 1e-6f) ? ((xmax - a.x) / dx) : 0.0f;
            return ScreenPoint{xmax, a.y + t * (b.y - a.y)};
        });
    if (cnt < 3) return 0;

    // Top: y >= ymin
    cnt = clip_2d_edge(buf_a, cnt, buf_b, 16,
        [ymin](const ScreenPoint& p) { return p.y >= ymin; },
        [ymin](const ScreenPoint& a, const ScreenPoint& b) {
            const float dy = b.y - a.y;
            const float t = (std::fabs(dy) > 1e-6f) ? ((ymin - a.y) / dy) : 0.0f;
            return ScreenPoint{a.x + t * (b.x - a.x), ymin};
        });
    if (cnt < 3) return 0;

    // Bottom: y <= ymax
    cnt = clip_2d_edge(buf_b, cnt, buf_a, 16,
        [ymax](const ScreenPoint& p) { return p.y <= ymax; },
        [ymax](const ScreenPoint& a, const ScreenPoint& b) {
            const float dy = b.y - a.y;
            const float t = (std::fabs(dy) > 1e-6f) ? ((ymax - a.y) / dy) : 0.0f;
            return ScreenPoint{a.x + t * (b.x - a.x), ymax};
        });
    if (cnt < 3) return 0;

    const int final_n = (cnt < max_out_pts) ? cnt : max_out_pts;
    for (int i = 0; i < final_n; ++i) {
        if (!std::isfinite(buf_a[i].x) || !std::isfinite(buf_a[i].y)) return 0;
        out_pts[i] = buf_a[i];
    }
    return final_n;
}

// ---------------------------------------------------------------------------
//  Vehicle pose
// ---------------------------------------------------------------------------

/// The placement of a vehicle in the world.
struct VehiclePose {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    float  yaw_deg   = 0.0f;     ///< heading
    float  pitch_deg = 0.0f;     ///< nose up (positive)
    float  roll_deg  = 0.0f;     ///< body leaning to the right (positive)
};

/// Orthonormal basis of the vehicle in world space.
inline void pose_basis(const VehiclePose& p, Vec3& right, Vec3& up, Vec3& fwd) {
    const float yaw = p.yaw_deg * kDegToRad;
    const float pit = p.pitch_deg * kDegToRad;
    const float rol = p.roll_deg * kDegToRad;

    const float sy = std::sin(yaw),  cy = std::cos(yaw);
    const float sp = std::sin(pit), cp = std::cos(pit);
    const float sr = std::sin(rol), cr = std::cos(rol);

    // local axes (x = right, y = up, z = forward) rotated by roll (about the
    // forward axis) and pitch (about the right axis), then yawed into the world
    const float rx =  cr;         const float ry =  sr * cp; const float rz = -sr * sp;
    const float ux = -sr;         const float uy =  cr * cp; const float uz = -cr * sp;
    const float fx =  0.0f;       const float fy =  sp;      const float fz =  cp;

    right = {cy * rx + sy * rz, ry, sy * rx - cy * rz};
    up    = {cy * ux + sy * uz, uy, sy * ux - cy * uz};
    fwd   = {cy * fx + sy * fz, fy, sy * fx - cy * fz};
}

inline Vec3 pose_forward(const VehiclePose& p) { Vec3 r, u, f; pose_basis(p, r, u, f); return f; }
inline Vec3 pose_right  (const VehiclePose& p) { Vec3 r, u, f; pose_basis(p, r, u, f); return r; }
inline Vec3 pose_up     (const VehiclePose& p) { Vec3 r, u, f; pose_basis(p, r, u, f); return u; }

/// Vehicle-local -> world in full 64-bit double precision.
/// Local axes: +x = right, +y = up, +z = forward.
inline Vec3d pose_to_world_d(const VehiclePose& p, float lx, float ly, float lz) {
    Vec3 right, up, fwd;
    pose_basis(p, right, up, fwd);
    return {p.x + static_cast<double>(right.x) * lx + static_cast<double>(up.x) * ly + static_cast<double>(fwd.x) * lz,
            p.y + static_cast<double>(right.y) * lx + static_cast<double>(up.y) * ly + static_cast<double>(fwd.y) * lz,
            p.z + static_cast<double>(right.z) * lx + static_cast<double>(up.z) * ly + static_cast<double>(fwd.z) * lz};
}

/// Vehicle-local -> world (float). For large world coordinates, call with an
/// origin-rebased `VehiclePose` (as `build_vehicle_model` does) or use `pose_to_world_d`.
inline Vec3 pose_to_world(const VehiclePose& p, float lx, float ly, float lz) {
    const Vec3d w = pose_to_world_d(p, lx, ly, lz);
    return {static_cast<float>(w.x), static_cast<float>(w.y), static_cast<float>(w.z)};
}

/// The point of the vehicle that carries the trailer (the rear axle / fifth
/// wheel). This is the SHARED articulation pivot of truck and trailer.
constexpr float kTruckRearAxleZ = -2.0f;

inline Vec3d truck_rear_axle_world_d(const VehiclePose& p) {
    return pose_to_world_d(p, 0.0f, 0.0f, kTruckRearAxleZ);
}

inline Vec3 truck_rear_axle_world(const VehiclePose& p) {
    return pose_to_world(p, 0.0f, 0.0f, kTruckRearAxleZ);
}

// ---------------------------------------------------------------------------
//  Trailer
// ---------------------------------------------------------------------------

constexpr float kDefaultTrailerLength = 12.6f;  ///< kingpin -> rear end
constexpr float kMinTrailerLength     = 6.0f;
constexpr float kMaxTrailerLength     = 16.5f;
/// Length that is added to the distance between the kingpin and the position
/// the remote driver reported (that position is DERIVED on the sender side and
/// therefore only a coarse length hint).
constexpr float kTrailerBodyLength    = 9.6f;

struct TrailerTransform {
    Vec3   pivot{0.0f, 0.0f, 0.0f};  ///< == the truck's rear axle (float view)
    double pivot_x = 0.0;            ///< full 64-bit precision pivot X
    double pivot_y = 0.0;            ///< full 64-bit precision pivot Y
    double pivot_z = 0.0;            ///< full 64-bit precision pivot Z
    float  yaw_deg = 0.0f;           ///< truck heading + articulation
    float  pitch_deg = 0.0f;
    float  length_m = kDefaultTrailerLength;
    bool   valid = false;
};

/// Computes the trailer placement.
///
///  * the hitch pivot is ALWAYS the truck's rear axle (the truck and the
///    trailer share that single point - the trailer can only rotate around it),
///  * the trailer yaw is the truck heading plus the articulation,
///  * the length comes from the body type of the trailer (a curtain sider is
///    longer than a tipper),
///  * the reported trailer position is only a CONSISTENCY check: it must sit
///    at the kingpin. A position that does not belong to this trailer is
///    ignored (the trailer is still drawn at the physically correct place).
inline TrailerTransform compute_trailer_transform(const VehiclePose& truck,
                                                  float articulation_deg,
                                                  double wire_x, double wire_y, double wire_z,
                                                  bool has_wire,
                                                  float length_m = kDefaultTrailerLength) {
    TrailerTransform t;
    const Vec3d pivot_d = truck_rear_axle_world_d(truck);
    t.pivot_x = pivot_d.x;
    t.pivot_y = pivot_d.y;
    t.pivot_z = pivot_d.z;
    t.pivot = {static_cast<float>(pivot_d.x),
               static_cast<float>(pivot_d.y),
               static_cast<float>(pivot_d.z)};
    t.yaw_deg = wrap_360(truck.yaw_deg + articulation_deg);
    t.pitch_deg = 0.0f;
    t.length_m = (std::max)(kMinTrailerLength, (std::min)(kMaxTrailerLength, length_m));
    t.valid = true;

    if (has_wire && std::isfinite(wire_x) && std::isfinite(wire_y) && std::isfinite(wire_z)) {
        const double dx = wire_x - t.pivot_x;
        const double dz = wire_z - t.pivot_z;

        // The trailer's own forward axis (pitch is ignored for the check).
        const double yr = static_cast<double>(t.yaw_deg) * (3.14159265358979323846 / 180.0);
        const double along = dx * std::sin(yr) - dz * std::cos(yr);   // negative: the origin is behind
        // The origin of the trailer sits at the kingpin, so the distance along
        // the axis must stay small. A larger distance means the reported
        // position belongs to a different vehicle.
        if (along > 6.0 || along < -30.0) {
            t.valid = false;
        }
    }
    return t;
}

/// The pose of the trailer body (its origin is the shared hitch pivot).
inline VehiclePose trailer_pose(const TrailerTransform& t) {
    VehiclePose p;
    const bool has_double_pivot = (t.pivot_x != 0.0 || t.pivot_y != 0.0 || t.pivot_z != 0.0);
    p.x = has_double_pivot ? t.pivot_x : static_cast<double>(t.pivot.x);
    p.y = has_double_pivot ? t.pivot_y : static_cast<double>(t.pivot.y);
    p.z = has_double_pivot ? t.pivot_z : static_cast<double>(t.pivot.z);
    p.yaw_deg = t.yaw_deg;
    p.pitch_deg = t.pitch_deg;
    p.roll_deg = 0.0f;
    return p;
}

// ---------------------------------------------------------------------------
//  Lamps
// ---------------------------------------------------------------------------

/// The lamp roles the renderer can draw.
enum class LampRole : uint8_t {
    None = 0,
    HeadlightLow,
    HeadlightHigh,
    Brake,
    Reverse,
    BlinkerLeft,
    BlinkerRight,
    Parking,
    Beacon
};

/// The decoded lamp state of a remote vehicle. Both bit masks are accepted:
/// the legacy FLAG_* mask and the extended LSTATE_* mask.
struct LampSet {
    bool headlight_low   = false;
    bool headlight_high  = false;
    bool brake           = false;
    bool reverse         = false;
    bool blinker_left    = false;
    bool blinker_right   = false;
    bool parking         = false;
    bool hazard          = false;
    bool beacon          = false;
    bool wipers          = false;
    bool horn            = false;
    bool engine_on       = false;
};

inline LampSet decode_lamps(uint32_t flags, uint32_t light_state) {
    LampSet l;
    l.headlight_low  = (flags & FLAG_LIGHTS_BEAM_LOW)  || (light_state & LSTATE_HEADLIGHT_LOW);
    l.headlight_high = (flags & FLAG_LIGHTS_BEAM_HIGH) || (light_state & LSTATE_HEADLIGHT_HIGH);
    l.brake          = (flags & FLAG_LIGHTS_BRAKE)    || (light_state & LSTATE_BRAKE_LIGHT);
    l.reverse        = (flags & FLAG_LIGHTS_REVERSE)  || (light_state & LSTATE_REVERSE);
    l.blinker_left   = (flags & FLAG_BLINKER_LEFT)     || (light_state & LSTATE_BLINKER_LEFT_TRL);
    l.blinker_right  = (flags & FLAG_BLINKER_RIGHT)    || (light_state & LSTATE_BLINKER_RIGHT_TRL);
    l.parking        = (flags & FLAG_LIGHTS_PARKING)  || (light_state & LSTATE_PARKING);
    l.hazard         = (flags & FLAG_LIGHTS_HAZARD)   || (light_state & LSTATE_HAZARD);
    l.beacon         = (flags & FLAG_LIGHTS_BEACON)   || (light_state & LSTATE_BEACON_ON);
    l.wipers         = (flags & FLAG_WIPERS)          || (light_state & LSTATE_WIPERS);
    l.horn           = (flags & FLAG_HORN)             || (light_state & LSTATE_HORN);
    l.engine_on      = (light_state & LSTATE_ENGINE_ON) != 0;
    return l;
}

/// True when the vehicle shows any lamp at all (used for the LOD).
inline bool has_any_lamp(const LampSet& l) {
    return l.headlight_low || l.headlight_high || l.brake || l.reverse ||
           l.blinker_left || l.blinker_right || l.parking || l.hazard || l.beacon;
}

// ---------------------------------------------------------------------------
//  Wheels
// ---------------------------------------------------------------------------

struct WheelSpec {
    float lx = 0.0f;          ///< wheel centre, vehicle local
    float ly = 0.0f;
    float lz = 0.0f;
    float radius = 0.52f;
    float half_width = 0.17f;
    bool  steerable = false;  ///< the front wheels follow the steering angle
};

/// The world space centre of a wheel hub.
inline Vec3 wheel_hub_world(const VehiclePose& p, const WheelSpec& w) {
    return pose_to_world(p, w.lx, w.ly, w.lz);
}

/// The steering angle rotates the wheel around the vehicle's up axis.
inline void wheel_plane_basis(const VehiclePose& p, float steer_rad,
                               Vec3& up, Vec3& fwd) {
    Vec3 right, u, f;
    pose_basis(p, right, u, f);
    const float cs = std::cos(steer_rad);
    const float ss = std::sin(steer_rad);
    up  = u;
    fwd = f * cs + right * ss;   // positive steer turns the wheel to the right
}

/// A point on the wheel rim.
/// `rim_angle` is measured inside the wheel plane: 0 = the top of the wheel,
/// +pi/2 = the front of the wheel. The angle grows with the travelled
/// distance, so a rolling wheel carries its material points forward.
inline Vec3 wheel_rim_point(const VehiclePose& p, const WheelSpec& w, float steer_rad,
                            float rim_angle) {
    Vec3 up, fwd;
    wheel_plane_basis(p, steer_rad, up, fwd);
    const Vec3 hub = wheel_hub_world(p, w);
    return hub + (up * std::cos(rim_angle) + fwd * std::sin(rim_angle)) * w.radius;
}

/// The rotation angle of the wheel's spoke pattern. The remote driver's
/// `wheel_rotation` is an accumulated angle in radians; it is used as it is
/// (the sign convention of the SCS telemetry could not be verified offline,
/// so the wheel may spin backwards on some game versions).
inline float wheel_spin_angle(float wheel_rotation_rad) { return wheel_rotation_rad; }

/// The steering angle of the front wheels in radians. `steer_angle` is the
/// normalized steering (-1 .. +1) that the remote driver sent.
inline float wheel_steer_angle(float normalized_steer, float max_angle_rad = 0.52f) {
    return normalized_steer * max_angle_rad;
}

// ---------------------------------------------------------------------------
//  Geometry
// ---------------------------------------------------------------------------

enum class FaceKind : uint8_t {
    Body = 0,   ///< painted bodywork
    Glass,      ///< windows
    Wheel,      ///< tyre
    Lamp,       ///< a lamp (emissive, not shaded)
    Beam,       ///< the headlight cone (translucent)
    Detail      ///< bumpers, exhaust, ...
};

struct Face {
    Vec3    v[4];
    int     count = 0;
    float   r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    FaceKind kind = FaceKind::Body;
    LampRole lamp = LampRole::None;
};

struct Line {
    Vec3  a{0.0f, 0.0f, 0.0f};   ///< first end point (world space)
    Vec3  b{0.0f, 0.0f, 0.0f};   ///< second end point (world space)
    float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f;
    float thickness = 1.0f;
};

/// How much of the vehicle is drawn (LOD).
enum class DetailLevel : int {
    Far = 0,     ///< only the body boxes and the lamps
    Medium = 1,  ///< + the wheels (without the spoke pattern)
    Near = 2     ///< + spokes, bumpers, exhaust and the headlight cones
};

struct RenderModel {
    /// 64-bit world-space tile origin (multiples of `kRenderTileSize` = 512 m).
    /// All `Face::v` and `Line::a/b` coordinates are stored relative to this
    /// origin so `float` vertices never suffer quantization jitter at ±150 km.
    /// Near world origin (`|x|,|y|,|z| < 256 m`), origin is `(0, 0, 0)`.
    double origin_x = 0.0;
    double origin_y = 0.0;
    double origin_z = 0.0;

    std::vector<Face> faces;
    std::vector<Line> lines;
    /// Scratch buffers of the depth sort. They keep their capacity between the
    /// frames, so the render path does not allocate once it is warm.
    std::vector<float> depths;
    std::vector<size_t> order;
    std::vector<Face> sorted;

    void clear() {
        origin_x = 0.0;
        origin_y = 0.0;
        origin_z = 0.0;
        faces.clear();
        lines.clear();
    }
};

/// Model-local vertex -> camera space with 64-bit origin subtraction BEFORE
/// adding the small local `Vec3` offset (eliminates ±150 km float32 jitter).
inline CameraSpace to_camera_space(const Camera& cam, const RenderModel& model,
                                   const Vec3& local_v) {
    float sin_h = cam.sin_h;
    float cos_h = cam.cos_h;
    if (!cam.basis_valid) {
        const float rad = cam.heading_deg * kDegToRad;
        sin_h = std::sin(rad);
        cos_h = std::cos(rad);
    }

    const double dx = (model.origin_x - cam.pos_x) + static_cast<double>(local_v.x);
    const double dy = (model.origin_y - cam.pos_y) + static_cast<double>(local_v.y);
    const double dz = (model.origin_z - cam.pos_z) + static_cast<double>(local_v.z);

    CameraSpace cs;
    cs.fwd   = static_cast<float>(dx * sin_h - dz * cos_h);
    cs.right = static_cast<float>(dx * cos_h + dz * sin_h);
    cs.up    = static_cast<float>(dy);
    cs.valid = cs.fwd > 0.0f;
    return cs;
}

/// Model-local vertex -> screen pixel with 64-bit origin subtraction.
inline Projected project_point(const Camera& cam, const RenderModel& model,
                               const Vec3& local_v, float up_offset = 0.0f) {
    const CameraSpace cs = to_camera_space(cam, model, local_v);
    Projected p;
    p.depth = cs.fwd;
    p.valid = cs.valid;
    if (!cs.valid) return p;

    const float up = cs.up + up_offset;
    p.x = cam.center_x + (cs.right / cs.fwd) * cam.fov_scale;
    p.y = cam.center_y - (up / cs.fwd) * cam.fov_scale;
    return p;
}

/// Direction of the (fake) sun used for the face shading.
inline Vec3 sun_direction() { return normalize(Vec3{-0.32f, 0.84f, -0.44f}); }

/// Lambert-ish shading of a face: 0.38 (dark side) .. 1.0 (fully lit).
inline float lambert_shade(const Vec3& normal) {
    const Vec3 l = sun_direction();
    float d = dot(normal, l);
    if (d < 0.0f) d = 0.0f;
    return 0.38f + 0.62f * d;
}

/// Appends a (convex) polygon and shades it. `v` must contain `count`
/// vertices (3 or 4) in winding order (counter clockwise seen from outside).
inline void add_face(RenderModel& out, const Vec3* v, int count,
                     float r, float g, float b, float a,
                     FaceKind kind = FaceKind::Body,
                     LampRole lamp = LampRole::None) {
    if (count < 3) return;
    Face f;
    f.count = (count > 4) ? 4 : count;
    for (int i = 0; i < f.count; ++i) f.v[i] = v[i];

    if (kind == FaceKind::Lamp || kind == FaceKind::Beam) {
        f.r = r; f.g = g; f.b = b; f.a = a;      // emissive, not shaded
    } else {
        const Vec3 n = normalize(cross(v[1] - v[0], v[2] - v[0]));
        const float s = lambert_shade(n);
        f.r = r * s; f.g = g * s; f.b = b * s; f.a = a;
    }
    f.kind = kind;
    f.lamp = lamp;
    out.faces.push_back(f);
}

/// Appends an axis aligned box (in vehicle local space). The bottom face is
/// skipped - it is never visible and would only cost fill rate.
inline void add_box(RenderModel& out, const VehiclePose& p,
                    float x0, float x1, float y0, float y1, float z0, float z1,
                    float r, float g, float b, float a = 1.0f,
                    FaceKind kind = FaceKind::Body) {
    const Vec3 v000 = pose_to_world(p, x0, y0, z0);
    const Vec3 v100 = pose_to_world(p, x1, y0, z0);
    const Vec3 v101 = pose_to_world(p, x1, y1, z0);
    const Vec3 v001 = pose_to_world(p, x0, y1, z0);
    const Vec3 v010 = pose_to_world(p, x0, y0, z1);
    const Vec3 v110 = pose_to_world(p, x1, y0, z1);
    const Vec3 v111 = pose_to_world(p, x1, y1, z1);
    const Vec3 v011 = pose_to_world(p, x0, y1, z1);

    const Vec3 quad[4] = {v000, v100, v101, v001};  // -Z (rear)
    add_face(out, quad, 4, r, g, b, a, kind);
    const Vec3 quad2[4] = {v010, v110, v111, v011};  // +Z (front)
    add_face(out, quad2, 4, r, g, b, a, kind);
    const Vec3 quad3[4] = {v100, v110, v111, v101};  // +X (right)
    add_face(out, quad3, 4, r, g, b, a, kind);
    const Vec3 quad4[4] = {v000, v001, v011, v010};  // -X (left)
    add_face(out, quad4, 4, r, g, b, a, kind);
    const Vec3 quad5[4] = {v001, v101, v111, v011};  // +Y (top)
    add_face(out, quad5, 4, r, g, b, a, kind);
}

/// Appends a flat quad (used for the lamps and the windscreen).
inline void add_quad(RenderModel& out, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d,
                     float r, float g, float bl, float al,
                     FaceKind kind = FaceKind::Body,
                     LampRole lamp = LampRole::None) {
    const Vec3 quad[4] = {a, b, c, d};
    add_face(out, quad, 4, r, g, bl, al, kind, lamp);
}

/// Appends an octagonal prism (vehicle local space, the axis is vertical).
///
/// The tanks and the exhaust stacks of a truck are round - a box would read as
/// a box, and the silhouette of a tank trailer is what tells the driver
/// "that is a tanker".
inline void add_prism(RenderModel& out, const VehiclePose& p,
                      float cx, float cz, float radius,
                      float y0, float y1, int sides,
                      float r, float g, float b, float a = 1.0f,
                      FaceKind kind = FaceKind::Body) {
    if (sides < 3) sides = 3;
    if (sides > 8) sides = 8;

    Vec3 bottom[8];
    Vec3 top[8];
    for (int i = 0; i < sides; ++i) {
        const float angle = (static_cast<float>(i) / sides) * 2.0f * kPi;
        const float ox = cx + std::cos(angle) * radius;
        const float oz = cz + std::sin(angle) * radius;
        bottom[i] = pose_to_world(p, ox, y0, oz);
        top[i] = pose_to_world(p, ox, y1, oz);
    }
    for (int i = 0; i < sides; ++i) {
        const int j = (i + 1) % sides;
        const Vec3 quad[4] = {bottom[i], bottom[j], top[j], top[i]};
        add_face(out, quad, 4, r, g, b, a, kind);
    }
    // The cap (the bottom face is never visible).
    add_face(out, top, sides, r, g, b, a, kind);
}

/// The lamp colours (RGB).
struct LampColor {
    float r, g, b;
};

inline LampColor lamp_color(LampRole role) {
    switch (role) {
        case LampRole::Brake:         return {0.95f, 0.10f, 0.10f};
        case LampRole::Reverse:       return {0.92f, 0.94f, 0.98f};
        case LampRole::BlinkerLeft:
        case LampRole::BlinkerRight:  return {1.00f, 0.62f, 0.05f};
        case LampRole::Beacon:        return {1.00f, 0.55f, 0.03f};
        case LampRole::Parking:       return {1.00f, 0.86f, 0.45f};
        case LampRole::HeadlightHigh: return {1.00f, 0.98f, 0.92f};
        case LampRole::HeadlightLow:
        default:                      return {0.92f, 0.94f, 0.88f};
    }
}

/// A colour of the model.
struct Color {
    float r = 1.0f, g = 1.0f, b = 1.0f;
};

/// How an accessory of a DLC that the local player does NOT own is drawn.
///
/// The remote driver's truck has to look COMPLETE - a grey box where his bull
/// bar should be would break the illusion for everybody. The default is
/// therefore that the part is drawn exactly like the original one; the
/// "honest" mode marks it as a placeholder for the players who want to see
/// which parts they are missing.
enum class StandInStyle : uint8_t {
    LikeTheOriginal = 0,   ///< the part looks like the real one (default)
    Neutral = 1,            ///< the part is drawn in a neutral grey
};

/// The colour of an accessory.
///
/// A stand-in - an accessory whose DLC the local player does NOT own - is
/// drawn like the original part by default: the remote truck has to look
/// complete. In the "honest" mode it is drawn in a neutral grey, so the viewer
/// can see that the part is a placeholder and not the real mesh.
inline Color accessory_color(const Appearance& app, uint32_t bit, Color normal,
                             StandInStyle style = StandInStyle::LikeTheOriginal) {
    if (style != StandInStyle::Neutral) return normal;
    if ((app.stand_in_mask & bit) == 0) return normal;
    return {0.52f, 0.52f, 0.54f};
}

/// Everything the renderer needs to know about a remote vehicle.
struct VehicleVisual {
    VehiclePose pose;
    float  wheel_spin_rad = 0.0f;        ///< accumulated wheel rotation (radians)
    float  normalized_steer = 0.0f;       ///< -1 .. +1
    float  trailer_articulation_deg = 0.0f;
    bool   has_trailer = false;
    double trailer_wire_x = 0.0, trailer_wire_y = 0.0, trailer_wire_z = 0.0;
    bool   has_trailer_wire = false;
    LampSet lamps;
    /// The paint colour of the remote truck (0..1).
    float  paint_r = 0.72f, paint_g = 0.16f, paint_b = 0.13f;
    /// The visible configuration (cabin, chassis, wheels, accessories) that
    /// the owner of the vehicle sent. It decides the shape of the geometry.
    Appearance appearance;
    /// How the accessories of a DLC that is missing locally are drawn.
    StandInStyle stand_in_style = StandInStyle::LikeTheOriginal;
    /// Animated windshield wiper sweep phase (radians, driven by wall clock).
    float  wiper_phase_rad = 0.0f;
};

/// A fixed size set of wheels - the render path must not allocate.
struct WheelSet {
    static constexpr int kMaxWheels = 12;
    WheelSpec items[kMaxWheels];
    int count = 0;

    void clear() { count = 0; }
    void push(const WheelSpec& w) {
        if (count < kMaxWheels) items[count++] = w;
    }
};

/// The wheels of a tractor unit. The number of axles follows the chassis of
/// the remote truck (4x2 = 3 axles, 6x2 = 4, 6x4 = 4, 8x4 = 5).
inline void truck_wheels(const Appearance& app, WheelSet& out) {
    out.clear();
    const float r = 0.52f;
    const float hw = 0.17f;

    // front axle (steerable)
    out.push({-1.02f, r, 1.90f, r, hw, true});
    out.push({ 1.02f, r, 1.90f, r, hw, true});

    const int driven = driven_axles(app.chassis_type);
    const int tag = tag_axles(app.chassis_type);

    // The driven axles sit closest to the fifth wheel.
    for (int i = 0; i < driven; ++i) {
        const float z = -1.45f - static_cast<float>(i) * 1.00f;
        out.push({-1.02f, r, z, r, hw, false});
        out.push({ 1.02f, r, z, r, hw, false});
    }
    // The tag axles are behind them.
    for (int i = 0; i < tag; ++i) {
        const float z = -1.45f - static_cast<float>(driven) * 1.00f - static_cast<float>(i) * 0.95f;
        out.push({-1.02f, r, z, r, hw, false});
        out.push({ 1.02f, r, z, r, hw, false});
    }
}

/// The wheels of the trailer (a bogie with two axles).
inline void trailer_wheels(const TrailerTransform& t, WheelSet& out, uint32_t look = 0) {
    out.clear();
    const float r = 0.51f;
    const float hw = 0.17f;
    // The bogie sits low on some models (a curtain master) and high on others
    // (a tanker, a tipper) - that is what tells them apart.
    const float shift = ((look & kLookLowBogie) != 0) ? 0.55f
                      : (((look & kLookHighBogie) != 0) ? -0.35f : 0.0f);
    const float z1 = -(t.length_m - 3.3f) + shift;
    const float z2 = -(t.length_m - 4.4f) + shift;
    out.push({-1.05f, r, z1, r, hw, false});
    out.push({ 1.05f, r, z1, r, hw, false});
    out.push({-1.05f, r, z2, r, hw, false});
    out.push({ 1.05f, r, z2, r, hw, false});
}

/// The rim style of a wheel type: the number of spokes and their colour.
struct RimStyle {
    int spokes = 4;
    float cr = 0.72f, cg = 0.74f, cb = 0.78f;
    float radius_scale = 0.92f;
};

/// The rim of the remote truck: a steel rim looks different from an alloy
/// rim, and the wheel type of the configuration decides which one it is.
inline RimStyle rim_style(uint8_t wheel_type) {
    RimStyle style;
    switch (wheel_type) {
        case 1:  // alloy rim - five spokes, bright
            style.spokes = 5;
            style.cr = 0.82f; style.cg = 0.84f; style.cb = 0.88f;
            style.radius_scale = 0.90f;
            break;
        case 2:  // chrome rim - many thin spokes
            style.spokes = 8;
            style.cr = 0.90f; style.cg = 0.92f; style.cb = 0.96f;
            style.radius_scale = 0.88f;
            break;
        case 3:  // dark alloy
            style.spokes = 6;
            style.cr = 0.42f; style.cg = 0.43f; style.cb = 0.46f;
            style.radius_scale = 0.90f;
            break;
        default: // the standard steel rim of the tractor unit
            style.spokes = 4;
            style.cr = 0.66f; style.cg = 0.68f; style.cb = 0.72f;
            style.radius_scale = 0.92f;
            break;
    }
    return style;
}

/// Draws a wheel: the tyre as an octagon plus the spoke pattern that makes the
/// rotation visible. The spokes are rotated by the accumulated wheel angle.
inline void add_wheel(RenderModel& out, const VehiclePose& p, const WheelSpec& w,
                      float spin_rad, float steer_rad, DetailLevel detail,
                      const RimStyle& rim = RimStyle{}) {
    Vec3 up, fwd;
    wheel_plane_basis(p, steer_rad, up, fwd);
    const Vec3 hub = wheel_hub_world(p, w);

    // The tyre: an octagon in the wheel plane.
    const int segments = 8;
    Vec3 ring[8];
    for (int i = 0; i < segments; ++i) {
        const float a = (static_cast<float>(i) / segments) * 2.0f * kPi;
        ring[i] = hub + (up * std::cos(a) + fwd * std::sin(a)) * w.radius;
    }
    for (int i = 0; i < segments; ++i) {
        const Vec3 a = ring[i];
        add_face(out, &a, 3, 0.10f, 0.10f, 0.12f, 1.0f, FaceKind::Wheel);
    }

    if (detail == DetailLevel::Near) {
        // The spoke pattern - it rotates with the wheel, so a spinning wheel is
        // visibly spinning and matches the remote driver's wheel angle.
        const float base = wheel_spin_angle(spin_rad);
        const int spokes = rim.spokes > 0 ? rim.spokes : 4;
        for (int i = 0; i < spokes; ++i) {
            const float a = base + static_cast<float>(i) * (2.0f * kPi / spokes);
            const Vec3 tip = hub + (up * std::cos(a) + fwd * std::sin(a)) * (w.radius * rim.radius_scale);
            Line l;
            l.a = hub;
            l.b = tip;
            l.cr = rim.cr; l.cg = rim.cg; l.cb = rim.cb; l.ca = 1.0f;
            l.thickness = 1.6f;
            out.lines.push_back(l);
        }
    }
}

/// Builds the body of a trailer.
///
/// The mod draws the trailers itself, so every family gets its own silhouette:
/// a curtain sider has its side curtains and its roof rail, a tipper has the
/// sloping body, a flatbed has the deck and the headboard, a tanker is round.
/// That is what makes a Krone look like a Krone on a client that does not own
/// the Krone DLC.
inline void add_trailer_body(RenderModel& out, const VehiclePose& tp, TrailerBody body,
                             float len, float tr, float tg, float tb, DetailLevel detail,
                             uint32_t look = 0) {
    // The chassis rails under the body (every trailer has them).
    add_box(out, tp, -1.02f, -0.88f, 0.62f, 1.04f, -len + 0.25f, -0.15f,
            0.24f, 0.25f, 0.27f, 1.0f, FaceKind::Detail);
    add_box(out, tp,  0.88f,  1.02f, 0.62f, 1.04f, -len + 0.25f, -0.15f,
            0.24f, 0.25f, 0.27f, 1.0f, FaceKind::Detail);

    switch (body) {
        case TrailerBody::CurtainSider: {
            // The body with the side curtains and the roof rail.
            add_box(out, tp, -1.28f, 1.28f, 1.04f, 3.28f, -len, -0.10f,
                    tr, tg, tb, 1.0f, FaceKind::Body);
            // The curtains (a slightly darker band on both sides).
            const float curtain = 0.86f;
            add_box(out, tp, -1.30f, -1.27f, 1.12f, 3.24f, -len + 0.12f, -0.22f,
                    tr * curtain, tg * curtain, tb * curtain, 1.0f, FaceKind::Body);
            add_box(out, tp,  1.27f,  1.30f, 1.12f, 3.24f, -len + 0.12f, -0.22f,
                    tr * curtain, tg * curtain, tb * curtain, 1.0f, FaceKind::Body);
            // The roof rail.
            add_box(out, tp, -1.24f, 1.24f, 3.28f, 3.42f, -len + 0.05f, -0.18f,
                    tr * 0.94f, tg * 0.94f, tb * 0.94f, 1.0f, FaceKind::Body);
            // The rear doors (a dark frame at the back).
            add_box(out, tp, -1.26f, 1.26f, 1.06f, 3.26f, -len - 0.03f, -len + 0.01f,
                    tr * 0.72f, tg * 0.72f, tb * 0.72f, 1.0f, FaceKind::Body);

            // ── The details of the model ───────────────────────────────────
            // The ribbed aluminium side of a Krone Profiliner: the vertical
            // ribs are what makes the trailer read as a Krone.
            if ((look & kLookAluminiumSide) != 0 && detail != DetailLevel::Far) {
                const int ribs = 14;
                const float span = len - 1.2f;
                for (int i = 0; i < ribs; ++i) {
                    const float z = -0.30f - static_cast<float>(i) * (span / ribs);
                    add_box(out, tp, -1.315f, -1.298f, 1.18f, 3.20f, z - 0.035f, z + 0.035f,
                            tr * 0.78f, tg * 0.78f, tb * 0.78f, 1.0f, FaceKind::Detail);
                    add_box(out, tp,  1.298f,  1.315f, 1.18f, 3.20f, z - 0.035f, z + 0.035f,
                            tr * 0.78f, tg * 0.78f, tb * 0.78f, 1.0f, FaceKind::Detail);
                }
            }
            // The rounded roof: a lower front section.
            if ((look & kLookRoundedRoof) != 0) {
                add_box(out, tp, -1.20f, 1.20f, 3.30f, 3.46f, -len + 0.20f, -0.90f,
                        tr * 0.90f, tg * 0.90f, tb * 0.90f, 1.0f, FaceKind::Body);
                add_box(out, tp, -1.18f, 1.18f, 3.22f, 3.34f, -0.95f, -0.20f,
                        tr * 0.88f, tg * 0.88f, tb * 0.88f, 1.0f, FaceKind::Body);
            }
            // The twin rear doors of the EBI platform.
            if ((look & kLookTwinDoors) != 0) {
                add_box(out, tp, -0.02f, 0.02f, 1.06f, 3.26f, -len - 0.05f, -len + 0.01f,
                        0.18f, 0.19f, 0.21f, 1.0f, FaceKind::Detail);
            }
            // The corner posts of a box.
            if ((look & kLookBoxCornerPost) != 0 && detail != DetailLevel::Far) {
                for (const float side : { -1.30f, 1.24f }) {
                    for (const float z : { -len + 0.08f, -0.18f }) {
                        add_box(out, tp, side, side + 0.06f, 1.02f, 3.42f, z, z + 0.06f,
                                tr * 0.7f, tg * 0.7f, tb * 0.7f, 1.0f, FaceKind::Detail);
                    }
                }
            }
            break;
        }        case TrailerBody::Box: {
            add_box(out, tp, -1.28f, 1.28f, 1.02f, 3.42f, -len, -0.10f,
                    tr, tg, tb, 1.0f, FaceKind::Body);
            // The roof.
            add_box(out, tp, -1.26f, 1.26f, 3.42f, 3.52f, -len + 0.05f, -0.18f,
                    tr * 0.95f, tg * 0.95f, tb * 0.95f, 1.0f, FaceKind::Body);
            // The rear door frame.
            add_box(out, tp, -1.27f, 1.27f, 1.04f, 3.40f, -len - 0.03f, -len + 0.01f,
                    tr * 0.78f, tg * 0.78f, tb * 0.78f, 1.0f, FaceKind::Body);
            break;
        }
        case TrailerBody::Tipper: {
            // The dump body is high at the front and slopes down at the back.
            const float middle = -len * 0.62f;
            add_box(out, tp, -1.28f, 1.28f, 1.05f, 3.35f, middle, -0.10f,
                    tr, tg, tb, 1.0f, FaceKind::Body);
            add_box(out, tp, -1.28f, 1.28f, 1.05f, 2.45f, -len, middle,
                    tr * 0.94f, tg * 0.94f, tb * 0.94f, 1.0f, FaceKind::Body);
            // The sloping top of the dump body.
            {
                const Vec3 a  = pose_to_world(tp, -1.28f, 3.35f, middle);
                const Vec3 b  = pose_to_world(tp,  1.28f, 3.35f, middle);
                const Vec3 c  = pose_to_world(tp,  1.28f, 2.45f, -len);
                const Vec3 d  = pose_to_world(tp, -1.28f, 2.45f, -len);
                add_quad(out, a, b, c, d, tr * 0.98f, tg * 0.98f, tb * 0.98f, 1.0f,
                         FaceKind::Body);
            }
            break;
        }
        case TrailerBody::Flatbed: {
            // The deck, the headboard and the side stakes.
            add_box(out, tp, -1.30f, 1.30f, 0.92f, 1.18f, -len, -0.10f,
                    tr, tg, tb, 1.0f, FaceKind::Body);
            add_box(out, tp, -1.30f, 1.30f, 1.18f, 2.85f, -0.85f, -0.10f,
                    tr * 0.9f, tg * 0.9f, tb * 0.9f, 1.0f, FaceKind::Body);
            if (detail != DetailLevel::Far) {
                const int stakes = 5;
                for (int i = 0; i < stakes; ++i) {
                    const float z = -0.95f - static_cast<float>(i) * ((len - 1.4f) / stakes);
                    add_box(out, tp, -1.32f, -1.26f, 1.18f, 2.15f, z - 0.05f, z + 0.05f,
                            tr * 0.8f, tg * 0.8f, tb * 0.8f, 1.0f, FaceKind::Detail);
                    add_box(out, tp,  1.26f,  1.32f, 1.18f, 2.15f, z - 0.05f, z + 0.05f,
                            tr * 0.8f, tg * 0.8f, tb * 0.8f, 1.0f, FaceKind::Detail);
                }
            }
            break;
        }
        case TrailerBody::Tank: {
            // A round tank - the shape is what makes it a tanker.
            add_prism(out, tp, 0.0f, -len * 0.5f, 1.16f, 1.12f, 3.22f, 8,
                      tr, tg, tb, 1.0f, FaceKind::Body);
            // The catwalk on top and the hatches.
            add_box(out, tp, -0.34f, 0.34f, 3.22f, 3.32f, -len + 0.9f, -0.9f,
                    0.42f, 0.43f, 0.45f, 1.0f, FaceKind::Detail);
            add_prism(out, tp, 0.0f, -len * 0.5f, 0.30f, 3.20f, 3.36f, 8,
                      0.55f, 0.56f, 0.58f, 1.0f, FaceKind::Detail);
            break;
        }
        case TrailerBody::Container: {
            add_box(out, tp, -1.22f, 1.22f, 1.20f, 3.30f, -len, -0.10f,
                    tr, tg, tb, 1.0f, FaceKind::Body);
            // The corner castings.
            for (int i = 0; i < 4; ++i) {
                const float z = (i < 2) ? -0.18f : -len + 0.08f;
                add_box(out, tp, -1.26f, -1.18f, 1.16f, 1.26f, z, z + 0.10f,
                        0.30f, 0.31f, 0.33f, 1.0f, FaceKind::Detail);
                add_box(out, tp,  1.18f,  1.26f, 1.16f, 1.26f, z, z + 0.10f,
                        0.30f, 0.31f, 0.33f, 1.0f, FaceKind::Detail);
            }
            // The top rails.
            add_box(out, tp, -1.24f, 1.24f, 3.30f, 3.40f, -len + 0.04f, -0.16f,
                    tr * 0.9f, tg * 0.9f, tb * 0.9f, 1.0f, FaceKind::Body);
            break;
        }
        case TrailerBody::CarCarrier: {
            // The lower deck plus the upper deck with the ramp.
            add_box(out, tp, -1.26f, 1.26f, 0.92f, 1.16f, -len, -0.10f,
                    tr, tg, tb, 1.0f, FaceKind::Body);
            add_box(out, tp, -1.26f, 1.26f, 2.55f, 2.78f, -len + 1.4f, -len * 0.48f,
                    tr * 0.92f, tg * 0.92f, tb * 0.92f, 1.0f, FaceKind::Body);
            // The rear ramp.
            {
                const Vec3 a  = pose_to_world(tp, -1.10f, 1.16f, -len * 0.48f);
                const Vec3 b  = pose_to_world(tp,  1.10f, 1.16f, -len * 0.48f);
                const Vec3 c  = pose_to_world(tp,  1.10f, 0.62f, -len);
                const Vec3 d  = pose_to_world(tp, -1.10f, 0.62f, -len);
                add_quad(out, a, b, c, d, tr * 0.88f, tg * 0.88f, tb * 0.88f, 1.0f,
                         FaceKind::Body);
            }
            break;
        }
        case TrailerBody::Lowboy: {
            // A very low bed with a gooseneck in front.
            add_box(out, tp, -1.30f, 1.30f, 0.66f, 0.94f, -len, -1.60f,
                    tr, tg, tb, 1.0f, FaceKind::Body);
            add_box(out, tp, -0.70f, 0.70f, 0.94f, 1.35f, -1.60f, -0.10f,
                    tr * 0.92f, tg * 0.92f, tb * 0.92f, 1.0f, FaceKind::Body);
            break;
        }
        case TrailerBody::Bus: {
            // A passenger bus: a tall body with a window band.
            add_box(out, tp, -1.26f, 1.26f, 0.82f, 3.48f, -len, -0.10f,
                    tr, tg, tb, 1.0f, FaceKind::Body);
            add_box(out, tp, -1.27f, 1.27f, 2.05f, 2.92f, -len + 0.20f, -0.30f,
                    0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
            // The roof hatches.
            add_box(out, tp, -0.55f, 0.55f, 3.48f, 3.58f, -len * 0.6f, -len * 0.35f,
                    tr * 0.92f, tg * 0.92f, tb * 0.92f, 1.0f, FaceKind::Body);
            break;
        }
        default: {
            add_box(out, tp, -1.28f, 1.28f, 1.02f, 3.50f, -len, -0.10f,
                    tr, tg, tb, 1.0f, FaceKind::Body);
            break;
        }
    }

    // The underrun bar at the rear and the mudguards over the wheels.
    add_box(out, tp, -1.18f, 1.18f, 0.48f, 0.62f, -len - 0.10f, -len - 0.02f,
            0.55f, 0.56f, 0.58f, 1.0f, FaceKind::Detail);
    if (detail != DetailLevel::Far) {
        const float wheel_z = -(len - 3.9f);
        add_box(out, tp, -1.24f, -0.86f, 0.52f, 0.66f, wheel_z - 0.65f, wheel_z + 0.65f,
                0.32f, 0.33f, 0.35f, 1.0f, FaceKind::Detail);
        add_box(out, tp,  0.86f,  1.24f, 0.52f, 0.66f, wheel_z - 0.65f, wheel_z + 0.65f,
                0.32f, 0.33f, 0.35f, 1.0f, FaceKind::Detail);
    }
}

/// Builds the body of a coach (the "Coaches" pack).
///
/// A coach is a COMPLETE vehicle - it has no tractor unit and no trailer, so
/// it gets its own silhouette: a tall body with a window band, a sloped
/// windscreen, the roof hatches and the bus wheelbase.
inline void add_bus_body(RenderModel& out, const VehiclePose& p, float r, float g, float b,
                         DetailLevel detail) {
    // The body (11 m long).
    add_box(out, p, -1.28f, 1.28f, 0.62f, 3.42f, -5.60f, 5.40f,
            r, g, b, 1.0f, FaceKind::Body);
    // The window band on both sides.
    add_box(out, p, -1.29f, -1.27f, 1.88f, 2.86f, -5.20f, 5.00f,
            0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    add_box(out, p,  1.27f,  1.29f, 1.88f, 2.86f, -5.20f, 5.00f,
            0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    // The windscreen (sloped back at the top).
    {
        const Vec3 a  = pose_to_world(p, -1.18f, 1.88f, 5.41f);
        const Vec3 b  = pose_to_world(p,  1.18f, 1.88f, 5.41f);
        const Vec3 c  = pose_to_world(p,  1.10f, 2.86f, 5.18f);
        const Vec3 d  = pose_to_world(p, -1.10f, 2.86f, 5.18f);
        add_quad(out, a, b, c, d, 0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    }
    // The rear window.
    add_box(out, p, -1.10f, 1.10f, 1.95f, 2.70f, -5.61f, -5.59f,
            0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    // The roof hatches.
    if (detail != DetailLevel::Far) {
        add_box(out, p, -0.52f, 0.52f, 3.42f, 3.52f, -1.60f, -0.60f,
                r * 0.94f, g * 0.94f, b * 0.94f, 1.0f, FaceKind::Body);
    }
    // The skirt and the bumpers.
    add_box(out, p, -1.30f, 1.30f, 0.34f, 0.66f, -5.62f, -5.50f,
            0.22f, 0.23f, 0.25f, 1.0f, FaceKind::Detail);
    add_box(out, p, -1.30f, 1.30f, 0.34f, 0.66f, 5.40f, 5.52f,
            0.22f, 0.23f, 0.25f, 1.0f, FaceKind::Detail);
    // The mirrors.
    if (detail == DetailLevel::Near) {
        add_box(out, p, -1.48f, -1.30f, 2.10f, 2.42f, 4.90f, 5.10f,
                0.18f, 0.19f, 0.21f, 1.0f, FaceKind::Detail);
        add_box(out, p,  1.30f,  1.48f, 2.10f, 2.42f, 4.90f, 5.10f,
                0.18f, 0.19f, 0.21f, 1.0f, FaceKind::Detail);
    }
}

/// A passenger car is a COMPLETE vehicle too - it has its own silhouette: a
/// low body, a short cabin with a sloped windscreen and small wheels.
inline void add_car_body(RenderModel& out, const VehiclePose& p, float r, float g, float b,
                         DetailLevel detail) {
    // The lower body (4.5 m long).
    add_box(out, p, -0.88f, 0.88f, 0.40f, 1.02f, -2.25f, 2.25f,
            r, g, b, 1.0f, FaceKind::Body);
    // The cabin: shorter, narrower and lower than the body.
    add_box(out, p, -0.80f, 0.80f, 1.02f, 1.46f, -0.90f, 1.05f,
            r, g, b, 1.0f, FaceKind::Body);
    // The window band on both sides.
    add_box(out, p, -0.81f, -0.79f, 1.10f, 1.38f, -0.84f, 0.96f,
            0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    add_box(out, p,  0.79f,  0.81f, 1.10f, 1.38f, -0.84f, 0.96f,
            0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    // The windscreen (sloped back at the top).
    {
        const Vec3 a  = pose_to_world(p, -0.74f, 1.10f, 1.06f);
        const Vec3 b  = pose_to_world(p,  0.74f, 1.10f, 1.06f);
        const Vec3 c  = pose_to_world(p,  0.66f, 1.38f, 0.82f);
        const Vec3 d  = pose_to_world(p, -0.66f, 1.38f, 0.82f);
        add_quad(out, a, b, c, d, 0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    }
    // The rear window.
    add_box(out, p, -0.70f, 0.70f, 1.10f, 1.34f, -0.91f, -0.89f,
            0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    // The bumpers.
    add_box(out, p, -0.90f, 0.90f, 0.34f, 0.62f, -2.28f, -2.18f,
            0.22f, 0.23f, 0.25f, 1.0f, FaceKind::Detail);
    add_box(out, p, -0.90f, 0.90f, 0.34f, 0.62f, 2.18f, 2.28f,
            0.22f, 0.23f, 0.25f, 1.0f, FaceKind::Detail);
    // The mirrors.
    if (detail == DetailLevel::Near) {
        add_box(out, p, -1.06f, -0.90f, 1.14f, 1.32f, 0.82f, 0.96f,
                0.18f, 0.19f, 0.21f, 1.0f, FaceKind::Detail);
        add_box(out, p,  0.90f,  1.06f, 1.14f, 1.32f, 0.82f, 0.96f,
                0.18f, 0.19f, 0.21f, 1.0f, FaceKind::Detail);
    }
}

/// A panel van is a COMPLETE vehicle as well: a tall cargo box with a lower
/// cabin in front of it.
inline void add_van_body(RenderModel& out, const VehiclePose& p, float r, float g, float b,
                         DetailLevel detail) {
    // The cargo box.
    add_box(out, p, -0.98f, 0.98f, 0.45f, 2.28f, -2.70f, 0.55f,
            r, g, b, 1.0f, FaceKind::Body);
    // The cabin: lower than the cargo box, with a sloped windscreen.
    add_box(out, p, -0.94f, 0.94f, 0.45f, 1.92f, 0.55f, 2.25f,
            r, g, b, 1.0f, FaceKind::Body);
    // The side windows of the cabin.
    add_box(out, p, -0.95f, -0.93f, 1.20f, 1.76f, 0.80f, 1.90f,
            0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    add_box(out, p,  0.93f,  0.95f, 1.20f, 1.76f, 0.80f, 1.90f,
            0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    // The windscreen (sloped back at the top).
    {
        const Vec3 a  = pose_to_world(p, -0.88f, 1.20f, 2.26f);
        const Vec3 b  = pose_to_world(p,  0.88f, 1.20f, 2.26f);
        const Vec3 c  = pose_to_world(p,  0.82f, 1.76f, 2.02f);
        const Vec3 d  = pose_to_world(p, -0.82f, 1.76f, 2.02f);
        add_quad(out, a, b, c, d, 0.16f, 0.22f, 0.30f, 0.9f, FaceKind::Glass);
    }
    // The bumpers.
    add_box(out, p, -1.00f, 1.00f, 0.34f, 0.64f, -2.74f, -2.62f,
            0.22f, 0.23f, 0.25f, 1.0f, FaceKind::Detail);
    add_box(out, p, -1.00f, 1.00f, 0.34f, 0.64f, 2.25f, 2.37f,
            0.22f, 0.23f, 0.25f, 1.0f, FaceKind::Detail);
    // The mirrors.
    if (detail == DetailLevel::Near) {
        add_box(out, p, -1.18f, -1.00f, 1.30f, 1.56f, 1.72f, 1.88f,
                0.18f, 0.19f, 0.21f, 1.0f, FaceKind::Detail);
        add_box(out, p,  1.00f,  1.18f, 1.30f, 1.56f, 1.72f, 1.88f,
                0.18f, 0.19f, 0.21f, 1.0f, FaceKind::Detail);
    }
}

/// Appends animated dual windshield wiper blades across the windscreen when
/// `vis.lamps.wipers` is active (`FLAG_WIPERS` / `LSTATE_WIPERS`).
inline void add_windshield_wipers(RenderModel& out, const VehiclePose& p,
                                  float wiper_phase_rad,
                                  float base_y, float front_z,
                                  float pivot_offset_x, float blade_len,
                                  float tilt_z = -0.08f) {
    // Oscillate smoothly in [0.18, 1.38] rad (~10 deg to ~79 deg across glass)
    const float sweep = 0.5f * (1.0f - std::cos(wiper_phase_rad));
    const float angle = 0.18f + sweep * 1.20f;
    const float dx = std::cos(angle) * blade_len;
    const float dy = std::sin(angle) * blade_len;

    const float pivots[2] = { -pivot_offset_x, pivot_offset_x * 0.18f };
    for (int i = 0; i < 2; ++i) {
        const float px = pivots[i];
        Line blade;
        blade.a = pose_to_world(p, px, base_y, front_z);
        blade.b = pose_to_world(p, px + dx, base_y + dy, front_z + tilt_z * (dy / blade_len));
        blade.cr = 0.08f;
        blade.cg = 0.09f;
        blade.cb = 0.11f;
        blade.ca = 0.96f;
        blade.thickness = 2.2f;
        out.lines.push_back(blade);
    }
}

/// Builds the complete 3D model of a remote vehicle (tile-origin-relative space).
inline void build_vehicle_model(const VehicleVisual& vis, DetailLevel detail, RenderModel& out) {
    out.clear();

    // Snap the 64-bit model origin to a 512 m world tile so all generated float
    // vertices stay within ±256 m of origin (< 0.03 mm precision across ±150 km).
    out.origin_x = std::round(vis.pose.x / kRenderTileSize) * kRenderTileSize;
    out.origin_y = std::round(vis.pose.y / kRenderTileSize) * kRenderTileSize;
    out.origin_z = std::round(vis.pose.z / kRenderTileSize) * kRenderTileSize;

    VehiclePose p = vis.pose;
    p.x -= out.origin_x;
    p.y -= out.origin_y;
    p.z -= out.origin_z;
    const Appearance& app = vis.appearance;

    // ── The paint ─────────────────────────────────────────────────────────
    // A metallic paint reflects more light, a two tone paint carries a
    // contrasting stripe along the lower body.
    const bool metallic = (app.paint_type == 2) || (app.paint_style == PaintStyle::Metallic);
    const bool two_tone = (app.paint_type == 1) || (app.paint_style == PaintStyle::TwoTone);
    float pr = vis.paint_r, pg = vis.paint_g, pb = vis.paint_b;
    if (metallic) {
        pr = (std::min)(1.0f, pr * 1.18f + 0.05f);
        pg = (std::min)(1.0f, pg * 1.18f + 0.05f);
        pb = (std::min)(1.0f, pb * 1.18f + 0.05f);
    }

    // ── A coach (the "Coaches" pack) is a COMPLETE vehicle ───────────────
    if (app.vehicle_kind == VehicleKind::Bus) {
        add_bus_body(out, p, pr, pg, pb, detail);

        const LampSet& bus_lamps = vis.lamps;
        if (bus_lamps.headlight_low || bus_lamps.headlight_high) {
            const float alpha = bus_lamps.headlight_high ? 1.0f : 0.85f;
            for (const float side : { -1.00f, 0.74f }) {
                const Vec3 a  = pose_to_world(p, side,        0.78f, 5.42f);
                const Vec3 b  = pose_to_world(p, side + 0.26f, 0.78f, 5.42f);
                const Vec3 c  = pose_to_world(p, side + 0.26f, 1.00f, 5.42f);
                const Vec3 d  = pose_to_world(p, side,        1.00f, 5.42f);
                add_quad(out, a, b, c, d, 0.92f, 0.94f, 0.88f, alpha,
                         FaceKind::Lamp, LampRole::HeadlightLow);
            }
        }
        if (bus_lamps.brake || bus_lamps.reverse) {
            const LampColor tail = bus_lamps.brake ? lamp_color(LampRole::Brake)
                                                    : lamp_color(LampRole::Reverse);
            for (const float side : { -0.98f, 0.72f }) {
                const Vec3 a  = pose_to_world(p, side,        0.80f, -5.62f);
                const Vec3 b  = pose_to_world(p, side + 0.26f, 0.80f, -5.62f);
                const Vec3 c  = pose_to_world(p, side + 0.26f, 1.06f, -5.62f);
                const Vec3 d  = pose_to_world(p, side,        1.06f, -5.62f);
                add_quad(out, a, b, c, d, tail.r, tail.g, tail.b, 1.0f,
                         FaceKind::Lamp, bus_lamps.brake ? LampRole::Brake : LampRole::Reverse);
            }
        }

        if (detail != DetailLevel::Far) {
            static WheelSet bus_wheels;      // reused, the render path must not allocate
            bus_wheels.clear();
            const float wheel_r = 0.52f;
            const float half_w = 0.17f;
            bus_wheels.push({-1.16f, wheel_r,  3.60f, wheel_r, half_w, true});
            bus_wheels.push({ 1.16f, wheel_r,  3.60f, wheel_r, half_w, true});
            bus_wheels.push({-1.16f, wheel_r, -3.10f, wheel_r, half_w, false});
            bus_wheels.push({ 1.16f, wheel_r, -3.10f, wheel_r, half_w, false});
            const RimStyle rim = rim_style(app.wheel_type);
            const float steer = wheel_steer_angle(vis.normalized_steer);
            for (int i = 0; i < bus_wheels.count; ++i) {
                const WheelSpec& w = bus_wheels.items[i];
                add_wheel(out, p, w, vis.wheel_spin_rad, w.steerable ? steer : 0.0f, detail, rim);
            }
        }
        return;
    }

    // ── A passenger car / a panel van ─────────────────────────────────────
    // Both are complete vehicles with their own silhouette. They are used for
    // the AI traffic of the server (the server owns the traffic, the mod draws
    // it - the native traffic of the game is switched off).
    if (app.vehicle_kind == VehicleKind::Car || app.vehicle_kind == VehicleKind::Van) {
        const bool van = (app.vehicle_kind == VehicleKind::Van);
        if (van) {
            add_van_body(out, p, pr, pg, pb, detail);
        } else {
            add_car_body(out, p, pr, pg, pb, detail);
        }

        // The lamps.
        if (vis.lamps.headlight_low || vis.lamps.headlight_high) {
            const float alpha = vis.lamps.headlight_high ? 1.0f : 0.85f;
            const float lamp_y = van ? 0.78f : 0.62f;
            const float lamp_z = van ? 2.30f : 2.22f;
            for (const float side : { -0.62f, 0.36f }) {
                const Vec3 a = pose_to_world(p, side,        lamp_y, lamp_z);
                const Vec3 b = pose_to_world(p, side + 0.26f, lamp_y, lamp_z);
                const Vec3 c = pose_to_world(p, side + 0.26f, lamp_y + 0.20f, lamp_z);
                const Vec3 d = pose_to_world(p, side,        lamp_y + 0.20f, lamp_z);
                add_quad(out, a, b, c, d, 1.0f, 0.95f, 0.75f, alpha,
                         FaceKind::Lamp,
                         vis.lamps.headlight_high ? LampRole::HeadlightHigh : LampRole::HeadlightLow);
            }
        }
        if (vis.lamps.brake) {
            const float lamp_y = van ? 0.80f : 0.62f;
            const float lamp_z = van ? -2.74f : -2.22f;
            for (const float side : { -0.66f, 0.40f }) {
                const Vec3 a = pose_to_world(p, side,        lamp_y, lamp_z);
                const Vec3 b = pose_to_world(p, side + 0.26f, lamp_y, lamp_z);
                const Vec3 c = pose_to_world(p, side + 0.26f, lamp_y + 0.22f, lamp_z);
                const Vec3 d = pose_to_world(p, side,        lamp_y + 0.22f, lamp_z);
                add_quad(out, a, b, c, d, 1.0f, 0.20f, 0.12f, 0.9f,
                         FaceKind::Lamp, LampRole::Brake);
            }
        }

        // The wheels.
        if (detail != DetailLevel::Far) {
            static WheelSet small_wheels;   // reused, the render path must not allocate
            small_wheels.clear();
            const float wheel_r = van ? 0.38f : 0.33f;
            const float half_w = van ? 0.15f : 0.13f;
            const float front_z = van ? 1.55f : 1.42f;
            const float rear_z  = van ? -1.62f : -1.45f;
            const float track = van ? 0.88f : 0.80f;
            small_wheels.push({-track, wheel_r, front_z, wheel_r, half_w, true});
            small_wheels.push({ track, wheel_r, front_z, wheel_r, half_w, true});
            small_wheels.push({-track, wheel_r, rear_z,  wheel_r, half_w, false});
            small_wheels.push({ track, wheel_r, rear_z,  wheel_r, half_w, false});
            const RimStyle rim = rim_style(app.wheel_type);
            const float steer = wheel_steer_angle(vis.normalized_steer);
            for (int i = 0; i < small_wheels.count; ++i) {
                const WheelSpec& w = small_wheels.items[i];
                add_wheel(out, p, w, vis.wheel_spin_rad, w.steerable ? steer : 0.0f, detail, rim);
            }
        }
        return;
    }

    // ── Chassis ───────────────────────────────────────────────────────────
    // The length of the chassis follows the number of axles.
    float chassis_rear = -2.60f;
    switch (app.chassis_type) {
        case 1: chassis_rear = -2.80f; break;   // 6x2
        case 2: chassis_rear = -3.00f; break;   // 6x4
        case 3: chassis_rear = -4.30f; break;   // 8x4
        default: break;                         // 4x2
    }
    add_box(out, p, -1.05f, 1.05f, 0.62f, 1.12f, chassis_rear, 2.55f,
            0.17f, 0.18f, 0.20f, 1.0f, FaceKind::Body);

    // The coupling plate (fifth wheel) of a tractor unit.
    if (app.fifth_wheel) {
        add_box(out, p, -0.55f, 0.55f, 1.12f, 1.26f, -2.20f, -1.20f,
                0.30f, 0.30f, 0.33f, 1.0f, FaceKind::Detail);
    }

    // ── Cab ───────────────────────────────────────────────────────────────
    // The roof height is the cabin variant of the remote truck: a topline cab
    // is more than half a metre taller than a normal one.
    const float roof = cab_roof_height(app.cabin_type);
    add_box(out, p, -1.24f, 1.24f, 1.12f, roof, 0.30f, 2.52f,
            pr, pg, pb, 1.0f, FaceKind::Body);

    // ── Windscreen ────────────────────────────────────────────────────────
    {
        const float ws_top = roof - 0.14f;
        const Vec3 a  = pose_to_world(p, -1.10f, 2.05f, 2.53f);
        const Vec3 b  = pose_to_world(p,  1.10f, 2.05f, 2.53f);
        const Vec3 c  = pose_to_world(p,  1.02f, ws_top, 2.40f);
        const Vec3 d  = pose_to_world(p, -1.02f, ws_top, 2.40f);
        add_quad(out, a, b, c, d, 0.16f, 0.22f, 0.30f, 0.85f, FaceKind::Glass);

        if (vis.lamps.wipers && detail != DetailLevel::Far) {
            add_windshield_wipers(out, p, vis.wiper_phase_rad, 2.07f, 2.55f, 0.72f, 0.72f, -0.10f);
        }
    }

    // ── The roof deflector of a highline / topline cab ────────────────────
    if (app.roof_deflector) {
        add_box(out, p, -1.20f, 1.20f, roof, roof + 0.32f, 0.40f, 1.80f,
                pr, pg, pb, 1.0f, FaceKind::Body);
    }

    // ── The side fairings of a topline cab ────────────────────────────────
    if (app.side_fairing) {
        add_box(out, p, -1.31f, -1.23f, 1.20f, roof - 0.40f, 0.35f, 2.45f,
                pr, pg, pb, 1.0f, FaceKind::Body);
        add_box(out, p,  1.23f,  1.31f, 1.20f, roof - 0.40f, 0.35f, 2.45f,
                pr, pg, pb, 1.0f, FaceKind::Body);
    }

    // ── The sun visor above the windscreen ────────────────────────────────
    if (app.sun_visor) {
        const Color c = accessory_color(app, kAccSunVisor, {0.10f, 0.10f, 0.12f}, vis.stand_in_style);
        add_box(out, p, -1.16f, 1.16f, roof - 0.18f, roof - 0.04f, 2.32f, 2.58f,
                c.r, c.g, c.b, 1.0f, FaceKind::Detail);
    }

    // ── The paint job ─────────────────────────────────────────────────────
    // A paint job pack is often not a single colour but a picture ("street
    // art", "dragon", "vikings", "christmas", ...). The style decides what is
    // drawn on the body.
    if (app.paint_style == PaintStyle::TwoTone) {
        // A stripe along the lower body.
        const float sr = (std::min)(1.0f, pr * 0.30f + 0.06f);
        const float sg = (std::min)(1.0f, pg * 0.30f + 0.06f);
        const float sb = (std::min)(1.0f, pb * 0.30f + 0.06f);
        add_box(out, p, -1.248f, 1.248f, 1.28f, 1.54f, 0.32f, 2.50f,
                sr, sg, sb, 1.0f, FaceKind::Body);
    } else if (app.paint_style == PaintStyle::Graphic) {
        // A picture: a bright area on the side of the cab and a band along
        // the chassis. The contrast is what makes the paint job readable.
        const float brightness = (pr + pg + pb) / 3.0f;
        const float gr = (std::max)(0.12f, brightness * 1.9f);
        const float gg = (std::max)(0.12f, brightness * 1.9f);
        const float gb = (std::max)(0.12f, brightness * 1.9f);
        add_box(out, p, -1.255f, -1.242f, 1.42f, 3.22f, 0.50f, 2.44f,
                gr, gg, gb, 1.0f, FaceKind::Body);
        add_box(out, p,  1.242f,  1.255f, 1.42f, 3.22f, 0.50f, 2.44f,
                gr, gg, gb, 1.0f, FaceKind::Body);
        add_box(out, p, -1.075f, -1.062f, 0.72f, 1.02f, chassis_rear + 0.20f, 1.90f,
                gr, gg, gb, 1.0f, FaceKind::Body);
        add_box(out, p,  1.062f,  1.075f, 0.72f, 1.02f, chassis_rear + 0.20f, 1.90f,
                gr, gg, gb, 1.0f, FaceKind::Body);
    }

    if (detail == DetailLevel::Near) {
        // ── Front bumper + exhaust stack ──────────────────────────────────
        add_box(out, p, -1.26f, 1.26f, 0.40f, 0.95f, 2.52f, 2.78f,
                0.22f, 0.23f, 0.25f, 1.0f, FaceKind::Detail);

        // ── The chrome grille ─────────────────────────────────────────────
        if (app.chrome_grille) {
            const Color c = accessory_color(app, kAccChromeGrille, {0.78f, 0.80f, 0.84f}, vis.stand_in_style);
            add_box(out, p, -0.95f, 0.95f, 1.00f, 1.88f, 2.50f, 2.56f,
                    c.r, c.g, c.b, 1.0f, FaceKind::Detail);
        }

        // ── The bull bar in front of the bumper ───────────────────────────
        if (app.bull_bar) {
            const Color c = accessory_color(app, kAccBullBar, {0.34f, 0.35f, 0.38f}, vis.stand_in_style);
            // The horizontal bar.
            add_box(out, p, -1.24f, 1.24f, 0.55f, 0.92f, 2.80f, 2.94f,
                    c.r, c.g, c.b, 1.0f, FaceKind::Detail);
            // The two uprights with the tow hooks.
            add_box(out, p, -1.12f, -1.00f, 0.60f, 1.62f, 2.82f, 2.92f,
                    c.r, c.g, c.b, 1.0f, FaceKind::Detail);
            add_box(out, p,  1.00f,  1.12f, 0.60f, 1.62f, 2.82f, 2.92f,
                    c.r, c.g, c.b, 1.0f, FaceKind::Detail);
            add_box(out, p, -0.62f, -0.40f, 0.55f, 0.80f, 2.78f, 2.96f,
                    c.r * 1.2f, c.g * 1.2f, c.b * 1.2f, 1.0f, FaceKind::Detail);
            add_box(out, p,  0.40f,  0.62f, 0.55f, 0.80f, 2.78f, 2.96f,
                    c.r * 1.2f, c.g * 1.2f, c.b * 1.2f, 1.0f, FaceKind::Detail);
        }

        // ── The exhaust stack behind the cab ──────────────────────────────
        if (app.exhaust_stack) {
            // A round stack - it is the detail that tells the truck apart.
            const Color c = accessory_color(app, kAccExhaustStack, {0.55f, 0.56f, 0.58f}, vis.stand_in_style);
            add_prism(out, p, 1.21f, 0.66f, 0.09f, 1.20f, roof - 0.40f, 8,
                      c.r, c.g, c.b, 1.0f, FaceKind::Detail);
        }

        // ── The side skirts ───────────────────────────────────────────────
        if (app.side_skirt) {
            const Color c = accessory_color(app, kAccSideSkirt, {0.20f, 0.21f, 0.23f}, vis.stand_in_style);
            add_box(out, p, -1.17f, -1.07f, 0.52f, 0.96f, chassis_rear + 0.35f, 0.35f,
                    c.r, c.g, c.b, 1.0f, FaceKind::Detail);
            add_box(out, p,  1.07f,  1.17f, 0.52f, 0.96f, chassis_rear + 0.35f, 0.35f,
                    c.r, c.g, c.b, 1.0f, FaceKind::Detail);
        }

        // ── The mud flaps behind the rear wheels ──────────────────────────
        if (app.mud_flap) {
            const Color c = accessory_color(app, kAccMudFlap, {0.08f, 0.08f, 0.09f}, vis.stand_in_style);
            const float z = chassis_rear + 0.12f;
            add_box(out, p, -1.10f, -0.86f, 0.05f, 0.60f, z - 0.05f, z + 0.03f,
                    c.r, c.g, c.b, 1.0f, FaceKind::Detail);
            add_box(out, p,  0.86f,  1.10f, 0.05f, 0.60f, z - 0.05f, z + 0.03f,
                    c.r, c.g, c.b, 1.0f, FaceKind::Detail);
        }

        // ── The toolbox and the fuel tank ─────────────────────────────────
        if (app.toolbox) {
            const Color c = accessory_color(app, kAccToolbox, {0.28f, 0.29f, 0.31f}, vis.stand_in_style);
            add_box(out, p, -1.23f, -1.07f, 1.00f, 1.34f, -1.15f, 0.05f,
                    c.r, c.g, c.b, 1.0f, FaceKind::Detail);
        }
        if (app.fuel_tank) {
            const Color c = accessory_color(app, kAccFuelTank, {0.62f, 0.63f, 0.66f}, vis.stand_in_style);
            add_box(out, p, 1.06f, 1.25f, 0.70f, 1.20f, -1.35f, 0.00f,
                    c.r, c.g, c.b, 1.0f, FaceKind::Detail);
        }
    }

    // ── The light bar on the cab roof ─────────────────────────────────────
    if (app.roof_light_bar) {
        const bool stand_in = (vis.stand_in_style == StandInStyle::Neutral) &&
                             (app.stand_in_mask & kAccRoofLightBar) != 0;
        const float bar_y = roof + (app.roof_deflector ? 0.34f : 0.02f);
        const Color c = accessory_color(app, kAccRoofLightBar, {0.14f, 0.14f, 0.16f}, vis.stand_in_style);
        add_box(out, p, -0.72f, 0.72f, bar_y, bar_y + 0.18f, 0.65f, 1.32f,
                c.r, c.g, c.b, 1.0f, FaceKind::Detail);
        // The four lamps of the bar (always lit, they are not a head light).
        const float lamp = stand_in ? 0.35f : 0.95f;
        for (int i = 0; i < 4; ++i) {
            const float x = -0.58f + static_cast<float>(i) * 0.38f;
            const Vec3 a  = pose_to_world(p, x,         bar_y + 0.03f, 1.31f);
            const Vec3 b  = pose_to_world(p, x + 0.26f, bar_y + 0.03f, 1.31f);
            const Vec3 c2 = pose_to_world(p, x + 0.26f, bar_y + 0.16f, 1.31f);
            const Vec3 d  = pose_to_world(p, x,         bar_y + 0.16f, 1.31f);
            add_quad(out, a, b, c2, d, lamp, lamp * 0.96f, lamp * 0.82f, lamp,
                     FaceKind::Lamp, LampRole::None);
        }
    }

    const LampSet& L = vis.lamps;
    auto add_lamp_quad = [&](float lx, float ly, float lz, LampRole role, float alpha) {
        const LampColor c = lamp_color(role);
        const Vec3 a  = pose_to_world(p, lx,        ly,        lz);
        const Vec3 b  = pose_to_world(p, lx + 0.26f, ly,        lz);
        const Vec3 cc = pose_to_world(p, lx + 0.26f, ly + 0.22f, lz);
        const Vec3 d  = pose_to_world(p, lx,        ly + 0.22f, lz);
        add_quad(out, a, b, cc, d, c.r, c.g, c.b, alpha, FaceKind::Lamp, role);
    };

    // ── Head lights ───────────────────────────────────────────────────────
    if (L.headlight_low || L.headlight_high) {
        const float alpha = L.headlight_high ? 1.0f : 0.85f;
        add_lamp_quad(-0.96f, 0.98f, 2.53f, LampRole::HeadlightLow, alpha);
        add_lamp_quad( 0.70f, 0.98f, 2.53f, LampRole::HeadlightLow, alpha);
    }
    if (L.headlight_high) {
        add_lamp_quad(-0.96f, 1.26f, 2.53f, LampRole::HeadlightHigh, 1.0f);
        add_lamp_quad( 0.70f, 1.26f, 2.53f, LampRole::HeadlightHigh, 1.0f);
    }
    if (L.blinker_left) {
        add_lamp_quad(-1.24f, 1.10f, 2.40f, LampRole::BlinkerLeft, 1.0f);
    }
    if (L.blinker_right) {
        add_lamp_quad( 0.98f, 1.10f, 2.40f, LampRole::BlinkerRight, 1.0f);
    }
    if (L.parking) {
        add_lamp_quad(-1.24f, 0.98f, 2.46f, LampRole::Parking, 0.9f);
        add_lamp_quad( 0.98f, 0.98f, 2.46f, LampRole::Parking, 0.9f);
    }
    // ── Tail lights (brake / reverse) ─────────────────────────────────────
    if (L.brake) {
        add_lamp_quad(-0.90f, 1.00f, chassis_rear - 0.01f, LampRole::Brake, 1.0f);
        add_lamp_quad( 0.64f, 1.00f, chassis_rear - 0.01f, LampRole::Brake, 1.0f);
    }
    if (L.reverse) {
        add_lamp_quad(-0.90f, 1.24f, chassis_rear - 0.01f, LampRole::Reverse, 1.0f);
        add_lamp_quad( 0.64f, 1.24f, chassis_rear - 0.01f, LampRole::Reverse, 1.0f);
    }
    // ── Beacon on the cab roof ────────────────────────────────────────────
    if (L.beacon) {
        const LampColor c = lamp_color(LampRole::Beacon);
        const float by = roof + 0.04f;
        const Vec3 a  = pose_to_world(p, -0.55f, by, 0.95f);
        const Vec3 b  = pose_to_world(p,  0.55f, by, 0.95f);
        const Vec3 cc = pose_to_world(p,  0.55f, by + 0.15f, 1.55f);
        const Vec3 d  = pose_to_world(p, -0.55f, by + 0.15f, 1.55f);
        add_quad(out, a, b, cc, d, c.r, c.g, c.b, 1.0f, FaceKind::Lamp, LampRole::Beacon);
    }

    // ── The head light cone (only in the near LOD) ────────────────────────
    if (detail == DetailLevel::Near && (L.headlight_low || L.headlight_high)) {
        const Vec3 origin = pose_to_world(p, 0.0f, 1.05f, 2.55f);
        const Vec3 tip_l  = pose_to_world(p, -3.2f, 0.10f, 17.0f);
        const Vec3 tip_r  = pose_to_world(p,  3.2f, 0.10f, 17.0f);
        const Vec3 mid    = pose_to_world(p,  0.0f, 1.15f, 17.0f);
        const Vec3 tri_a[3] = {origin, tip_l, mid};
        const Vec3 tri_b[3] = {origin, mid, tip_r};
        add_face(out, tri_a, 3, 1.0f, 0.96f, 0.80f, 0.10f, FaceKind::Beam);
        add_face(out, tri_b, 3, 1.0f, 0.96f, 0.80f, 0.10f, FaceKind::Beam);
    }

    // ── Wheels ────────────────────────────────────────────────────────────
    if (detail != DetailLevel::Far) {
        static WheelSet wheels;           // reused, the render path must not allocate
        truck_wheels(app, wheels);
        const RimStyle rim = rim_style(app.wheel_type);
        const float steer = wheel_steer_angle(vis.normalized_steer);
        for (int i = 0; i < wheels.count; ++i) {
            const WheelSpec& w = wheels.items[i];
            add_wheel(out, p, w, vis.wheel_spin_rad, w.steerable ? steer : 0.0f, detail, rim);
        }
    }

    // ── Trailer ───────────────────────────────────────────────────────────
    if (vis.has_trailer) {
        const TrailerTransform t = compute_trailer_transform(
            p, vis.trailer_articulation_deg,
            vis.trailer_wire_x - out.origin_x,
            vis.trailer_wire_y - out.origin_y,
            vis.trailer_wire_z - out.origin_z,
            vis.has_trailer_wire,
            trailer_body_length(app.trailer_body));

        const VehiclePose tp = trailer_pose(t);
        const float len = t.length_m;
        const TrailerBody body = app.trailer_body;

        // The colour of the trailer body.
        float tr = 0.74f, tg = 0.75f, tb = 0.77f;
        switch (body) {
            case TrailerBody::Box:       tr = 0.86f; tg = 0.87f; tb = 0.89f; break;
            case TrailerBody::Container: tr = 0.26f; tg = 0.46f; tb = 0.62f; break;
            case TrailerBody::CarCarrier:tr = 0.40f; tg = 0.42f; tb = 0.45f; break;
            case TrailerBody::Tank:      tr = 0.82f; tg = 0.83f; tb = 0.85f; break;
            case TrailerBody::Bus:       tr = 0.88f; tg = 0.88f; tb = 0.86f; break;
            case TrailerBody::Flatbed:   tr = 0.52f; tg = 0.48f; tb = 0.42f; break;
            case TrailerBody::Tipper:    tr = 0.64f; tg = 0.40f; tb = 0.28f; break;
            case TrailerBody::Lowboy:    tr = 0.46f; tg = 0.47f; tb = 0.49f; break;
            default: break;
        }

        switch (body) {
            default: {
                // The complete model of the family (curtain sider, box, tank,
                // tipper, flatbed, container, car carrier, lowboy, bus).
                add_trailer_body(out, tp, body, len, tr, tg, tb, detail, app.trailer_look);
                break;
            }
        }

        if (detail != DetailLevel::Far) {
            static WheelSet twheels;        // reused, the render path must not allocate
            trailer_wheels(t, twheels, app.trailer_look);
            const RimStyle rim = rim_style(app.wheel_type);
            for (int i = 0; i < twheels.count; ++i) {
                const WheelSpec& w = twheels.items[i];
                add_wheel(out, tp, w, vis.wheel_spin_rad, 0.0f, detail, rim);
            }
        }

        // The trailer lamps: the trailer blinkers use the extended LSTATE bits,
        // the brake lamps the normal ones.
        auto add_trailer_lamp = [&](float lx, float ly, float lz, LampRole role, float alpha) {
            const LampColor c = lamp_color(role);
            const Vec3 a  = pose_to_world(tp, lx,        ly,        lz);
            const Vec3 b  = pose_to_world(tp, lx + 0.24f, ly,        lz);
            const Vec3 cc = pose_to_world(tp, lx + 0.24f, ly + 0.24f, lz);
            const Vec3 d  = pose_to_world(tp, lx,        ly + 0.24f, lz);
            add_quad(out, a, b, cc, d, c.r, c.g, c.b, alpha, FaceKind::Lamp, role);
        };
        if (L.brake) {
            add_trailer_lamp(-0.96f, 1.10f, -len - 0.01f, LampRole::Brake, 1.0f);
            add_trailer_lamp( 0.72f, 1.10f, -len - 0.01f, LampRole::Brake, 1.0f);
        }
        if (L.reverse) {
            add_trailer_lamp(-0.96f, 1.36f, -len - 0.01f, LampRole::Reverse, 1.0f);
            add_trailer_lamp( 0.72f, 1.36f, -len - 0.01f, LampRole::Reverse, 1.0f);
        }
        if (L.blinker_left) {
            add_trailer_lamp(-1.28f, 1.10f, -len - 0.01f, LampRole::BlinkerLeft, 1.0f);
        }
        if (L.blinker_right) {
            add_trailer_lamp( 1.04f, 1.10f, -len - 0.01f, LampRole::BlinkerRight, 1.0f);
        }
    }
}

/// Painter's algorithm: the faces are drawn from the far away one to the near
/// one so that the closer vehicle overlaps the farther one.
inline void sort_faces_by_depth(RenderModel& model, const Camera& cam) {
    const size_t count = model.faces.size();
    model.depths.resize(count);
    model.order.resize(count);
    model.sorted.resize(count);

    for (size_t i = 0; i < count; ++i) {
        const Face& f = model.faces[i];
        float sum = 0.0f;
        for (int v = 0; v < f.count; ++v) {
            sum += to_camera_space(cam, model, f.v[v]).fwd;
        }
        model.depths[i] = sum / static_cast<float>(f.count);
        model.order[i] = i;
    }
    std::stable_sort(model.order.begin(), model.order.end(),
                     [&](size_t a, size_t b) {
                         return model.depths[a] > model.depths[b];   // far first
                     });

    for (size_t i = 0; i < count; ++i) model.sorted[i] = model.faces[model.order[i]];
    model.faces.swap(model.sorted);
}

/// The horizontal distance between two world points.
inline float horizontal_distance(double ax, double az, double bx, double bz) {
    const double dx = ax - bx;
    const double dz = az - bz;
    return static_cast<float>(std::sqrt(dx * dx + dz * dz));
}

} // namespace vrm
} // namespace TruckRoad

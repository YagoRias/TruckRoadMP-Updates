// Standalone verification & unit tests for HAT 2 (Real Prism3D Active Camera Matrix).
//
// Tests:
//   1. Unique (count == 1) dynamic signature resolution on REAL eurotrucks2.exe (1.62.3.3s)
//      and amtrucks.exe (1.62.2.2s) with ZERO hardcoded VAs or offsets.
//   2. Synthetic Prism3D memory chain read (`read_active_camera`): standard camera slots
//      (Cam 0..8), override camera stack (photo mode / cutscene), fallback projection build,
//      and null/corrupt pointer safety.
//   3. Camera-relative large-world coordinate precision (X=50000, Z=-40000) with zero jitter.
//   4. 4x4 View / Projection / ViewProjection rotation tests (0/90/180/270 deg yaw + pitch + roll).
//   5. Strict near-plane rejection (`z_cam <= 0.5f`), near-plane segment clipping, and
//      3D convex polygon Sutherland-Hodgman clipping (zero black lines / stretched polygons).
//   6. Cam 2 360-degree orbit lock test for a remote player 74 m away.
//
// Build & run:
//   g++ -std=c++17 -O2 -I client/include -o tools/test_camera_probe.exe tools/test_camera_probe.cpp

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "camera_probe.hpp"

using namespace TruckRoad;
using namespace TruckRoad::camera;
using namespace TruckRoad::vrm;

static int g_checks = 0;
static int g_failed = 0;

static void check(bool condition, const char* what) {
    ++g_checks;
    if (!condition) {
        ++g_failed;
        printf("  [FAIL] %s\n", what);
    }
}

static bool nearly(double a, double b, double eps = 1e-3) {
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

static Quat qmul(const Quat& a, const Quat& b) {
    return {
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w
    };
}

static Quat axis_angle_quat(float ax, float ay, float az, float angle_deg) {
    const float len = std::sqrt(ax * ax + ay * ay + az * az);
    const float half = angle_deg * 0.5f * kDegToRad;
    const float s = std::sin(half) / len;
    return {std::cos(half), ax * s, ay * s, az * s};
}

/// Builds a camera-to-world quaternion looking from `eye` toward `target` with world-up `(0,1,0)`.
static Quat look_at_quat(double ex, double ey, double ez,
                         double tx, double ty, double tz) {
    const Vec3 fwd = normalize({
        static_cast<float>(tx - ex),
        static_cast<float>(ty - ey),
        static_cast<float>(tz - ez)
    });
    const Vec3 back = {-fwd.x, -fwd.y, -fwd.z};
    const Vec3 world_up{0.0f, 1.0f, 0.0f};
    const Vec3 right = normalize(cross(fwd, world_up));
    const Vec3 up = cross(right, fwd);

    // Rotation matrix R has columns (right, up, back)
    const float m00 = right.x, m01 = up.x, m02 = back.x;
    const float m10 = right.y, m11 = up.y, m12 = back.y;
    const float m20 = right.z, m21 = up.z, m22 = back.z;

    const float tr = m00 + m11 + m22;
    Quat q{};
    if (tr > 0.0f) {
        const float S = std::sqrt(tr + 1.0f) * 2.0f;
        q.w = 0.25f * S;
        q.x = (m21 - m12) / S;
        q.y = (m02 - m20) / S;
        q.z = (m10 - m01) / S;
    } else if (m00 > m11 && m00 > m22) {
        const float S = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q.w = (m21 - m12) / S;
        q.x = 0.25f * S;
        q.y = (m01 + m10) / S;
        q.z = (m02 + m20) / S;
    } else if (m11 > m22) {
        const float S = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q.w = (m02 - m20) / S;
        q.x = (m01 + m10) / S;
        q.y = 0.25f * S;
        q.z = (m12 + m21) / S;
    } else {
        const float S = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q.w = (m10 - m01) / S;
        q.x = (m02 + m20) / S;
        q.y = (m12 + m21) / S;
        q.z = 0.25f * S;
    }
    return q;
}

// ---------------------------------------------------------------------------
// 1. Real game binaries (ETS2 1.62.3.3s & ATS 1.62.2.2s)
// ---------------------------------------------------------------------------

static void test_real_binary(const char* path, const char* label,
                             uint64_t expected_g_world_va) {
    cheat::PeFileReader reader;
    if (!reader.open(path)) {
        printf("  [skip] %s not found at %s\n", label, path);
        return;
    }

    const CameraBindings b = probe_camera(reader);
    char msg[256];
    snprintf(msg, sizeof(msg), "%s: probe_camera succeeds (%d/%d)", label, b.resolved_count, b.total_count);
    check(b.valid, msg);
    if (!b.valid) {
        printf("         error: %s\n", b.error.c_str());
        return;
    }

    check(b.resolved_count == b.total_count && b.total_count == 6,
          "all 6 unique camera probes resolved (count == 1)");
    check(b.g_world_va == expected_g_world_va, "g_world VA matches verified binary address");

    // Verify g_world sits in a writable PE section
    bool g_world_writable = false;
    for (const auto& r : reader.regions()) {
        if (r.writable && b.g_world_va >= r.va && b.g_world_va < r.va + r.size) {
            g_world_writable = true;
            break;
        }
    }
    check(g_world_writable, "g_world VA lies inside a writable PE section");

    // Verify dynamically extracted struct offsets
    check(b.world_camera_manager_offset == 0x960, "world->camera_manager offset == 0x960");
    check(b.cam_mgr_mode_offset == 0x10, "camera_manager->mode offset == 0x10");
    check(b.cam_mgr_cameras_array_offset == 0x30, "camera_manager->cameras array offset == 0x30");
    check(b.cam_mgr_cameras_count_offset == 0x40, "camera_manager->cameras count offset == 0x40");
    check(b.cam_mgr_override_data_offset == 0x68, "camera_manager->override data offset == 0x68");
    check(b.cam_mgr_override_count_offset == 0x70, "camera_manager->override count offset == 0x70");
    check(b.core_cam_fov_offset == 0x20, "core_camera_u->fov offset == 0x20");
    check(b.core_cam_near_offset == 0x24, "core_camera_u->near offset == 0x24");
    check(b.core_cam_far_offset == 0x28, "core_camera_u->far offset == 0x28");
    check(b.core_cam_fov_mode_offset == 0x2C, "core_camera_u->fov_mode offset == 0x2C");
    check(b.core_cam_fov_h_offset == 0x38, "core_camera_u->fov_h offset == 0x38");
    check(b.core_cam_fov_v_offset == 0x3C, "core_camera_u->fov_v offset == 0x3C");
    check(b.core_cam_pos_offset == 0x40, "core_camera_u->position_t offset == 0x40");
    check(b.core_cam_quat_offset == 0x50, "core_camera_u->quat_t offset == 0x50");
    check(b.core_cam_proj_mat_offset == 0x60, "core_camera_u->proj_mat4 offset == 0x60");
    check(b.core_cam_inv_proj_mat_offset == 0xA0, "core_camera_u->inv_proj_mat4 offset == 0xA0");
    check(nearly(b.grid_scale, 512.0, 1e-4), "position_t grid_scale == 512.0");

    printf("  [ok] %s: %d/%d resolved | g_world=0x%llX cam_mgr=+0x%X get_cam=0x%llX upd_proj=0x%llX fill_ctx=0x%llX scale=%.1f\n",
           label, b.resolved_count, b.total_count,
           static_cast<unsigned long long>(b.g_world_va),
           b.world_camera_manager_offset,
           static_cast<unsigned long long>(b.cam_mgr_get_camera_va),
           static_cast<unsigned long long>(b.core_cam_update_proj_va),
           static_cast<unsigned long long>(b.core_cam_fill_ctx_va),
           b.grid_scale);
}

// ---------------------------------------------------------------------------
// 2. Synthetic Prism3D live memory chain test (`read_active_camera`)
// ---------------------------------------------------------------------------

class SyntheticMemoryReader : public cheat::ImageReader {
public:
    explicit SyntheticMemoryReader(uint64_t base, size_t size)
        : m_base(base), m_mem(size, 0) {
        cheat::PeRegion r{};
        r.va = base;
        r.size = size;
        r.raw_size = size;
        r.writable = true;
        m_regions.push_back(r);
    }

    const uint8_t* at(uint64_t va) const override {
        if (va < m_base || va >= m_base + m_mem.size()) return nullptr;
        return m_mem.data() + (va - m_base);
    }

    template <typename T>
    void write(uint64_t va, const T& val) {
        if (va < m_base || va + sizeof(T) > m_base + m_mem.size()) return;
        std::memcpy(m_mem.data() + (va - m_base), &val, sizeof(T));
    }

    const std::vector<cheat::PeRegion>& regions() const override { return m_regions; }
    uint64_t image_base() const override { return m_base; }
    uint64_t image_end() const override { return m_base + m_mem.size(); }

private:
    uint64_t m_base;
    std::vector<uint8_t> m_mem;
    std::vector<cheat::PeRegion> m_regions;
};

static CameraBindings make_synthetic_bindings(uint64_t g_world_va) {
    CameraBindings b{};
    b.g_world_va                    = g_world_va;
    b.world_camera_manager_offset   = 0x960;
    b.cam_mgr_mode_offset           = 0x10;
    b.cam_mgr_cameras_array_offset  = 0x30;
    b.cam_mgr_cameras_count_offset  = 0x40;
    b.cam_mgr_override_data_offset  = 0x68;
    b.cam_mgr_override_count_offset = 0x70;
    b.core_cam_fov_offset           = 0x20;
    b.core_cam_near_offset          = 0x24;
    b.core_cam_far_offset           = 0x28;
    b.core_cam_fov_mode_offset      = 0x2C;
    b.core_cam_fov_h_offset         = 0x38;
    b.core_cam_fov_v_offset         = 0x3C;
    b.core_cam_pos_offset           = 0x40;
    b.core_cam_quat_offset          = 0x50;
    b.core_cam_proj_mat_offset      = 0x60;
    b.core_cam_inv_proj_mat_offset  = 0xA0;
    b.grid_scale                    = 512.0f;
    b.resolved_count                = 6;
    b.total_count                   = 6;
    b.valid                         = true;
    return b;
}

static void test_synthetic_memory_chain() {
    const uint64_t kBase       = 0x140000000ULL;
    const uint64_t kGWorld     = kBase + 0x100;
    const uint64_t kWorld      = kBase + 0x1000;
    const uint64_t kCamMgr     = kBase + 0x3000;
    const uint64_t kCamArray   = kBase + 0x4000;
    const uint64_t kOvrArray   = kBase + 0x4200;
    const uint64_t kCam2Obj    = kBase + 0x5000;
    const uint64_t kPhotoCam   = kBase + 0x5400;

    SyntheticMemoryReader mem(kBase, 0x8000);
    const CameraBindings b = make_synthetic_bindings(kGWorld);

    // Null world -> safely returns false
    ActiveCameraSnapshot snap{};
    check(!read_active_camera(mem, b, 1920.0f, 1080.0f, snap),
          "null *g_world cleanly returns false");

    // Wire up world -> camera_manager -> cameras[2] (Cam 2 chase/orbit)
    mem.write(kGWorld, kWorld);
    mem.write(kWorld + 0x960, kCamMgr);
    mem.write<int32_t>(kCamMgr + 0x10, 2);
    mem.write<uint64_t>(kCamMgr + 0x38, kCamArray);
    mem.write<uint64_t>(kCamMgr + 0x40, 9);
    mem.write<uint64_t>(kCamArray + 2 * 8, kCam2Obj);

    // Populate Cam 2 at large world coordinates (50000, 15.5, -40000), facing North (-Z)
    const native::Position pos = native::pack_position(50000.0, 15.5, -40000.0, 512.0f);
    const Quat q_north{1.0f, 0.0f, 0.0f, 0.0f};
    const Mat4 proj = build_prism_projection(80.0f, 50.0f, 0.1f, 5000.0f);
    mem.write<float>(kCam2Obj + 0x20, 65.0f);
    mem.write<float>(kCam2Obj + 0x24, 0.1f);
    mem.write<float>(kCam2Obj + 0x28, 5000.0f);
    mem.write<float>(kCam2Obj + 0x38, 80.0f);
    mem.write<float>(kCam2Obj + 0x3C, 50.0f);
    mem.write(kCam2Obj + 0x40, pos);
    mem.write(kCam2Obj + 0x50, q_north);
    mem.write(kCam2Obj + 0x60, proj);

    check(read_active_camera(mem, b, 1920.0f, 1080.0f, snap), "reads Cam 2 from synthetic memory");
    check(snap.valid && snap.camera_mode == 2 && !snap.is_override_camera,
          "snapshot identifies Cam 2 non-override");
    check(snap.used_live_proj_matrix, "uses live 4x4 projection matrix from +0x60");
    check(nearly(snap.camera.pos_x, 50000.0, 0.01) &&
          nearly(snap.camera.pos_y, 15.5, 0.01) &&
          nearly(snap.camera.pos_z, -40000.0, 0.01),
          "unpacks 64-bit world camera position accurately at large coords");

    float sx = 0, sy = 0, depth = 0;
    check(project_world_to_screen(snap, 50000.0, 15.5, -40074.0, sx, sy, depth),
          "projects point 74 m north at large coords");
    check(nearly(sx, 960.0, 0.01) && nearly(sy, 540.0, 0.01) && nearly(depth, 74.0, 0.01),
          "point 74 m dead ahead lands at exact screen center (960, 540)");

    // Test override camera stack (e.g., photo mode / cutscene takes precedence over mode 2)
    mem.write<uint64_t>(kCamMgr + 0x68, kOvrArray);
    mem.write<uint64_t>(kCamMgr + 0x70, 1);
    mem.write<uint64_t>(kOvrArray + 0, kPhotoCam);
    const native::Position photo_pos = native::pack_position(100.0, 20.0, -200.0, 512.0f);
    mem.write<float>(kPhotoCam + 0x20, 55.0f);
    mem.write<float>(kPhotoCam + 0x24, 0.1f);
    mem.write<float>(kPhotoCam + 0x28, 3000.0f);
    mem.write<float>(kPhotoCam + 0x38, 70.0f);
    mem.write<float>(kPhotoCam + 0x3C, 42.0f);
    mem.write(kPhotoCam + 0x40, photo_pos);
    mem.write(kPhotoCam + 0x50, q_north);
    // Intentionally leave +0x60 zeroed to verify fallback projection synthesis!
    check(read_active_camera(mem, b, 1920.0f, 1080.0f, snap), "reads override photo camera");
    check(snap.is_override_camera && snap.active_camera_ptr == kPhotoCam,
          "override stack takes precedence over standard slot");
    check(!snap.used_live_proj_matrix && snap.camera.valid,
          "synthesizes valid projection matrix when +0x60 is unpopulated");
    check(nearly(snap.camera.pos_x, 100.0, 0.01) && nearly(snap.camera.pos_z, -200.0, 0.01),
          "override camera position matches");

    printf("  [ok] synthetic Prism3D memory chain (standard + override + fallback proj + null guard)\n");
}

// ---------------------------------------------------------------------------
// 3. Large-world precision, yaw 0/90/180/270 + pitch + roll
// ---------------------------------------------------------------------------

static void test_rotations_and_large_world() {
    const double wx0 = 50000.0, wy0 = 42.0, wz0 = -40000.0;
    const Mat4 proj = build_prism_projection(90.0f, 60.0f, 0.1f, 5000.0f);

    struct YawCase {
        float cw_heading_deg;
        double target_dx, target_dz;
        double right_dx, right_dz;
    };
    // Clockwise heading from North (-Z):
    //   0 deg -> fwd (0,0,-1), right (+1,0,0)
    //  90 deg -> fwd (+1,0,0), right (0,0,+1)
    // 180 deg -> fwd (0,0,+1), right (-1,0,0)
    // 270 deg -> fwd (-1,0,0), right (0,0,-1)
    const YawCase cases[] = {
        {  0.0f,   0.0, -50.0,  10.0,   0.0},
        { 90.0f,  50.0,   0.0,   0.0,  10.0},
        {180.0f,   0.0,  50.0, -10.0,   0.0},
        {270.0f, -50.0,   0.0,   0.0, -10.0},
    };

    for (const auto& c : cases) {
        // Right-handed rotation around +Y by -cw_heading_deg
        const Quat q = axis_angle_quat(0.0f, 1.0f, 0.0f, -c.cw_heading_deg);
        const MatrixCamera cam = make_matrix_camera(
            wx0, wy0, wz0, q, &proj, 90.0f, 60.0f, 0.1f, 5000.0f, 1920.0f, 1080.0f);
        check(cam.valid, "yaw MatrixCamera valid");

        // Point directly ahead at 50 m -> exact screen center
        const Projected p_fwd = project_world_point(cam, wx0 + c.target_dx, wy0, wz0 + c.target_dz);
        check(p_fwd.valid && nearly(p_fwd.x, 960.0, 0.02) && nearly(p_fwd.y, 540.0, 0.02) &&
              nearly(p_fwd.depth, 50.0, 0.02),
              "point 50 m ahead projects to exact center at 0/90/180/270 deg");

        // Point to the right (+10 m at 50 m depth, fov_h = 90 => tan(45)=1 => ndc_x = 10/50 = 0.2 => sx = 960 + 0.2*960 = 1152)
        const Projected p_right = project_world_point(
            cam, wx0 + c.target_dx + c.right_dx, wy0, wz0 + c.target_dz + c.right_dz);
        check(p_right.valid && nearly(p_right.x, 1152.0, 0.05) && nearly(p_right.y, 540.0, 0.05),
              "point to the right projects to exact expected X (+192 px)");

        // Point directly behind at -50 m -> rejected
        const Projected p_back = project_world_point(cam, wx0 - c.target_dx, wy0, wz0 - c.target_dz);
        check(!p_back.valid, "point behind camera is rejected");
    }

    // Pitch UP by +30 deg around +X: a point at (0, +50*sin(30), -50*cos(30)) lands at screen center!
    {
        const Quat q_pitch = axis_angle_quat(1.0f, 0.0f, 0.0f, 30.0f);
        const MatrixCamera cam = make_matrix_camera(
            wx0, wy0, wz0, q_pitch, &proj, 90.0f, 60.0f, 0.1f, 5000.0f, 1920.0f, 1080.0f);
        const double dy = 50.0 * std::sin(30.0 * kDegToRad);
        const double dz = -50.0 * std::cos(30.0 * kDegToRad);
        const Projected p = project_world_point(cam, wx0, wy0 + dy, wz0 + dz);
        check(p.valid && nearly(p.x, 960.0, 0.05) && nearly(p.y, 540.0, 0.05) && nearly(p.depth, 50.0, 0.05),
              "pitched camera (+30 deg up) projects elevated point to exact center");
    }

    // Roll +90 deg CCW around +Z (camera tilts left, so world +Y becomes camera +X right!)
    {
        // Note: camera forward is -Z, so +90 deg CCW around +Z rotates +X -> +Y, +Y -> -X.
        // Therefore a world point at +10 Y (above) has camera_right = dot((0,10,0), right_w=(0,1,0)) = +10!
        const Quat q_roll = axis_angle_quat(0.0f, 0.0f, 1.0f, 90.0f);
        const MatrixCamera cam = make_matrix_camera(
            wx0, wy0, wz0, q_roll, &proj, 90.0f, 60.0f, 0.1f, 5000.0f, 1920.0f, 1080.0f);
        const Projected p = project_world_point(cam, wx0, wy0 + 10.0, wz0 - 50.0);
        check(p.valid && nearly(p.x, 1152.0, 0.05) && nearly(p.y, 540.0, 0.05),
              "rolled camera (+90 deg) rotates world +Y into screen +X right");
    }

    // Verify ViewProjection matrix multiplication agrees with two-step View -> Proj
    {
        const Quat q = qmul(axis_angle_quat(0, 1, 0, -37.0f),
                            qmul(axis_angle_quat(1, 0, 0, -12.0f),
                                 axis_angle_quat(0, 0, 1, 5.0f)));
        const MatrixCamera cam = make_matrix_camera(
            wx0, wy0, wz0, q, &proj, 82.0f, 52.0f, 0.1f, 5000.0f, 1920.0f, 1080.0f);
        const double tx = wx0 + 25.0, ty = wy0 + 3.0, tz = wz0 - 40.0;
        const Projected p = project_world_point(cam, tx, ty, tz);
        const float dx = static_cast<float>(tx - cam.pos_x);
        const float dy = static_cast<float>(ty - cam.pos_y);
        const float dz = static_cast<float>(tz - cam.pos_z);
        const float* VP = cam.view_proj.m;
        const float cx = VP[0] * dx + VP[1] * dy + VP[2] * dz + VP[3];
        const float cy = VP[4] * dx + VP[5] * dy + VP[6] * dz + VP[7];
        const float cw = VP[12] * dx + VP[13] * dy + VP[14] * dz + VP[15];
        const float sx_vp = (cx / cw * 0.5f + 0.5f) * 1920.0f;
        const float sy_vp = (0.5f - cy / cw * 0.5f) * 1080.0f;
        check(p.valid && nearly(p.x, sx_vp, 0.01) && nearly(p.y, sy_vp, 0.01) && nearly(p.depth, cw, 0.01),
              "4x4 ViewProjection matrix matches two-step View->Proj to < 0.01 px");
    }

    printf("  [ok] large-world coords (50000, -40000) & 0/90/180/270 yaw + pitch + roll + VP parity\n");
}

// ---------------------------------------------------------------------------
// 4. Strict near-plane (`z_cam > 0.5f`), segment clipping, & polygon clipping
// ---------------------------------------------------------------------------

static void test_near_plane_and_clipping() {
    const Mat4 proj = build_prism_projection(90.0f, 60.0f, 0.1f, 5000.0f);
    const MatrixCamera cam = make_matrix_camera(
        0.0, 0.0, 0.0, {1, 0, 0, 0}, &proj, 90.0f, 60.0f, 0.1f, 5000.0f, 1920.0f, 1080.0f);

    // Strict near-plane boundary `z_cam > 0.5f`
    check(!project_world_point(cam, 0.0, 0.0, +10.0).valid, "z_cam = -10 m rejected");
    check(!project_world_point(cam, 0.0, 0.0,   0.0).valid, "z_cam = 0 m rejected");
    check(!project_world_point(cam, 0.0, 0.0, -0.49).valid, "z_cam = 0.49 m rejected");
    check(!project_world_point(cam, 0.0, 0.0, -0.50).valid, "z_cam = 0.50 m rejected");
    check( project_world_point(cam, 0.0, 0.0, -0.51).valid, "z_cam = 0.51 m accepted");

    // Near-plane segment clipping
    ScreenPoint sa, sb;
    check(!clip_and_project_segment(cam, -2, 0, 5, 2, 0, 10, sa, sb),
          "segment completely behind camera is rejected");

    // Segment from behind camera (x=-1, z=+5 => z_cam=-5) to ahead (x=+1, z=-15 => z_cam=+15)
    check(clip_and_project_segment(cam, -1.0, 0.0, 5.0, 1.0, 0.0, -15.0, sa, sb),
          "segment crossing near plane clips cleanly");
    check(std::isfinite(sa.x) && std::isfinite(sa.y) && std::isfinite(sb.x) && std::isfinite(sb.y),
          "clipped segment endpoints are finite");
    check(sa.x >= -4.5f && sa.x <= 1924.5f && sa.y >= -4.5f && sa.y <= 1084.5f &&
          sb.x >= -4.5f && sb.x <= 1924.5f && sb.y >= -4.5f && sb.y <= 1084.5f,
          "clipped segment endpoints stay strictly within padded viewport");

    // 3D Convex Polygon Clipping (road barrier straddling near plane!)
    const Vec3d barrier_quad[4] = {
        {-1.5, -1.0,  2.0},   // behind camera (z_cam = -2.0)
        { 1.5, -1.0, -8.0},   // ahead (z_cam = +8.0)
        { 1.5,  1.0, -8.0},   // ahead (z_cam = +8.0)
        {-1.5,  1.0,  2.0},   // behind camera (z_cam = -2.0)
    };
    ScreenPoint poly[12];
    const int n = clip_and_project_polygon(cam, barrier_quad, 4, poly, 12, 0.5f, 4.0f);
    check(n >= 3 && n <= 12, "near-plane straddling barrier quad clips into valid polygon");
    bool all_in_bounds = true;
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(poly[i].x) || !std::isfinite(poly[i].y) ||
            poly[i].x < -4.5f || poly[i].x > 1924.5f ||
            poly[i].y < -4.5f || poly[i].y > 1084.5f) {
            all_in_bounds = false;
        }
    }
    check(all_in_bounds, "every clipped polygon vertex is finite & strictly within viewport bounds");

    const Vec3d behind_quad[4] = {
        {-1.0, -1.0, 2.0}, {1.0, -1.0, 2.0}, {1.0, 1.0, 2.0}, {-1.0, 1.0, 2.0}
    };
    check(clip_and_project_polygon(cam, behind_quad, 4, poly, 12, 0.5f, 4.0f) == 0,
          "polygon completely behind camera produces 0 vertices");

    printf("  [ok] strict near-plane (z_cam > 0.5f), segment clip, & polygon Sutherland-Hodgman clip\n");
}

// ---------------------------------------------------------------------------
// 5. Cam 2 Orbit Lock Test: Remote Player 74 m Away (0 Drift Across 360 deg!)
// ---------------------------------------------------------------------------

static void test_cam2_orbit_74m_nametag_lock() {
    // Local truck at large ETS2 coordinates; remote player 74 m ahead (North)
    const double local_x = 50000.0, local_y = 12.0, local_z = -40000.0;
    const double remote_x = 50000.0, remote_y = 12.0 + 3.8, remote_z = -40074.0;
    const Mat4 proj = build_prism_projection(80.0f, 50.0f, 0.1f, 5000.0f);
    const double orbit_radius = 14.0;
    const double orbit_height = 4.5;

    // A) Orbit Cam 2 in full 360 degrees looking directly at the remote nametag -> ALWAYS (960, 540)!
    int aimed_ok = 0;
    for (int deg = 0; deg < 360; deg += 15) {
        const double rad = static_cast<double>(deg) * kDegToRad;
        const double cx = local_x + orbit_radius * std::sin(rad);
        const double cy = local_y + orbit_height;
        const double cz = local_z + orbit_radius * std::cos(rad);
        const Quat q = look_at_quat(cx, cy, cz, remote_x, remote_y, remote_z);
        const MatrixCamera cam = make_matrix_camera(
            cx, cy, cz, q, &proj, 80.0f, 50.0f, 0.1f, 5000.0f, 1920.0f, 1080.0f);
        const Projected p = project_world_point(cam, remote_x, remote_y, remote_z, 0.5f, true, 0.0f);
        const double expected_dist = std::sqrt((remote_x - cx) * (remote_x - cx) +
                                               (remote_y - cy) * (remote_y - cy) +
                                               (remote_z - cz) * (remote_z - cz));
        if (p.valid && nearly(p.x, 960.0, 0.05) && nearly(p.y, 540.0, 0.05) &&
            nearly(p.depth, expected_dist, 0.05)) {
            ++aimed_ok;
        }
    }
    check(aimed_ok == 24, "Cam 2 aimed at 74 m remote nametag stays locked to (960, 540) at all 24 orbit angles");

    // B) Orbit Cam 2 around the LOCAL truck (looking at local cab): when facing South (away from
    //    the remote player 74 m North), the nametag MUST be rejected (never stuck on the local cab!).
    int visible_front_count = 0;
    int rejected_back_count = 0;
    bool all_exact = true;
    for (int deg = 0; deg < 360; deg += 15) {
        const double rad = static_cast<double>(deg) * kDegToRad;
        // Camera orbits at radius 14 m around local cab and looks inward at local cab
        const double cx = local_x + orbit_radius * std::sin(rad);
        const double cy = local_y + orbit_height;
        const double cz = local_z + orbit_radius * std::cos(rad);
        const Quat q = look_at_quat(cx, cy, cz, local_x, local_y + 2.0, local_z);
        const MatrixCamera cam = make_matrix_camera(
            cx, cy, cz, q, &proj, 80.0f, 50.0f, 0.1f, 5000.0f, 1920.0f, 1080.0f);

        const CameraSpace cs = world_to_matrix_camera_space(cam, remote_x, remote_y, remote_z, 0.5f);
        const Projected p = project_world_point(cam, remote_x, remote_y, remote_z, 0.5f, true, 0.0f);
        if (cs.fwd <= 0.5f) {
            if (!p.valid) ++rejected_back_count;
            else all_exact = false;
        } else if (p.valid) {
            ++visible_front_count;
            // Verify projected screen coordinates match exact analytic ray projection
            const float expected_sx = 960.0f + (cs.right / cs.fwd) * proj.m[0] * 960.0f;
            const float expected_sy = 540.0f - (cs.up / cs.fwd) * proj.m[5] * 540.0f;
            if (!nearly(p.x, expected_sx, 0.05) || !nearly(p.y, expected_sy, 0.05)) {
                all_exact = false;
            }
        }
    }
    check(all_exact, "Cam 2 orbit around local cab projects 74 m nametag with 0.00 px drift");
    check(visible_front_count > 0 && rejected_back_count > 0,
          "Cam 2 orbit shows 74 m nametag when facing it and cleanly rejects when orbited away");

    // C) Fallback MatrixCamera matches legacy Camera projection
    Camera legacy{};
    legacy.pos_x = 1000.0; legacy.pos_y = 10.0; legacy.pos_z = -2000.0;
    legacy.heading_deg = 37.5f;
    legacy.fov_scale = 1920.0f * 0.85f;
    legacy.center_x = 960.0f; legacy.center_y = 540.0f;
    prepare_camera(legacy);
    const MatrixCamera fb = make_fallback_matrix_camera(legacy, 1920.0f, 1080.0f);
    const Projected p_leg = project_point(legacy, 1030.0, 14.0, -2060.0);
    const Projected p_fb  = project_world_point(fb, 1030.0, 14.0, -2060.0);
    check(p_leg.valid && p_fb.valid &&
          nearly(p_leg.x, p_fb.x, 0.05) && nearly(p_leg.y, p_fb.y, 0.05) &&
          nearly(p_leg.depth, p_fb.depth, 0.02),
          "fallback MatrixCamera matches legacy telemetry pinhole projection");

    printf("  [ok] Cam 2 360-deg orbit lock test for 74 m remote nametag (0 drift)\n");
}

int main() {
    printf("HAT 2 — Prism3D active camera probe & 4x4 projection tests\n");

    test_real_binary(
        "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe",
        "ETS2 1.62.3.3s", 0x143714FB0ULL);
    test_real_binary(
        "D:\\Steam\\steamapps\\common\\American Truck Simulator\\bin\\win_x64\\amtrucks.exe",
        "ATS 1.62.2.2s", 0x14371BD28ULL);

    test_synthetic_memory_chain();
    test_rotations_and_large_world();
    test_near_plane_and_clipping();
    test_cam2_orbit_74m_nametag_lock();

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}

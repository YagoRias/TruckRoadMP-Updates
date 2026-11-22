// Standalone unit tests for Hat C (§1.4): Cubic Hermite Spline + Quaternion SLERP
// + 250 ms Bounded Dead Reckoning + 10 s Spawn Ghost Mode + SAT Overlap Separation + NCZ.
//
//   g++ -std=c++17 -O2 -I client/include -o test_interp_ghost.exe tools/test_interp_ghost.cpp

#include <chrono>
#include <cmath>
#include <cstdio>

#include "interp_math.hpp"

using namespace TruckRoad::interp;
using namespace std::chrono;

static int g_checks = 0;
static int g_failed = 0;

static void check(bool cond, const char* msg) {
    ++g_checks;
    if (!cond) {
        ++g_failed;
        printf("  [FAIL] %s\n", msg);
    }
}

static void test_cubic_hermite_and_slerp() {
    auto t0 = steady_clock::now();
    History h;

    // 4 samples along a smooth right-hand highway curve (heading 350 -> 358 -> 6 -> 14 deg)
    Sample s0; s0.pos_x = 0.0;  s0.pos_z =   0.0; s0.heading = 350.0f; s0.speed_kph = 80.0f; s0.stamp = t0;
    Sample s1; s1.pos_x = 1.0;  s1.pos_z = -10.0; s1.heading = 358.0f; s1.speed_kph = 80.0f; s1.stamp = t0 + milliseconds(100);
    Sample s2; s2.pos_x = 4.0;  s2.pos_z = -19.5; s2.heading =   6.0f; s2.speed_kph = 80.0f; s2.stamp = t0 + milliseconds(200);
    Sample s3; s3.pos_x = 9.0;  s3.pos_z = -28.0; s3.heading =  14.0f; s3.speed_kph = 80.0f; s3.stamp = t0 + milliseconds(300);
    h.push(s0); h.push(s1); h.push(s2); h.push(s3);

    KinematicPose kp;
    check(h.sample_kinematic(t0 + milliseconds(150), kp, true), "mid-curve sample succeeds");
    // Linear chord midpoint between s1(1, -10) and s2(4, -19.5) is x = 2.5.
    // Smooth curve bends gently right -> Hermite stays smoothly close without overshoot!
    check(kp.sample.pos_x > 2.0 && kp.sample.pos_x < 3.0, "Hermite X smoothly tracks curve");
    check(kp.sample.pos_z < -14.0 && kp.sample.pos_z > -15.5, "Hermite Z smoothly tracks curve");
    // Heading crosses 358 -> 6 through North (2.0 deg), NOT 182 deg!
    check(std::fabs(kp.sample.heading - 2.0f) < 0.1f, "heading crosses North smoothly at 2.0 deg");
    // Quaternion must be unit-length and near identity (yaw ~ 2 deg -> |w| > 0.999)
    const float qlen = std::sqrt(kp.orientation.w * kp.orientation.w +
                                 kp.orientation.x * kp.orientation.x +
                                 kp.orientation.y * kp.orientation.y +
                                 kp.orientation.z * kp.orientation.z);
    check(std::fabs(qlen - 1.0f) < 1e-4f, "SLERP orientation quaternion is unit-length");
    check(std::fabs(kp.orientation.w) > 0.999f, "SLERP crosses North along shortest arc");
    check(kp.dead_reckon_ms == 0 && !kp.desync_ghost, "buffered sample has zero DR and no desync ghost");

    // Verify interpolation delay lies inside 67..100 ms design band
    check(kInterpolationDelayMs >= 67 && kInterpolationDelayMs <= 100,
          "interpolation delay is within 67..100 ms band");

    // Verify Prism3D right-handed quaternion sign conventions (ETS2 0x1413CF580):
    //   +90 deg compass heading (East) -> q_y(-90 deg) -> y < 0
    //   +15 deg pitch (nose up)        -> q_x(+15 deg) -> x > 0
    //   +15 deg roll (CCW around +Z)   -> q_z(+15 deg) -> z > 0
    const Quat4 q_east  = euler_deg_to_quat(90.0f, 0.0f, 0.0f);
    const Quat4 q_pitch = euler_deg_to_quat(0.0f, 15.0f, 0.0f);
    const Quat4 q_roll  = euler_deg_to_quat(0.0f, 0.0f, 15.0f);
    check(q_east.w > 0.7f && q_east.y < -0.7f && std::fabs(q_east.x) < 1e-5f && std::fabs(q_east.z) < 1e-5f,
          "heading +90 deg East produces right-handed q_y(-90 deg)");
    check(q_pitch.w > 0.99f && q_pitch.x > 0.13f && std::fabs(q_pitch.y) < 1e-5f && std::fabs(q_pitch.z) < 1e-5f,
          "pitch +15 deg nose-up produces positive q_x(+15 deg)");
    check(q_roll.w > 0.99f && q_roll.z > 0.13f && std::fabs(q_roll.x) < 1e-5f && std::fabs(q_roll.y) < 1e-5f,
          "roll +15 deg matches Prism3D positive q_z(+15 deg) sign convention");
    printf("  [ok] Cubic Hermite spline + Quaternion SLERP\n");
}

static void test_bounded_dead_reckoning() {
    auto t0 = steady_clock::now();
    History h;

    // Moving straight North (-Z) at 20 m/s (72 km/h)
    Sample s0; s0.pos_x = 0.0; s0.pos_z =  0.0; s0.heading = 0.0f; s0.speed_kph = 72.0f; s0.stamp = t0;
    Sample s1; s1.pos_x = 0.0; s1.pos_z = -2.0; s1.heading = 0.0f; s1.speed_kph = 72.0f; s1.stamp = t0 + milliseconds(100);
    h.push(s0); h.push(s1);

    // 100 ms past newest sample (within 250 ms bound):
    // v0 = -20 m/s, T = 0.25 s, dt = 0.1 s -> dt_eff = 0.1 - 0.5*(0.01/0.25) = 0.08 s -> dz = -1.6 m -> z = -3.6 m
    KinematicPose kp100;
    check(h.sample_kinematic(t0 + milliseconds(200), kp100, true), "100 ms DR succeeds");
    check(std::fabs(kp100.sample.pos_z - (-3.6)) < 0.05, "100 ms DR decelerates smoothly to z=-3.6");
    check(kp100.dead_reckon_ms == 100, "dead_reckon_ms == 100");
    check(!kp100.desync_ghost, "within 250 ms does not trigger desync_ghost");

    // 250 ms past newest sample (at ceiling):
    // dt_eff = 0.25 - 0.5*0.25 = 0.125 s -> dz = -2.5 m -> z = -4.5 m
    KinematicPose kp250;
    check(h.sample_kinematic(t0 + milliseconds(350), kp250, true), "250 ms DR succeeds");
    check(std::fabs(kp250.sample.pos_z - (-4.5)) < 0.05, "250 ms DR freezes cleanly at z=-4.5");
    check(!kp250.desync_ghost, "at exact 250 ms boundary still within window");

    // 1000 ms past newest sample (far beyond 250 ms bound):
    // MUST stay frozen at exact 250 ms position (-4.5 m) and flag desync_ghost = true!
    KinematicPose kp1000;
    check(h.sample_kinematic(t0 + milliseconds(1100), kp1000, true), "1000 ms stale sample succeeds");
    check(std::fabs(kp1000.sample.pos_z - kp250.sample.pos_z) < 1e-6,
          "beyond 250 ms extrapolation freezes completely (zero fly-off)");
    check(kp1000.desync_ghost, "beyond 250 ms raises desync_ghost=true");
    printf("  [ok] 250 ms bounded dead reckoning + anti-desync ghost\n");
}

static void test_ghost_mode_and_overlap_guard() {
    auto spawn = steady_clock::now();

    // 1. Overlapping right at spawn
    check(vehicles_overlap_xz(0.0, 0.0, 0.0f, 1.35, 3.6,
                              1.0, 2.0, 0.0f, 1.35, 3.6, 0.6),
          "two trucks 1m apart laterally overlap");
    // 2. Clearly separated in adjacent highway lane (4.5 m apart > 2*(1.35+0.6)=3.9 m)
    check(!vehicles_overlap_xz(0.0, 0.0, 0.0f, 1.35, 3.6,
                               4.5, 0.0, 0.0f, 1.35, 3.6, 0.6),
          "adjacent lane trucks 4.5m apart do not overlap");

    // 3. At t=5s (< 10s), even when separated -> MUST stay ghost
    const GhostStateDecision d5 = evaluate_ghost_mode(
        spawn + seconds(5), spawn, /*currently_ghost=*/true,
        /*overlapping=*/false, /*in_ncz=*/false, /*desync=*/false);
    check(d5.is_ghost && d5.held_by_timer, "t=5s stays in 10s spawn Ghost Mode");

    // 4. At t=12s (> 10s), STILL intersecting -> MUST stay ghost until separated!
    const GhostStateDecision d12_ov = evaluate_ghost_mode(
        spawn + seconds(12), spawn, /*currently_ghost=*/true,
        /*overlapping=*/true, /*in_ncz=*/false, /*desync=*/false);
    check(d12_ov.is_ghost && d12_ov.held_by_overlap,
          "t=12s overlapping stays ghost until bounding boxes separate");

    // 5. At t=12s, separated, outside NCZ, fresh packets -> transitions to SOLID
    const GhostStateDecision d12_ok = evaluate_ghost_mode(
        spawn + seconds(12), spawn, /*currently_ghost=*/true,
        /*overlapping=*/false, /*in_ncz=*/false, /*desync=*/false);
    check(!d12_ok.is_ghost, "t=12s separated cleanly exits Ghost Mode into solid");

    // 6. Solid truck enters NCZ -> immediately ghost
    const GhostStateDecision d_ncz = evaluate_ghost_mode(
        spawn + seconds(30), spawn, /*currently_ghost=*/false,
        /*overlapping=*/false, /*in_ncz=*/true, /*desync=*/false);
    check(d_ncz.is_ghost && d_ncz.held_by_ncz, "NCZ forces Ghost Mode immediately");

    // 7. Solid truck hits >250ms packet loss -> immediately desync ghost
    const GhostStateDecision d_lag = evaluate_ghost_mode(
        spawn + seconds(30), spawn, /*currently_ghost=*/false,
        /*overlapping=*/false, /*in_ncz=*/false, /*desync=*/true);
    check(d_lag.is_ghost && d_lag.held_by_desync, ">250ms packet stall forces desync Ghost Mode");

    printf("  [ok] 10s Spawn Ghost Mode + SAT overlap separation + NCZ + desync guard\n");
}

int main() {
    printf("interp_ghost tests (Hat C)\n");
    test_cubic_hermite_and_slerp();
    test_bounded_dead_reckoning();
    test_ghost_mode_and_overlap_guard();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}

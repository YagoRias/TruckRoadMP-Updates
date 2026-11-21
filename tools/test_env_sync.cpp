// Standalone unit tests for Hat D1: +24h backward-jump guard, midnight crossings,
// binary g_bad_weather_factor, and weather classification.
//
//   g++ -std=c++17 -I client/include -o test_env_sync.exe tools/test_env_sync.cpp

#include <cmath>
#include <cstdio>
#include <cstdint>

#include "sii_injector.hpp"

using namespace TruckRoad;

static int g_checks = 0;
static int g_failed = 0;

static void check(bool cond, const char* msg) {
    ++g_checks;
    if (!cond) {
        ++g_failed;
        printf("  [FAIL] %s\n", msg);
    }
}

static void test_circular_time_delta() {
    check(circular_time_delta_minutes(600, 600) == 0, "equal clock delta is 0");
    check(circular_time_delta_minutes(600, 605) == 5, "server +5 min ahead");
    check(circular_time_delta_minutes(605, 600) == -5, "local +5 min ahead gives -5");
    // Midnight crossing forward: local 23:58 (1438), server 00:03 (3) -> +5 min
    check(circular_time_delta_minutes(23 * 60 + 58, 3) == 5, "midnight forward crossing is +5");
    // Midnight crossing backward: local 00:02 (2), server 23:59 (1439) -> -3 min
    check(circular_time_delta_minutes(2, 23 * 60 + 59) == -3, "midnight backward crossing is -3");
    // Half-day wrap bounds: [-720, +719]
    check(circular_time_delta_minutes(0, 719) == 719, "+719 upper bound");
    check(circular_time_delta_minutes(0, 720) == -720, "-720 lower bound");
    printf("  [ok] circular_time_delta_minutes\n");
}

static void test_forward_time_sync_guard() {
    // Live driving (`initial_applied = true`): NEVER trigger +24h wrap on ANY negative delta.
    check(!should_issue_forward_time_sync(true, 14 * 60 + 5, 14 * 60 + 4, true),
          "live: local 1 min ahead holds (no +23h59m jump)");
    check(!should_issue_forward_time_sync(true, 14 * 60 + 10, 14 * 60 + 0, true),
          "live: local 10 min ahead holds (no +23h50m jump)");
    check(!should_issue_forward_time_sync(true, 2, 23 * 60 + 59, true),
          "live: midnight local 3 min ahead holds (no +23h57m jump)");
    check(!should_issue_forward_time_sync(true, 20 * 60, 9 * 60, true),
          "live: large negative delta holds during active driving");

    // Live driving: small jitter (0..2 min) holds; >= 3 min forward advances cleanly.
    check(!should_issue_forward_time_sync(true, 600, 602, true),
          "live: +2 min jitter holds");
    check(should_issue_forward_time_sync(true, 600, 603, true),
          "live: +3 min server ahead advances forward");
    check(should_issue_forward_time_sync(true, 23 * 60 + 58, 3, true),
          "live: midnight +5 min forward advances cleanly");
    check(!should_issue_forward_time_sync(false, 0, 600, true),
          "live: unknown local clock never fires blind g_set_time");

    // Initial session entry (`initial_applied = false`):
    check(should_issue_forward_time_sync(false, 0, 600, false),
          "initial: unknown local clock aligns once");
    check(!should_issue_forward_time_sync(true, 14 * 60 + 5, 14 * 60 + 0, false),
          "initial: local 5 min ahead still holds (no +23h55m wrap on join)");
    check(!should_issue_forward_time_sync(true, 2, 23 * 60 + 58, false),
          "initial: midnight local 4 min ahead holds");
    check(should_issue_forward_time_sync(true, 20 * 60, 9 * 60, false),
          "initial: night save vs day server (>30m off) aligns once on join");
    check(should_issue_forward_time_sync(true, 8 * 60, 14 * 60, false),
          "initial: morning save vs afternoon server advances forward");
    printf("  [ok] should_issue_forward_time_sync (+24h guard)\n");
}

static void test_binary_weather_factor() {
    check(server_to_prism_weather(0, 0.0f) == 0, "clear -> prism 0");
    check(server_to_prism_weather(1, 0.2f) == 0, "cloudy low rain -> prism 0");
    check(server_to_prism_weather(2, 0.4f) == 1, "rain -> prism 1");
    check(server_to_prism_weather(3, 0.9f) == 1, "storm -> prism 1");
    check(server_to_prism_weather(1, 0.5f) == 1, "rain_intensity >= 0.35 -> prism 1");

    // Strictly binary: ONLY 0.0f or 1.0f (never fractional -> eliminates Prism3D RNG).
    check(binary_bad_weather_factor(0, 0.0f) == 0.0f, "clear factor is strictly 0.0");
    check(binary_bad_weather_factor(1, 0.25f) == 0.0f, "cloudy factor is strictly 0.0");
    check(binary_bad_weather_factor(2, 0.35f) == 1.0f, "light rain factor is strictly 1.0");
    check(binary_bad_weather_factor(2, 0.75f) == 1.0f, "moderate rain factor is strictly 1.0");
    check(binary_bad_weather_factor(3, 1.0f) == 1.0f, "storm factor is strictly 1.0");
    printf("  [ok] binary_bad_weather_factor\n");
}

static void test_clock_drift_1_to_19_highway_fast_hold() {
    ClockDriftController ctrl;
    // Start synchronized at 12:00 (720 min), live driving on ETS2 1:19 highway vs 6.0x server.
    double local_min = 720.0;
    double server_min = 720.0;
    int sync_count = 0;
    int wrap_jumps = 0;

    // Simulate 5 real minutes in 5-second steps (60 steps)
    for (int step = 1; step <= 60; ++step) {
        const int64_t now_ms = static_cast<int64_t>(step) * 5000;
        local_min  += (5.0 * 19.0) / 60.0; // +19 game min / real min
        server_min += (5.0 *  6.0) / 60.0; //  +6 game min / real min
        const uint32_t loc_tod = static_cast<uint32_t>(std::floor(local_min)) % 1440u;
        const uint32_t srv_tod = static_cast<uint32_t>(std::floor(server_min)) % 1440u;

        ClockSyncDecision d = ctrl.evaluate(
            /*local_valid=*/true, loc_tod, srv_tod,
            /*server_scale=*/6.0f, /*local_scale=*/19.0f,
            /*initial_applied=*/true, now_ms);
        check(d.regime == ClockDriftRegime::FastLocalHold,
              "1:19 highway classifies as FastLocalHold");
        check(d.threshold_used == 3, "1:19 highway uses +3 min hysteresis threshold");
        if (d.issue_g_set_time) {
            ++sync_count;
            if (d.delta_minutes < 0) {
                ++wrap_jumps;
            }
        }
    }
    check(wrap_jumps == 0, "1:19 highway fast-drift causes ZERO +24h backward jumps");
    check(sync_count == 0, "1:19 highway strictly holds while local clock runs ahead of server");
    printf("  [ok] ClockDriftController 1:19 highway fast-drift hold (0 +24h wraps)\n");
}

static void test_clock_drift_1_to_3_city_slow_catchup() {
    ClockDriftController ctrl;
    // Start synchronized at 14:00 (840 min), live driving in ETS2 1:3 city vs 6.0x server.
    double local_min = 840.0;
    double server_min = 840.0;
    int sync_count = 0;
    int wrap_jumps = 0;
    int max_lag = 0;

    // Simulate 5 real minutes in 5-second steps (60 steps):
    // Server advances +30 game min, local 1:3 advances +15 game min -> 15 min total lag
    // should be cleanly caught up in ~7 tight +2 min forward nudges.
    for (int step = 1; step <= 60; ++step) {
        const int64_t now_ms = static_cast<int64_t>(step) * 5000;
        local_min  += (5.0 * 3.0) / 60.0;
        server_min += (5.0 * 6.0) / 60.0;
        const uint32_t loc_tod = static_cast<uint32_t>(std::floor(local_min)) % 1440u;
        const uint32_t srv_tod = static_cast<uint32_t>(std::floor(server_min)) % 1440u;

        ClockSyncDecision d = ctrl.evaluate(
            /*local_valid=*/true, loc_tod, srv_tod,
            /*server_scale=*/6.0f, /*local_scale=*/3.0f,
            /*initial_applied=*/true, now_ms);
        check(d.regime == ClockDriftRegime::SlowLocalCatchup,
              "1:3 city classifies as SlowLocalCatchup");
        check(d.threshold_used == 2, "1:3 city uses tight +2 min forward threshold");
        if (d.delta_minutes > max_lag) max_lag = d.delta_minutes;
        if (d.issue_g_set_time) {
            ++sync_count;
            if (d.delta_minutes < 0) ++wrap_jumps;
            // Apply simulated forward `g_set_time`
            local_min = std::floor(server_min);
        }
    }
    check(wrap_jumps == 0, "1:3 city catch-up causes ZERO +24h backward jumps");
    check(sync_count >= 5 && sync_count <= 10, "1:3 city issues smooth controlled catch-up nudges");
    check(max_lag <= 3, "1:3 city keeps local clock tightly aligned within <= 3 min of server");

    // Verify 8-second smooth rate limiting suppresses immediate back-to-back small nudges
    ClockDriftController rl;
    auto d1 = rl.evaluate(true, 800, 802, 6.0f, 3.0f, true, 10000);
    auto d2 = rl.evaluate(true, 802, 804, 6.0f, 3.0f, true, 14000); // only 4s later -> rate-limited
    auto d3 = rl.evaluate(true, 802, 804, 6.0f, 3.0f, true, 18500); // 8.5s later -> allowed
    check(d1.issue_g_set_time, "city +2 min nudge fires initially");
    check(!d2.issue_g_set_time, "city small nudge rate-limited within 8s window");
    check(d3.issue_g_set_time, "city small nudge fires cleanly after 8s cooldown");

    // Large admin /time jump (+180 min) uses fast 3s cooldown instead of 8s
    auto d4 = rl.evaluate(true, 804, 984, 6.0f, 3.0f, true, 22000); // 3.5s after d3
    check(d4.issue_g_set_time && d4.min_interval_ms == 3000,
          "large /time jump (+180m) reacts rapidly on 3s cooldown");
    printf("  [ok] ClockDriftController 1:3 city slow-drift catch-up & smooth rate limiting\n");
}

static void test_clock_drift_midnight_and_slope_fallback() {
    // 1. Midnight crossing in 1:19 fast-drift: local crossed to 00:01 while server is 23:59 -> delta=-2 -> HOLD!
    ClockDriftController fast_mid;
    auto fm = fast_mid.evaluate(true, 1, 23 * 60 + 59, 6.0f, 19.0f, true, 50000);
    check(fm.delta_minutes == -2 && !fm.issue_g_set_time,
          "midnight 1:19 fast-drift (local 00:01 vs server 23:59) holds with ZERO +24h wrap");

    // 2. Midnight crossing in 1:3 slow-drift: local still 23:59 while server crossed to 00:01 -> delta=+2 -> CATCH UP!
    ClockDriftController slow_mid;
    auto sm = slow_mid.evaluate(true, 23 * 60 + 59, 1, 6.0f, 3.0f, true, 50000);
    check(sm.delta_minutes == 2 && sm.issue_g_set_time,
          "midnight 1:3 slow-drift (local 23:59 vs server 00:01) tightly advances across midnight");

    // 3. Fallback slope estimator when local_scale is unavailable (0.0f):
    ClockDriftController slope_slow;
    // Observe local lagging by 0 -> +1 -> +2 over 20s -> auto-detects SlowLocalCatchup!
    slope_slow.evaluate(true, 600, 600, 6.0f, 0.0f, true, 10000);
    auto sl = slope_slow.evaluate(true, 601, 603, 6.0f, 0.0f, true, 25000);
    check(sl.regime == ClockDriftRegime::SlowLocalCatchup && sl.threshold_used == 2 && sl.issue_g_set_time,
          "slope fallback detects slow drift without local_scale and tightens threshold to +2 min");

    ClockDriftController slope_fast;
    slope_fast.evaluate(true, 600, 600, 6.0f, 0.0f, true, 10000);
    auto sf = slope_fast.evaluate(true, 605, 602, 6.0f, 0.0f, true, 25000);
    check(sf.regime == ClockDriftRegime::FastLocalHold && !sf.issue_g_set_time,
          "slope fallback detects fast drift without local_scale and holds strictly");

    printf("  [ok] ClockDriftController midnight crossings & slope-estimator fallback\n");
}

int main() {
    printf("env_sync tests (Hat D1 + HAT 4 Clock Drift)\n");
    test_circular_time_delta();
    test_forward_time_sync_guard();
    test_binary_weather_factor();
    test_clock_drift_1_to_19_highway_fast_hold();
    test_clock_drift_1_to_3_city_slow_catchup();
    test_clock_drift_midnight_and_slope_fallback();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}

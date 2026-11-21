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

int main() {
    printf("env_sync tests (Hat D1)\n");
    test_circular_time_delta();
    test_forward_time_sync_guard();
    test_binary_weather_factor();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}

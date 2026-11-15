// Standalone regression tests for the client side hardening:
//   * the untrusted wire `payload_len` / `chunk_index` guards, and
//   * the remote player interpolation maths.
//
// The file is intentionally free of any game/Windows dependency so it can be
// compiled and run standalone:
//
//   g++ -std=c++17 -I client/include -o test.exe tools/test_interpolation_and_payload_guard.cpp
//
// Build and run it after changing protocol_guard.hpp or interp_math.hpp.

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "interp_math.hpp"
#include "protocol_guard.hpp"

using namespace TruckRoad;

// ── Payload / chunk guards ───────────────────────────────────────────────────

static void test_payload_len_is_clamped_to_the_real_capacity() {
    // A hostile server sends payload_len = 60000 while the payload array only
    // holds 1000 bytes. Without the clamp this reads ~59 KB past the packet.
    const uint16_t hostile_len = 60000;
    const size_t capacity = 1000;
    const size_t clamped = guard::clamp_payload_len(hostile_len, capacity);
    assert(clamped == capacity);
    assert(clamped <= capacity);

    // A legitimate length passes through untouched.
    assert(guard::clamp_payload_len(1000, capacity) == 1000);
    assert(guard::clamp_payload_len(0, capacity) == 0);
    assert(guard::clamp_payload_len(1, capacity) == 1);

    // The clamp must never exceed the capacity, whatever the wire says.
    for (uint32_t raw = 0; raw <= 65535; raw += 977) {
        const size_t c = guard::clamp_payload_len(static_cast<uint16_t>(raw), capacity);
        assert(c <= capacity);
    }
    printf("  [ok] payload_len clamp\n");
}

static void test_chunk_range_validation() {
    const uint8_t max_chunks = 96; // VEHICLE_DEFINITION_MAX_CHUNKS

    // Valid: index inside the announced range.
    assert(guard::validate_chunk_range(0, 1, max_chunks));
    assert(guard::validate_chunk_range(95, 96, max_chunks));

    // Rejected: index >= count.
    assert(!guard::validate_chunk_range(1, 1, max_chunks));
    assert(!guard::validate_chunk_range(200, 255, max_chunks));

    // Rejected: count == 0 (would divide/allocate wrongly).
    assert(!guard::validate_chunk_range(0, 0, max_chunks));

    // Rejected: count above the protocol maximum (hostile allocation size).
    assert(!guard::validate_chunk_range(0, 97, max_chunks));
    assert(!guard::validate_chunk_range(0, 255, max_chunks));

    // The customization transfer allows at most 16 chunks.
    assert(guard::validate_chunk_range(15, 16, 16));
    assert(!guard::validate_chunk_range(16, 17, 16));

    printf("  [ok] chunk range validation\n");
}

static void test_blob_size_bound() {
    // 96 chunks * 1000 bytes = 96 KB, and it must never be exceeded.
    assert(guard::max_blob_size(1000, 96) == 96000);
    assert(guard::max_blob_size(1000, 16) == 16000);
    printf("  [ok] blob size bound\n");
}

// ── Interpolation maths ──────────────────────────────────────────────────────

static void test_position_interpolation_midpoint() {
    using namespace std::chrono;
    auto t0 = steady_clock::now();
    auto t1 = t0 + milliseconds(100);

    interp::Sample a;
    a.pos_x = 0.0; a.pos_y = 0.0; a.pos_z = 0.0;
    a.stamp = t0;

    interp::Sample b;
    b.pos_x = 100.0; b.pos_y = 20.0; b.pos_z = -50.0;
    b.stamp = t1;

    interp::History h;
    h.push(a);
    h.push(b);

    interp::Sample out;
    assert(h.sample_at(t0 + milliseconds(50), out));
    assert(std::fabs(out.pos_x - 50.0) < 1e-6);
    assert(std::fabs(out.pos_y - 10.0) < 1e-6);
    assert(std::fabs(out.pos_z + 25.0) < 1e-6);

    // The endpoints must be exact.
    assert(h.sample_at(t0, out));
    assert(std::fabs(out.pos_x - 0.0) < 1e-6);
    assert(h.sample_at(t1, out));
    assert(std::fabs(out.pos_x - 100.0) < 1e-6);

    printf("  [ok] position interpolation midpoint\n");
}

static void test_heading_interpolation_takes_the_shortest_arc() {
    // 350 deg -> 10 deg must pass through 0 deg, NOT backwards through 180 deg.
    const float mid = interp::lerp_heading(350.0f, 10.0f, 0.5f);
    assert((std::fabs(mid - 0.0f) < 1e-4 || std::fabs(mid - 360.0f) < 1e-4));

    // 10 deg -> 350 deg is the same arc in the other direction.
    const float mid2 = interp::lerp_heading(10.0f, 350.0f, 0.5f);
    assert((std::fabs(mid2 - 0.0f) < 1e-4 || std::fabs(mid2 - 360.0f) < 1e-4));

    // A normal turn is interpolated linearly.
    const float mid3 = interp::lerp_heading(0.0f, 90.0f, 0.5f);
    assert(std::fabs(mid3 - 45.0f) < 1e-4);

    // The result always stays in [0, 360).
    for (float a = 0.0f; a < 360.0f; a += 17.0f) {
        for (float b = 0.0f; b < 360.0f; b += 23.0f) {
            for (float t = 0.0f; t <= 1.0f; t += 0.25f) {
                const float r = interp::lerp_heading(a, b, t);
                assert(r >= 0.0f && r < 360.0f);
            }
        }
    }
    printf("  [ok] heading interpolation shortest arc\n");
}

static void test_history_holds_the_newest_state_and_drops_stale_ones() {
    using namespace std::chrono;
    auto t0 = steady_clock::now();

    interp::History h;
    interp::Sample a; a.pos_x = 1.0; a.stamp = t0;
    interp::Sample b; b.pos_x = 2.0; b.stamp = t0 + milliseconds(16);
    h.push(a);
    h.push(b);
    assert(h.size() == 2);

    // An out-of-order (older) packet must be ignored.
    interp::Sample stale; stale.pos_x = 99.0; stale.stamp = t0 - milliseconds(50);
    h.push(stale);
    assert(h.size() == 2);
    assert(std::fabs(h.newest().pos_x - 2.0) < 1e-6);

    // A duplicate must not grow the buffer.
    h.push(b);
    assert(h.size() == 2);

    // The ring buffer must never exceed its capacity.
    for (int i = 0; i < 50; i++) {
        interp::Sample s;
        s.pos_x = i;
        s.stamp = t0 + milliseconds(16 * (i + 1));
        h.push(s);
    }
    assert(h.size() == interp::kHistorySize);
    printf("  [ok] history ring buffer behaviour\n");
}

static void test_render_time_outside_the_known_range_is_clamped() {
    using namespace std::chrono;
    auto t0 = steady_clock::now();

    interp::History h;
    interp::Sample a; a.pos_x = 10.0; a.stamp = t0;
    interp::Sample b; b.pos_x = 20.0; b.stamp = t0 + milliseconds(100);
    h.push(a);
    h.push(b);

    interp::Sample out;
    // Render time BEFORE the oldest state -> hold the oldest (no backwards
    // extrapolation).
    assert(h.sample_at(t0 - milliseconds(100), out));
    assert(std::fabs(out.pos_x - 10.0) < 1e-6);

    // Render time AFTER the newest state -> hold the newest (no forward
    // extrapolation: a silent driver must not fly off).
    assert(h.sample_at(t0 + milliseconds(5000), out));
    assert(std::fabs(out.pos_x - 20.0) < 1e-6);

    printf("  [ok] render time clamping\n");
}

static void test_empty_history_is_handled() {
    interp::History h;
    interp::Sample out;
    assert(!h.sample_at(std::chrono::steady_clock::now(), out));
    assert(h.empty());
    printf("  [ok] empty history\n");
}

int main() {
    printf("TruckRoadMP client hardening tests\n");

    printf("payload guards:\n");
    test_payload_len_is_clamped_to_the_real_capacity();
    test_chunk_range_validation();
    test_blob_size_bound();

    printf("interpolation:\n");
    test_position_interpolation_midpoint();
    test_heading_interpolation_takes_the_shortest_arc();
    test_history_holds_the_newest_state_and_drops_stale_ones();
    test_render_time_outside_the_known_range_is_clamped();
    test_empty_history_is_handled();

    printf("ALL TESTS PASSED\n");
    return 0;
}

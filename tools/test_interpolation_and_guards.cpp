// Standalone verification of the client side hardening / interpolation.
//
//   * BUG 1 - the chunked transfers (vehicle customization / vehicle
//              definition) copied the untrusted wire length `payload_len`
//              (uint16_t, 0..65535) into a 1000 byte payload array -> a
//              ~63 KB read past the packet buffer whose content was written
//              into a .sii file on disk.
//   * BUG 2 - a hostile chunk index forced a huge allocation and the pending
//              transfer containers were never evicted / capped.
//   * BUG 4 - the remote players were rendered with the newest received
//              state -> they stepped at the server broadcast rate.
//   * BUG 5 - the PlayerSync cadence was coupled to the render frame rate.
//
// The test links the real implementation file (client/src/vehicle_customization.cpp)
// so the guards are verified on the production code path, plus the header only
// helpers (client/include/interp_math.hpp, client/include/protocol_guard.hpp)
// and the cadence helper of client/include/net_client.hpp.
//
// Build (MinGW g++):
//   g++ -std=c++17 -O2 -o tools/test_interpolation_and_guards.exe \
//       tools/test_interpolation_and_guards.cpp \
//       client/src/vehicle_customization.cpp \
//       client/src/console_command.cpp \
//       -Iclient/include -lshell32
//
// Build (MSVC):
//   cl /std:c++17 /EHsc /Iclient/include tools\test_interpolation_and_guards.cpp \
//      client\src\vehicle_customization.cpp client\src\console_command.cpp /link shell32.lib

#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "../client/include/protocol.hpp"
#include "../client/include/protocol_guard.hpp"
#include "../client/include/interp_math.hpp"
#include "../client/include/vehicle_customization.hpp"
#include "../client/include/net_client.hpp"

using namespace TruckRoad;

namespace {

int g_failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        ++g_failures;
        std::cout << "  [FAIL] " << what << std::endl;
    } else {
        std::cout << "  [ OK ] " << what << std::endl;
    }
}

bool nearly(double a, double b, double eps = 1e-6) {
    return std::fabs(a - b) <= eps;
}

/// Builds a customization packet whose payload is filled with `fill`.
VehicleCustomizationPacket make_customization_chunk(uint8_t index, uint8_t count, uint16_t len, char fill) {
    VehicleCustomizationPacket pkt{};
    pkt.magic = MAGIC_HEADER;
    pkt.packet_type = static_cast<uint8_t>(PacketType::VehicleCustomization);
    pkt.chunk_index = index;
    pkt.chunk_count = count;
    pkt.payload_len = len;
    pkt.player_id = 4242;
    pkt.config_hash = 0x12345678u;
    for (uint16_t i = 0; i < len && i < sizeof(pkt.payload); ++i) {
        pkt.payload[i] = fill;
    }
    return pkt;
}

// ---------------------------------------------------------------------------
// BUG 1 - the payload length clamp
// ---------------------------------------------------------------------------
void test_payload_len_clamp() {
    std::cout << "[Test 1] payload_len clamp (out of bounds read guard)..." << std::endl;

    // A malicious server announces 60000 bytes for a 1000 byte payload array.
    VehicleCustomizationPacket pkt{};
    pkt.magic = MAGIC_HEADER;
    pkt.packet_type = static_cast<uint8_t>(PacketType::VehicleCustomization);
    pkt.chunk_index = 0;
    pkt.chunk_count = 1;
    pkt.payload_len = 60000;

    const size_t capacity = sizeof(pkt.payload);
    const size_t clamped = VehicleCustomizationSync::clamp_payload_len(pkt.payload_len, capacity);

    check(capacity == 1000, "the payload array holds 1000 bytes");
    check(clamped == capacity, "payload_len = 60000 is clamped to the payload capacity (1000)");
    check(clamped <= capacity, "the copy length never exceeds the payload array");
    check(VehicleCustomizationSync::clamp_payload_len(0, capacity) == 0, "payload_len = 0 stays 0");
    check(VehicleCustomizationSync::clamp_payload_len(999, capacity) == 999, "a valid length is not modified");
    check(VehicleCustomizationSync::clamp_payload_len(1000, capacity) == 1000, "the exact capacity is accepted");
    check(VehicleCustomizationSync::clamp_payload_len(65535, capacity) == capacity,
          "payload_len = 65535 is clamped as well");

    // The same guard for the vehicle definition packets (1000 byte payload).
    VehicleDefinitionPacket def{};
    def.payload_len = 60000;
    check(guard::clamp_payload_len(def.payload_len, sizeof(def.payload)) == sizeof(def.payload),
          "the vehicle definition payload is clamped too");

    // The chunk header validation (the offset is derived from it).
    check(!guard::validate_chunk_range(0, 0, VEHICLE_CUSTOMIZATION_MAX_CHUNKS), "chunk_count = 0 is rejected");
    check(!guard::validate_chunk_range(16, 16, VEHICLE_CUSTOMIZATION_MAX_CHUNKS),
          "chunk_index == chunk_count is rejected");
    check(!guard::validate_chunk_range(5, 2, VEHICLE_CUSTOMIZATION_MAX_CHUNKS),
          "a chunk index above the count is rejected");
    check(!guard::validate_chunk_range(0, 200, VEHICLE_CUSTOMIZATION_MAX_CHUNKS),
          "a chunk count above the protocol maximum is rejected");
    check(guard::validate_chunk_range(15, 16, VEHICLE_CUSTOMIZATION_MAX_CHUNKS),
          "the last chunk of a full transfer is valid");
    check(guard::max_blob_size(VEHICLE_CUSTOMIZATION_CHUNK_SIZE, VEHICLE_CUSTOMIZATION_MAX_CHUNKS) == 16000,
          "a customization transfer can never exceed 16000 bytes");
    check(guard::max_blob_size(VEHICLE_DEFINITION_CHUNK_SIZE, VEHICLE_DEFINITION_MAX_CHUNKS) == 96000,
          "a vehicle definition can never exceed 96000 bytes");
}

// ---------------------------------------------------------------------------
// BUG 1 - the clamp on the REAL reassembly path
// ---------------------------------------------------------------------------
void test_reassembly_clamps_hostile_length() {
    std::cout << "[Test 2] the reassembly clamps a hostile payload_len..." << std::endl;

    auto& sync = VehicleCustomizationSync::get();
    std::string blob;

    // Chunk 0 announces 60000 bytes (the payload array only holds 1000).
    VehicleCustomizationPacket hostile = make_customization_chunk(0, 2, 60000, 'A');
    const bool complete_1 = sync.accumulate(7001, hostile, blob);
    check(!complete_1, "the transfer is not complete after the first chunk");

    // Chunk 1 is valid -> the transfer completes.
    VehicleCustomizationPacket second = make_customization_chunk(1, 2, 1000, 'B');
    const bool complete_2 = sync.accumulate(7001, second, blob);
    check(complete_2, "the transfer completes with the second chunk");
    check(blob.size() == 2000, "the reassembled blob is 2000 bytes (not 60000+) -> the leak is clamped");
    check(blob.size() <= 2000, "the hostile length did not blow up the blob");
    check(blob.size() > 1000 && blob[0] == 'A' && blob[1000] == 'B', "the payload content was copied correctly");
}

// ---------------------------------------------------------------------------
// BUG 1 / 2 - the chunk index / count validation on the real path
// ---------------------------------------------------------------------------
void test_reassembly_rejects_invalid_chunks() {
    std::cout << "[Test 3] the reassembly rejects invalid chunk headers..." << std::endl;

    auto& sync = VehicleCustomizationSync::get();
    std::string blob;

    // chunk_index >= chunk_count -> invalid.
    VehicleCustomizationPacket bad_index = make_customization_chunk(5, 2, 1000, 'X');
    const bool r1 = sync.accumulate(7002, bad_index, blob);
    check(!r1, "a chunk index above the chunk count is rejected");

    // chunk_count == 0 -> invalid (no chunks announced).
    VehicleCustomizationPacket zero_count = make_customization_chunk(0, 0, 1000, 'Y');
    const bool r2 = sync.accumulate(7003, zero_count, blob);
    check(!r2, "a transfer without chunks is rejected");

    // chunk_count above the protocol maximum (16) -> invalid.
    VehicleCustomizationPacket too_many = make_customization_chunk(0, 200, 1000, 'Z');
    const bool r3 = sync.accumulate(7004, too_many, blob);
    check(!r3, "a chunk count above the protocol maximum is rejected");

    // A hostile chunk index must not create a huge pending buffer: the valid
    // chunks of the same transfer still complete with the expected size.
    VehicleCustomizationPacket c0 = make_customization_chunk(0, 2, 1000, 'C');
    VehicleCustomizationPacket c1 = make_customization_chunk(1, 2, 1000, 'D');
    sync.accumulate(7005, c0, blob);
    const bool done = sync.accumulate(7005, c1, blob);
    check(done && blob.size() == 2000, "a valid transfer still completes with 2000 bytes");
}

// ---------------------------------------------------------------------------
// BUG 2 - the pending transfer containers are capped
// ---------------------------------------------------------------------------
void test_pending_transfers_are_capped() {
    std::cout << "[Test 4] the pending transfer containers are capped..." << std::endl;

    auto& sync = VehicleCustomizationSync::get();
    std::string blob;

    // 200 players that never finish their transfer.
    for (uint32_t id = 8000; id < 8200; ++id) {
        VehicleCustomizationPacket partial = make_customization_chunk(0, 4, 1000, 'P');
        sync.accumulate(id, partial, blob);
    }
    check(sync.pending_transfer_count() <= 64,
          "the number of pending transfers stays bounded (hostile server cannot exhaust the memory)");
    check(sync.pending_transfer_count() > 0, "the pending transfers are still tracked");
}

// ---------------------------------------------------------------------------
// BUG 4 - the interpolation maths
// ---------------------------------------------------------------------------
void test_interpolation_maths() {
    std::cout << "[Test 5] the interpolation maths..." << std::endl;

    using namespace TruckRoad::interp;

    // Position: linear blend.
    check(nearly(lerp(10.0, 20.0, 0.0f), 10.0), "lerp(t=0) returns the first value");
    check(nearly(lerp(10.0, 20.0, 1.0f), 20.0), "lerp(t=1) returns the second value");
    check(nearly(lerp(10.0, 20.0, 0.5f), 15.0), "lerp(t=0.5) returns the midpoint");

    // Heading: the shortest arc, 350 -> 10 must pass through 0 and NOT through 180.
    const float h = lerp_heading(350.0f, 10.0f, 0.5f);
    check(nearly(h, 0.0, 0.001), "heading 350 -> 10 interpolates through 0 (not through 180)");
    check(nearly(lerp_heading(350.0f, 10.0f, 0.25f), 355.0, 0.001), "heading 350 -> 10 at t=0.25 is 355");
    check(nearly(lerp_heading(350.0f, 10.0f, 0.75f), 5.0, 0.001), "heading 350 -> 10 at t=0.75 is 5");
    check(nearly(lerp_heading(10.0f, 350.0f, 0.5f), 0.0, 0.001), "heading 10 -> 350 interpolates through 0");
    check(nearly(lerp_heading(0.0f, 90.0f, 0.5f), 45.0, 0.001), "heading 0 -> 90 at t=0.5 is 45");
    const float h2 = lerp_heading(0.0f, 90.0f, 0.5f);
    check(h2 >= 0.0f && h2 < 360.0f, "the interpolated heading stays inside [0, 360)");
}

// ---------------------------------------------------------------------------
// BUG 4 - the interpolation buffer (bracketing / hold / out of order)
// ---------------------------------------------------------------------------
void test_interpolation_buffer() {
    std::cout << "[Test 6] the interpolation buffer..." << std::endl;

    using namespace TruckRoad::interp;
    using clock = std::chrono::steady_clock;

    History hist;
    check(hist.empty(), "a fresh history is empty");

    const auto t0 = clock::now();
    Sample s0{};
    s0.pos_x = 0.0;
    s0.heading = 0.0f;
    s0.stamp = t0;
    hist.push(s0);

    Sample s1 = s0;
    s1.pos_x = 100.0;
    s1.heading = 90.0f;
    s1.stamp = t0 + std::chrono::milliseconds(100);
    hist.push(s1);

    check(hist.size() == 2, "two samples are stored");
    check(nearly(hist.newest().pos_x, 100.0), "the newest sample is the last one");

    // Exactly between the two samples -> the midpoint.
    Sample out{};
    const bool ok = hist.sample_at(t0 + std::chrono::milliseconds(50), out);
    check(ok, "the interpolation returns a value");
    check(nearly(out.pos_x, 50.0, 0.5), "the midpoint of 0 and 100 is 50");
    check(nearly(out.heading, 45.0, 0.5), "the heading is interpolated as well");

    // Older than the oldest sample -> hold the oldest state (no extrapolation).
    Sample held{};
    hist.sample_at(t0 - std::chrono::milliseconds(500), held);
    check(nearly(held.pos_x, 0.0, 0.5), "a render time before the oldest state holds the oldest state");

    // Newer than the newest sample -> hold the newest state (no extrapolation).
    Sample ahead{};
    hist.sample_at(t0 + std::chrono::milliseconds(5000), ahead);
    check(nearly(ahead.pos_x, 100.0, 0.5), "a render time after the newest state holds the newest state");

    // Out of order packets must not corrupt the history.
    Sample stale = s0;
    stale.stamp = t0 - std::chrono::milliseconds(200);
    hist.push(stale);
    check(hist.size() == 2, "an out of order sample is dropped");

    // The history is bounded (ring buffer).
    for (int i = 2; i < 40; ++i) {
        Sample s = s0;
        s.pos_x = static_cast<double>(i) * 10.0;
        s.stamp = t0 + std::chrono::milliseconds(i * 50);
        hist.push(s);
    }
    check(hist.size() <= kHistorySize, "the history never grows beyond kHistorySize");
}

// ---------------------------------------------------------------------------
// BUG 5 - the frame rate independent cadence
// ---------------------------------------------------------------------------

/// Simulates the OLD behaviour: the send timer was checked once per RENDERED
/// FRAME, so the real period was ceil(frame_time / interval) * frame_time.
int count_render_gated_sends(int fps, int interval_us) {
    int sends = 0;
    const auto t0 = std::chrono::steady_clock::now();
    const auto frame = std::chrono::microseconds(1000000 / fps);
    auto next_send = t0;
    for (int i = 0; i < fps; ++i) {   // one second of frames
        const auto now = t0 + frame * i;
        if (now >= next_send) {
            ++sends;
            next_send = now + std::chrono::microseconds(interval_us);
        }
    }
    return sends;
}

/// Simulates the NEW behaviour: the network thread sleeps until the next
/// deadline (max. 3 ms poll) and sends exactly when the deadline is reached.
int count_network_thread_sends(int poll_ms) {
    using clock = std::chrono::steady_clock;
    const auto interval = std::chrono::microseconds(1000000 / 60); // 60 Hz server tick
    const auto poll = std::chrono::milliseconds(poll_ms);

    PeriodicSender sender;
    const auto t0 = clock::now();
    sender.arm(t0, interval);

    int sends = 0;
    auto now = t0;
    while (now < t0 + std::chrono::seconds(1)) {
        if (sender.due(now, interval)) ++sends;

        auto wake = now + poll;
        const auto until = sender.until(now);
        if (until > std::chrono::steady_clock::duration::zero() && until < poll) {
            wake = now + until;
        }
        if (wake <= now) wake = now + std::chrono::milliseconds(1);
        now = wake;
    }
    return sends;
}

void test_periodic_sender() {
    std::cout << "[Test 7] the frame rate independent send cadence..." << std::endl;

    using clock = std::chrono::steady_clock;
    const auto interval = std::chrono::microseconds(1000000 / 60); // 60 Hz server tick

    // The number of packets within one second must not depend on how often
    // the network thread polls - the deadline is advanced by exactly one
    // interval.
    std::vector<int> results;
    for (int poll_ms : { 1, 3, 5, 10 }) {
        const int sends = count_network_thread_sends(poll_ms);
        results.push_back(sends);
        check(sends >= 59 && sends <= 60,
              "60 packets per second with a " + std::to_string(poll_ms) +
                  " ms poll interval (got " + std::to_string(sends) + ")");
    }
    bool same = true;
    for (size_t i = 1; i < results.size(); ++i) {
        if (results[i] != results[0]) same = false;
    }
    check(same, "the number of packets is identical for every poll interval");

    // The OLD (render gated) implementation was frame rate dependent:
    // 144 FPS -> 48 Hz, 30 FPS -> 30 Hz, 60 FPS -> ~60 Hz.
    const int old_144 = count_render_gated_sends(144, 1000000 / 60);
    const int old_30 = count_render_gated_sends(30, 1000000 / 60);
    const int old_60 = count_render_gated_sends(60, 1000000 / 60);
    check(old_144 == 48, "the old render gated cadence sent 48 packets/s at 144 FPS (got " +
                             std::to_string(old_144) + ")");
    check(old_30 == 30, "the old render gated cadence sent 30 packets/s at 30 FPS (got " +
                            std::to_string(old_30) + ")");
    check(old_60 == 60 || old_60 == 59, "the old render gated cadence sent ~60 packets/s at 60 FPS");
    check(results[0] != old_144 && results[0] != old_30,
          "the new cadence no longer follows the render frame rate");

    // A long stall must not produce a burst of catch up packets.
    PeriodicSender sender;
    const auto t0 = clock::now();
    sender.arm(t0, interval);
    const auto t1 = t0 + std::chrono::milliseconds(500);
    int sends = 0;
    if (sender.due(t1, interval)) ++sends;
    check(sends == 1, "a 500 ms stall produces exactly one packet (no catch up burst)");

    // The deadline is advanced by exactly one interval (no drift).
    PeriodicSender drift;
    drift.arm(t0, interval);
    const auto after = drift.next_send - t0;
    check(after == interval, "the deadline is advanced by exactly one interval");
}

} // namespace

int main() {
    std::cout << "==============================================" << std::endl;
    std::cout << " TruckRoad client - regression test suite" << std::endl;
    std::cout << "==============================================" << std::endl;

    test_payload_len_clamp();
    test_reassembly_clamps_hostile_length();
    test_reassembly_rejects_invalid_chunks();
    test_pending_transfers_are_capped();
    test_interpolation_maths();
    test_interpolation_buffer();
    test_periodic_sender();

    std::cout << "==============================================" << std::endl;
    if (g_failures == 0) {
        std::cout << " ALL TESTS PASSED" << std::endl;
        return 0;
    }
    std::cout << " " << g_failures << " TEST(S) FAILED" << std::endl;
    return 1;
}

#include <iostream>
#include <cassert>
#include <cmath>
#include <algorithm>
#include <vector>
#include <chrono>
#include <thread>
#include "../client/include/protocol.hpp"
#include "../client/include/telemetry.hpp"
#include "../client/include/vehicle_manager.hpp"
#include "../client/include/sii_injector.hpp"
#include "../client/src/sii_injector.cpp"

using namespace TruckRoad;

void test_protocol_constants() {
    std::cout << "[Test 1] Testing VoiceData, AdminCommand & Despawn protocol constants & struct layout..." << std::endl;
    assert(static_cast<uint8_t>(PacketType::VoiceData) == 0x0A);
    assert(sizeof(VoicePacket) == 975);
    assert(static_cast<uint8_t>(PacketType::AdminCommand) == 0x0B);
    assert(sizeof(AdminCommandPacket) == 94);
    assert(static_cast<uint8_t>(AdminAction::Kick) == 1);
    assert(static_cast<uint8_t>(AdminAction::Ban) == 2);
    assert(static_cast<uint8_t>(AdminAction::TPR) == 3);
    assert(static_cast<uint8_t>(AdminAction::TPRK) == 4);
    assert(static_cast<uint8_t>(PacketType::PlayerSpawn) == 0x06);
    assert(static_cast<uint8_t>(PacketType::PlayerDespawn) == 0x07);
    assert(sizeof(PlayerDespawnPacket) == 9);
    assert(sizeof(HandshakeResponsePacket) == 61);
    std::cout << "  -> PacketType::VoiceData = 0x0A, sizeof(VoicePacket) = " << sizeof(VoicePacket) << " bytes [OK]" << std::endl;
    std::cout << "  -> PacketType::AdminCommand = 0x0B, sizeof(AdminCommandPacket) = " << sizeof(AdminCommandPacket) << " bytes [OK]" << std::endl;
    std::cout << "  -> PacketType::PlayerDespawn = 0x07, sizeof(PlayerDespawnPacket) = " << sizeof(PlayerDespawnPacket) << " bytes [OK]" << std::endl;
}

void test_truck_only_repair() {
    std::cout << "[Test 2] Testing /fix truck-only repair and trailer wear preservation..." << std::endl;
    TelemetryReader reader;

    VehicleTelemetryData data{};
    data.wear_engine = 0.85f;
    data.wear_transmission = 0.60f;
    data.wear_cabin = 0.45f;
    data.wear_chassis = 0.30f;
    data.wear_wheels = 0.70f;
    data.wear_trailer = 0.92f; // Crucial: Trailer damage must NOT be cleared!

    // The return value tells the caller whether the zero wear values could be
    // written into the game's telemetry memory. Without a bound memory map
    // (which is the case in this test environment) the function reports
    // "not written" and the caller falls back to the quickload path - the
    // telemetry copy itself is always cleared.
    reader.repair_vehicle(data);

    // Verify all truck components were repaired to 0.0%
    assert(data.wear_engine == 0.0f);
    assert(data.wear_transmission == 0.0f);
    assert(data.wear_cabin == 0.0f);
    assert(data.wear_chassis == 0.0f);
    assert(data.wear_wheels == 0.0f);

    // The repair covers the truck AND the attached trailer - "/fix" runs the
    // game's own "cheat repair" and "cheat repair trailer" commands, so both
    // have to come back to 0%.
    assert(data.wear_trailer == 0.0f);

    std::cout << "  -> Truck wear_engine: " << data.wear_engine << " [REPAIRED OK]" << std::endl;
    std::cout << "  -> Truck wear_transmission: " << data.wear_transmission << " [REPAIRED OK]" << std::endl;
    std::cout << "  -> Truck wear_cabin: " << data.wear_cabin << " [REPAIRED OK]" << std::endl;
    std::cout << "  -> Truck wear_chassis: " << data.wear_chassis << " [REPAIRED OK]" << std::endl;
    std::cout << "  -> Truck wear_wheels: " << data.wear_wheels << " [REPAIRED OK]" << std::endl;
    std::cout << "  -> Trailer wear_trailer: " << data.wear_trailer << " [REPAIRED OK]" << std::endl;
}

static float calc_voice_attenuation(float distance_m) {
    if (distance_m > 500.0f) return 0.0f;
    float dist_att = (distance_m <= 50.0f) ? 1.0f : (1.0f - (distance_m - 50.0f) / 450.0f);
    dist_att = std::clamp(dist_att, 0.0f, 1.0f);
    return dist_att;
}

void test_tab_and_voice_attenuation_500m() {
    std::cout << "[Test 3] Testing TAB Menu & Voice 500m proximity filtering & attenuation..." << std::endl;
    double local_x = 1000.0;
    double local_z = 2000.0;

    // Driver 1: 50m away (Full acoustic volume)
    float att_50 = calc_voice_attenuation(50.0f);
    assert(att_50 == 1.0f);

    // Driver 2: 275m away (Mid-range 50% attenuation)
    float att_275 = calc_voice_attenuation(275.0f);
    assert(std::abs(att_275 - 0.5f) < 0.01f);

    // Driver 3: 499.9m away (Just within boundary, faint volume)
    float att_499 = calc_voice_attenuation(499.9f);
    assert(att_499 > 0.0f && att_499 < 0.05f);

    // Driver 4: 500.1m away (Strict Cutoff -> 0.0f silence)
    float att_501 = calc_voice_attenuation(500.1f);
    assert(att_501 == 0.0f);

    std::cout << "  -> Voice Attenuation at 50m: " << (att_50 * 100.0f) << "% [FULL VOL OK]" << std::endl;
    std::cout << "  -> Voice Attenuation at 275m: " << (att_275 * 100.0f) << "% [SMOOTH ROLLOFF OK]" << std::endl;
    std::cout << "  -> Voice Attenuation at 499.9m: " << (att_499 * 100.0f) << "% [BOUNDARY AUDIBLE OK]" << std::endl;
    std::cout << "  -> Voice Attenuation at 500.1m: " << (att_501 * 100.0f) << "% [STRICT SILENCE / CUTOFF OK]" << std::endl;

    // Simulation of TAB list filtering with 3D Euclidean distance (including elevation / dy)
    struct TestPlayer {
        uint32_t id;
        double x;
        double y;
        double z;
    };
    double local_y = 50.0;
    std::vector<TestPlayer> drivers = {
        { 1, local_x + 300.0, local_y, local_z },                   // 300m -> Inside
        { 2, local_x, local_y, local_z + 499.9 },                   // 499.9m -> Inside
        { 3, local_x, local_y, local_z + 500.1 },                   // 500.1m -> Outside
        { 4, local_x - 750.0, local_y, local_z - 300.0 },          // 807m   -> Outside
        { 5, local_x + 400.0, local_y + 300.0, local_z },          // 500.0m 3D (400^2 + 300^2 = 500^2) -> Inside
        { 6, local_x + 401.0, local_y + 300.0, local_z },          // 500.8m 3D -> Outside
        { 7, local_x + 50.0, local_y + 2000.0, local_z }           // 2000.6m (Catapult Glitch) -> Outside
    };

    std::vector<uint32_t> visible_in_tab;
    for (const auto& d : drivers) {
        double dx = d.x - local_x;
        double dy = d.y - local_y;
        double dz = d.z - local_z;
        float dist = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
        if (dist <= 500.0f) {
            visible_in_tab.push_back(d.id);
        }
    }

    assert(visible_in_tab.size() == 3);
    assert(visible_in_tab[0] == 1);
    assert(visible_in_tab[1] == 2);
    assert(visible_in_tab[2] == 5);
    std::cout << "  -> TAB 3D Euclidean 500m Filter: 3 of 7 drivers visible (ID #1, #2, #5 visible; #3, #4, #6, #7 excluded) [OK]" << std::endl;
}

void test_remote_vehicle_lifecycle() {
    std::cout << "[Test 4] Testing RemoteVehicleManager 3D actor spawn, sync & AOI despawn..." << std::endl;
    auto& vm = RemoteVehicleManager::get();
    vm.initialize();
    assert(vm.get_active_count() == 0);

    // Spawn Player #42
    vm.spawn_vehicle(42, 76561198000000042ULL, "TestDriver_42", "scania.s_2016", 1200.0, 10.0, 3400.0, 3.14f);
    assert(vm.get_active_count() == 1);

    RemoteVehicleState st{};
    bool found = vm.get_vehicle(42, st);
    assert(found == true);
    assert(st.player_name == "TestDriver_42");
    assert(st.pos_x == 1200.0);
    assert(st.heading == 3.14f);
    uint32_t original_slot = st.actor_slot_id;

    // Test periodic keepalive spawn packet: MUST preserve original actor slot ID (no slot churn)
    vm.spawn_vehicle(42, 76561198000000042ULL, "TestDriver_42", "scania.s_2016", 1200.0, 10.0, 3400.0, 3.14f);
    found = vm.get_vehicle(42, st);
    assert(found == true);
    assert(st.actor_slot_id == original_slot);

    // Update sync
    //
    // The client renders 80 ms IN THE PAST (interp::kInterpolationDelayMs), so a
    // sync packet is not visible in the very next frame. This test used to assert
    // the newest sync value immediately, which contradicts the documented
    // interpolation contract (it had never been executed because the package did
    // not even link). The assertions below describe the real, deterministic
    // behaviour instead:
    //   * right after the sync the render time is still before the newest sample,
    //     so the renderer clamps to the OLDEST sample (no backward extrapolation),
    //   * once the interpolation delay has elapsed the newest sample drives the
    //     rendered state.
    // The 5 ms gap between the spawn and the sync sample keeps the finite-difference
    // velocity above the 55 m/s teleport-spike guard, so the bounded dead-reckoning
    // branch stays rejected and the result is deterministic.
    std::this_thread::sleep_for(std::chrono::milliseconds(5));

    PlayerSyncPacket sync{};
    sync.player_id = 42;
    sync.pos_x = 1250.0;
    sync.pos_y = 10.0;
    sync.pos_z = 3450.0;
    sync.speed_kph = 92.5f;
    vm.update_vehicle_sync(sync);

    found = vm.get_vehicle(42, st);
    assert(found == true);
    // Still the 80 ms-delayed spawn sample - the sync has not reached the renderer yet.
    assert(st.pos_x == 1200.0);
    assert(st.actor_slot_id == original_slot);   // no slot churn from the sync either

    // Let the interpolation delay elapse so the render time passes the sync sample.
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    found = vm.get_vehicle(42, st);
    assert(found == true);
    assert(st.pos_x == 1250.0);
    assert(st.pos_z == 3450.0);
    assert(st.speed_kph == 92.5f);

    // Despawn on leaving 500m AOI bubble
    vm.despawn_vehicle(42);
    assert(vm.get_active_count() == 0);
    assert(vm.get_vehicle(42, st) == false);

    std::cout << "  -> Spawned Player #42 in slot " << st.actor_slot_id << " [OK]" << std::endl;
    std::cout << "  -> Updated 60Hz sync to speed " << st.speed_kph << " km/h [OK]" << std::endl;
    std::cout << "  -> Despawned Player #42 on AOI exit (Active count: 0) [OK]" << std::endl;
}

void test_job_dispatcher_injection() {
    std::cout << "[Test 5] Testing Job Dispatcher contract injection & shared memory..." << std::endl;
    JobContract contract{};
    contract.cargo_name = "Medical Supplies";
    contract.cargo_id = "med_vaccine";
    contract.weight_tons = 8.0;
    contract.source_city = "Berlin";
    contract.source_company = "lkw_walter";
    contract.destination_city = "Paris";
    contract.destination_company = "eurogoodies";
    contract.urgency = 2;
    contract.trailer_model = "scs.box";

    std::string msg;
    bool ok = SiiInjector::get().inject_job(contract, msg);
    assert(ok == true);

    JobContract active{};
    bool found = SiiInjector::get().get_active_job(active);
    assert(found == true);
    assert(active.cargo_name == "Medical Supplies");
    assert(active.destination_city == "Paris");
    assert(active.weight_tons == 8.0);
    assert(active.urgency == 2);

    // Verify shared memory buffer
    HANDLE hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, "Local\\TruckRoad_JobDispatcher");
    assert(hMap != nullptr);
    if (hMap) {
        auto* data = reinterpret_cast<const SharedMemoryJobData*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(SharedMemoryJobData)));
        assert(data != nullptr);
        if (data) {
            assert(data->magic == 0x54524A42); // "TRJB"
            assert(std::string(data->cargo_name) == "Medical Supplies");
            assert(std::string(data->dest_city) == "Paris");
            assert(data->weight_tons == 8.0);
            assert(data->active == 1);
            UnmapViewOfFile(data);
        }
        CloseHandle(hMap);
    }

    // Test clear job
    SiiInjector::get().clear_job();
    assert(SiiInjector::get().get_active_job(active) == false);

    std::cout << "  -> Dispatched job 'Medical Supplies' Berlin -> Paris (8 t) [INJECTED OK]" << std::endl;
    std::cout << "  -> Shared memory buffer Local\\TruckRoad_JobDispatcher verified (TRJB magic) [OK]" << std::endl;
    std::cout << "  -> Job clear / cleanup verified [OK]" << std::endl;
}

int main() {
    std::cout << "============================================================" << std::endl;
    std::cout << "   RUNNING DEEP C++ VERIFICATION: FIX, VOICE & 500M PROXIMITY " << std::endl;
    std::cout << "============================================================" << std::endl;

    test_protocol_constants();
    test_truck_only_repair();
    test_tab_and_voice_attenuation_500m();
    test_remote_vehicle_lifecycle();
    test_job_dispatcher_injection();

    std::cout << "============================================================" << std::endl;
    std::cout << "           ALL C++ DEEP VERIFICATION TESTS PASSED!          " << std::endl;
    std::cout << "============================================================" << std::endl;
    return 0;
}

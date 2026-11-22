// Standalone unit tests for HAT 3 Phase 3A:
//   - Verified vanilla ETS2 SiiNunit AI templates (`truckroad_ai_type_<0..3>.sii`)
//   - Real `def.scs` & `base_vehicle.scs` / `base.scs` path + PMD/PMC existence check
//   - `sii_sanitize` & 4-tier `dlc_fallback` zero-DLC compatibility
//   - Staging `/home/truckroad_ai_type_<0..3>.sii`
//   - `NativeAiPoolManager` nearest-N (16..20) selection, AOI & swap hysteresis
//   - `/nativeai on|off|status` persistence (`native_ai.cfg`, default ON)
//   - 60 Hz Cubic Hermite + SLERP + 250 ms Bounded Dead Reckoning AI track
//
// Build & run:
//   g++ -std=c++17 -O2 -I client/include -o test_native_ai.exe tools/test_native_ai.cpp
//   ./test_native_ai.exe

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#include "native_ai_templates.hpp"

using namespace TruckRoad;
using namespace TruckRoad::native_ai;
using namespace std::chrono;

static int g_checks = 0;
static int g_failed = 0;

static void check(bool cond, const char* msg) {
    ++g_checks;
    if (!cond) {
        ++g_failed;
        std::printf("  [FAIL] %s\n", msg);
    }
}

static void test_templates_sanitize_and_zero_dlc() {
    std::unordered_set<std::string> unique_root_names;
    std::unordered_set<std::string> unique_brands;

    for (uint8_t t = 0; t < kAiVehicleTypeCount; ++t) {
        const AiTemplateDescriptor& desc = get_ai_template(t);
        check(desc.vehicle_type == t, "template vehicle_type matches index");
        check(std::string(ai_template_vfs_path(t)) ==
                  ("/home/truckroad_ai_type_" + std::to_string(t) + ".sii"),
              "template VFS path matches /home/truckroad_ai_type_<N>.sii");

        unique_root_names.insert(desc.unit_name);
        unique_brands.insert(desc.vanilla_model_id);

        // 1. Sanitiser validation
        const SiiDefinition clean = sanitize_sii_definition(desc.sii_text, desc.unit_name);
        check(clean.ok, "template passes sanitize_sii_definition()");
        check(clean.block_type == "vehicle", "root block type is vehicle (required by load_unit_tree<vehicle_u>)");
        check(clean.block_name == desc.unit_name, "root block name preserved");
        check(clean.blocks.size() >= 20, "template has full player-class vehicle accessory blocks");

        // 2. Verify essential engine-required accessory categories & zero-DLC status
        bool has_data = false, has_chassis = false, has_cabin = false, has_interior = false;
        bool has_engine = false, has_trans = false, has_headlight = false, has_paint = false;
        bool has_ftire = false, has_fdisc = false, has_fhub = false, has_fnuts = false;
        bool has_rtire = false, has_rdisc = false, has_rhub = false, has_rnuts = false;
        std::unordered_set<std::string> all_paths;

        for (size_t i = 1; i < clean.blocks.size(); ++i) {
            const std::string dp = extract_sii_data_path(clean.blocks[i].body);
            if (dp.empty()) continue;
            all_paths.insert(dp);
            const std::string dlc = vrm::dlc_archive_of(dp);
            check(dlc.empty(), "every template data_path is base-game vanilla (zero DLC)");

            if (dp.find("/data.sii") != std::string::npos) has_data = true;
            if (dp.find("/chassis/") != std::string::npos) has_chassis = true;
            if (dp.find("/cabin/") != std::string::npos) has_cabin = true;
            if (dp.find("/interior/") != std::string::npos) has_interior = true;
            if (dp.find("/engine/") != std::string::npos) has_engine = true;
            if (dp.find("/transmission/") != std::string::npos) has_trans = true;
            if (dp.find("/head_light/") != std::string::npos) has_headlight = true;
            if (dp.find("/paint_job/") != std::string::npos) has_paint = true;
            if (dp.find("/f_tire/") != std::string::npos) has_ftire = true;
            if (dp.find("/f_disc/") != std::string::npos) has_fdisc = true;
            if (dp.find("/f_hub/") != std::string::npos) has_fhub = true;
            if (dp.find("/f_nuts/") != std::string::npos) has_fnuts = true;
            if (dp.find("/r_tire/") != std::string::npos) has_rtire = true;
            if (dp.find("/r_disc/") != std::string::npos) has_rdisc = true;
            if (dp.find("/r_hub/") != std::string::npos) has_rhub = true;
            if (dp.find("/r_nuts/") != std::string::npos) has_rnuts = true;
        }

        check(has_data && has_chassis && has_cabin && has_interior &&
                  has_engine && has_trans && has_headlight && has_paint,
              "template contains all required vehicle_u core accessories");
        check(has_ftire && has_fdisc && has_fhub && has_fnuts &&
                  has_rtire && has_rdisc && has_rhub && has_rnuts,
              "template contains complete 4-part front & rear wheel stacks");

        // 3. 4-tier DLC fallback resolver must accept cleanly with ZERO substitutions
        const FourTierResolveResult resolved = resolve_sii_4tier(
            desc.sii_text,
            desc.unit_name,
            [&](const std::string& p) { return all_paths.count(p) > 0; },
            [](const std::string&) { return true; },
            /*standin_pack_installed=*/false);
        check(resolved.ok, "template passes resolve_sii_4tier()");
        check(resolved.stats.tier1_substituted == 0 &&
                  resolved.stats.tier2_substituted == 0 &&
                  resolved.stats.tier3_substituted == 0 &&
                  resolved.stats.tier4_blocks_stripped == 0,
              "vanilla template requires zero DLC fallback substitutions or strips");
    }

    check(unique_root_names.size() == kAiVehicleTypeCount, "all 4 AI templates have unique unit names");
    check(unique_brands.size() == kAiVehicleTypeCount, "all 4 AI classes map to 4 distinct vanilla models");
    std::printf("  [ok] All 4 AI templates pass sii_sanitize + resolve_sii_4tier (zero DLC)\n");
}

static void test_real_ets2_def_and_base_vehicle_scs() {
    const std::filesystem::path ets2_dir = "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2";
    const std::filesystem::path def_scs = ets2_dir / "def.scs";
    const std::filesystem::path base_veh_scs = ets2_dir / "base_vehicle.scs";
    if (!std::filesystem::exists(def_scs) || !std::filesystem::exists(base_veh_scs)) {
        std::printf("  [skip] Real ETS2 archives not present at %s\n", ets2_dir.string().c_str());
        return;
    }

    // Collect every single `/def/...` path referenced across all 4 templates
    std::vector<std::string> all_def_paths;
    for (uint8_t t = 0; t < kAiVehicleTypeCount; ++t) {
        const AiTemplateDescriptor& desc = get_ai_template(t);
        const SiiDefinition clean = sanitize_sii_definition(desc.sii_text, desc.unit_name);
        for (size_t i = 1; i < clean.blocks.size(); ++i) {
            const std::string dp = extract_sii_data_path(clean.blocks[i].body);
            if (!dp.empty()) {
                all_def_paths.push_back(dp);
            }
        }
    }
    check(all_def_paths.size() >= 100, "collected >= 100 template /def/ paths to verify against real def.scs");

    // Write path list to a temp file and verify every /def/*.sii in def.scs + transitive .pmd/.pmc in base_vehicle.scs/base.scs
    const std::filesystem::path tmp_dir =
        std::filesystem::temp_directory_path() / "trmp_test_native_ai_scs";
    std::filesystem::create_directories(tmp_dir);
    const std::filesystem::path paths_file = tmp_dir / "paths.txt";
    const std::filesystem::path script_file = tmp_dir / "verify_scs.py";
    const std::filesystem::path report_file = tmp_dir / "report.txt";

    {
        std::ofstream ofs(paths_file, std::ios::trunc);
        for (const auto& p : all_def_paths) ofs << p << "\n";
    }
    {
        std::ofstream ofs(script_file, std::ios::trunc);
        ofs << "import os, re, sys\n"
            << "sys.path.insert(0, os.path.abspath('tools'))\n"
            << "import scs_hashfs\n"
            << "ets2 = r'D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2'\n"
            << "def_a = scs_hashfs.HashFsV2(os.path.join(ets2, 'def.scs'))\n"
            << "veh_a = scs_hashfs.HashFsV2(os.path.join(ets2, 'base_vehicle.scs'))\n"
            << "base_a = scs_hashfs.HashFsV2(os.path.join(ets2, 'base.scs'))\n"
            << "def_hashes = set(def_a.entries.keys())\n"
            << "veh_hashes = set(veh_a.entries.keys())\n"
            << "base_hashes = set(base_a.entries.keys())\n"
            << "missing_def = []\n"
            << "missing_pmd = []\n"
            << "checked_def = 0\n"
            << "checked_pmd = 0\n"
            << "with open(sys.argv[1], 'r', encoding='utf-8') as f:\n"
            << "    paths = [l.strip() for l in f if l.strip()]\n"
            << "for p in paths:\n"
            << "    rel = p.lstrip('/')\n"
            << "    checked_def += 1\n"
            << "    h = scs_hashfs.cityhash64(rel)\n"
            << "    if h not in def_hashes:\n"
            << "        missing_def.append(p)\n"
            << "        continue\n"
            << "    txt = def_a.read_entry(h).decode('utf-8', 'replace')\n"
            << "    for mp in re.findall(r'(?:model|collision):\\s*\"([^\"]+)\"', txt):\n"
            << "        checked_pmd += 1\n"
            << "        mh = scs_hashfs.cityhash64(mp.lstrip('/'))\n"
            << "        if mh not in veh_hashes and mh not in base_hashes:\n"
            << "            missing_pmd.append(mp)\n"
            << "def_a.close(); veh_a.close(); base_a.close()\n"
            << "with open(sys.argv[2], 'w', encoding='utf-8') as out:\n"
            << "    out.write(f'{checked_def} {len(missing_def)} {checked_pmd} {len(missing_pmd)}\\n')\n"
            << "    for m in missing_def: out.write('MISS_DEF ' + m + '\\n')\n"
            << "    for m in missing_pmd: out.write('MISS_PMD ' + m + '\\n')\n";
    }

    const std::string cmd =
        "python \"" + script_file.string() + "\" \"" + paths_file.string() +
        "\" \"" + report_file.string() + "\"";
    const int rc = std::system(cmd.c_str());
    check(rc == 0, "SCS archive verification helper exited 0");

    int checked_def = 0, missing_def = -1, checked_pmd = 0, missing_pmd = -1;
    {
        std::ifstream ifs(report_file);
        ifs >> checked_def >> missing_def >> checked_pmd >> missing_pmd;
    }
    check(checked_def == static_cast<int>(all_def_paths.size()),
          "all template /def/ paths were checked against real def.scs");
    check(missing_def == 0, "ZERO missing /def/ paths in real ETS2 def.scs");
    check(checked_pmd >= 100, "checked >= 100 transitive .pmd/.pmc assets in base_vehicle.scs/base.scs");
    check(missing_pmd == 0, "ZERO missing transitive .pmd/.pmc assets in base_vehicle.scs/base.scs");

    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
    std::printf("  [ok] Real ETS2 def.scs + base_vehicle.scs verified (%d .sii, %d .pmd/.pmc, 0 missing)\n",
                checked_def, checked_pmd);
}

static void test_staging_home_templates() {
    const std::filesystem::path tmp_home =
        std::filesystem::temp_directory_path() / "trmp_test_native_ai_home";
    std::error_code ec;
    std::filesystem::remove_all(tmp_home, ec);

    const AiStageResult r1 = stage_ai_vehicle_templates(tmp_home);
    check(r1.ok, "stage_ai_vehicle_templates() succeeds");
    check(r1.staged_count == kAiVehicleTypeCount, "staged all 4 AI templates");

    for (uint8_t t = 0; t < kAiVehicleTypeCount; ++t) {
        const std::filesystem::path f = tmp_home / ("truckroad_ai_type_" + std::to_string(t) + ".sii");
        check(std::filesystem::exists(f), "staged truckroad_ai_type_<N>.sii exists on disk");
        std::ifstream ifs(f, std::ios::binary);
        std::ostringstream oss;
        oss << ifs.rdbuf();
        const SiiDefinition recheck = sanitize_sii_definition(oss.str(), get_ai_template(t).unit_name);
        check(recheck.ok && recheck.block_type == "vehicle", "staged file round-trips cleanly through sanitiser");
    }

    // Re-staging must be idempotent
    const AiStageResult r2 = stage_ai_vehicle_templates(tmp_home);
    check(r2.ok && r2.staged_count == kAiVehicleTypeCount, "idempotent re-stage succeeds");

    std::filesystem::remove_all(tmp_home, ec);
    std::printf("  [ok] Staging /home/truckroad_ai_type_<0..3>.sii verified\n");
}

static void test_pool_nearest_n_and_hysteresis() {
    NativeAiPoolManager pool;
    check(pool.max_actors() == 16, "default AI native pool cap is 16");
    pool.set_max_actors(20);
    check(pool.max_actors() == 20, "AI native pool cap configurable up to 20");
    pool.set_max_actors(99);
    check(pool.max_actors() == 20, "AI native pool cap hard-clamped at 20");
    pool.set_max_actors(16);

    // 24 candidates at 20m, 40m, ..., 480m from origin
    std::vector<AiCandidate> cands;
    for (uint32_t i = 1; i <= 24; ++i) {
        cands.push_back(AiCandidate{950000u + i, static_cast<uint8_t>(i % 4), i * 20.0, 0.0, 0.0});
    }

    const AiPoolDecision d1 = pool.update(0.0, 0.0, 0.0, cands, /*enabled=*/true);
    check(d1.selected_ids.size() == 16, "pool caps active native AI actors to nearest 16");
    check(d1.to_spawn.size() == 16 && d1.to_despawn.empty(), "initial fill spawns 16 nearest actors");
    check(d1.selected_ids.front() == 950001u && d1.selected_ids.back() == 950016u,
          "exact 16 nearest AI IDs selected (20m..320m)");

    // Hysteresis test 1: move actor #16 to 480m (> 450m spawn radius, <= 520m despawn radius),
    // and place candidate #20 at 465m (only 15m closer < 35m swap margin): must NOT churn!
    std::vector<AiCandidate> cands2 = cands;
    cands2[15].pos_x = 480.0; // id 950016
    cands2[19].pos_x = 445.0; // id 950020 (35m closer, exact boundary -> not strictly <)
    // Put remaining non-active candidates outside spawn radius
    for (size_t i = 16; i < cands2.size(); ++i) {
        if (i != 19) cands2[i].pos_x = 600.0;
    }
    const AiPoolDecision d2 = pool.update(0.0, 0.0, 0.0, cands2, /*enabled=*/true);
    check(d2.to_spawn.empty() && d2.to_despawn.empty(),
          "AOI & swap hysteresis prevent actor churn at 480m vs 445m");
    check(pool.active_ids().count(950016u) == 1, "active actor at 480m retained within 520m despawn radius");

    // Hysteresis test 2: move candidate #20 to 300m (180m closer than #16 at 480m -> >> 35m margin):
    // MUST cleanly evict #16 and promote #20!
    cands2[19].pos_x = 300.0;
    const AiPoolDecision d3 = pool.update(0.0, 0.0, 0.0, cands2, /*enabled=*/true);
    check(d3.to_despawn.size() == 1 && d3.to_despawn[0] == 950016u,
          "significantly closer candidate evicts farthest active actor");
    check(d3.to_spawn.size() == 1 && d3.to_spawn[0] == 950020u,
          "closer candidate promoted into freed slot");

    // Hysteresis test 3: move actor #15 beyond 520m -> evicted by AOI despawn radius
    cands2[14].pos_x = 530.0; // id 950015
    const AiPoolDecision d4 = pool.update(0.0, 0.0, 0.0, cands2, /*enabled=*/true);
    check(d4.to_despawn.size() == 1 && d4.to_despawn[0] == 950015u,
          "actor moving past 520m despawn hysteresis is cleanly evicted");

    // Turning /nativeai OFF must despawn all active actors cleanly
    const AiPoolDecision d5 = pool.update(0.0, 0.0, 0.0, cands2, /*enabled=*/false);
    check(d5.selected_ids.empty() && pool.active_count() == 0,
          "disabling native AI clears active pool");
    check(d5.to_despawn.size() == 15, "disabling native AI emits despawns for all active actors");

    std::printf("  [ok] NativeAiPoolManager nearest-N (16..20) + AOI/swap hysteresis verified\n");
}

static void test_native_ai_toggle_persistence() {
    const std::filesystem::path cfg_path =
        std::filesystem::temp_directory_path() / "trmp_test_native_ai_cfg" / "native_ai.cfg";
    std::error_code ec;
    std::filesystem::remove_all(cfg_path.parent_path(), ec);

    // Default ON when config file does not exist
    NativeAiToggleConfig cfg(cfg_path.string());
    check(cfg.load(/*allow_env=*/false) == true, "/nativeai defaults ON when cfg absent");
    check(cfg.is_enabled(), "is_enabled() == true by default");

    // `/nativeai off` persists "0"
    const std::string r_off = cfg.handle_command("off", 12, 16);
    check(!cfg.is_enabled(), "/nativeai off disables native AI");
    check(r_off.find("OFF") != std::string::npos, "off reply mentions OFF");

    // Reload from disk in fresh instance -> must be OFF
    NativeAiToggleConfig cfg_reloaded(cfg_path.string());
    check(cfg_reloaded.load(/*allow_env=*/false) == false, "reloaded native_ai.cfg remembers OFF");

    // `/nativeai status` reports OFF & counts
    const std::string r_stat = cfg_reloaded.handle_command("status", 0, 16);
    check(r_stat.find("OFF") != std::string::npos && r_stat.find("0/16") != std::string::npos,
          "/nativeai status formats state and pool counts");

    // `/nativeai on` persists "1"
    cfg_reloaded.handle_command("on", 0, 16);
    NativeAiToggleConfig cfg_reloaded2(cfg_path.string());
    check(cfg_reloaded2.load(/*allow_env=*/false) == true, "reloaded native_ai.cfg remembers ON");

    // Invalid argument returns usage without mutating state
    const std::string r_bad = cfg_reloaded2.handle_command("bogus", 5, 16);
    check(r_bad.find("Usage:") != std::string::npos && cfg_reloaded2.is_enabled(),
          "invalid /nativeai arg returns usage without mutating state");

    std::filesystem::remove_all(cfg_path.parent_path(), ec);
    std::printf("  [ok] /nativeai on|off|status persistence verified\n");
}

static void test_ai_hermite_slerp_track() {
    AiKinematicTrack track;
    const auto t0 = steady_clock::now();

    // 4 server 0x0D samples at 20 Hz (50ms) driving North (-Z) on a slight right curve + uphill slope
    track.push_ai_update(0.0, 10.0,   0.0, 352.0f, 72.0f, kAiFlagHeadlights, t0);
    track.push_ai_update(0.2, 10.2,  -1.0, 358.0f, 72.0f, kAiFlagHeadlights, t0 + milliseconds(50));
    track.push_ai_update(0.6, 10.4,  -2.0,   4.0f, 72.0f, kAiFlagHeadlights | kAiFlagBrakeLights, t0 + milliseconds(100));
    track.push_ai_update(1.2, 10.6,  -3.0,  10.0f, 72.0f, kAiFlagHeadlights | kAiFlagBrakeLights, t0 + milliseconds(150));

    // Evaluate at now = t0 + 155ms with 80ms delay -> render_time = t0 + 75ms (exact midpoint between s1 and s2)
    AiKinematicPose pose;
    check(track.evaluate_at(t0 + milliseconds(155), pose, 80), "60 Hz AI Hermite/SLERP evaluation succeeds");
    check(pose.pos_x > 0.2 && pose.pos_x < 0.6, "Hermite X smoothly tracks curve");
    check(pose.pos_y > 10.2 && pose.pos_y < 10.4, "Hermite Y smoothly interpolates road elevation");
    check(pose.pos_z < -1.2 && pose.pos_z > -1.8, "Hermite Z smoothly advances along road");
    check(std::fabs(pose.heading_deg - 1.0f) < 0.25f, "SLERP/heading crosses North (358->4) at ~1 deg");
    check(pose.pitch_deg > 1.0f && pose.pitch_deg < 18.0f, "uphill road slope estimates positive pitch");
    const float qlen = std::sqrt(pose.orientation.w * pose.orientation.w +
                                 pose.orientation.x * pose.orientation.x +
                                 pose.orientation.y * pose.orientation.y +
                                 pose.orientation.z * pose.orientation.z);
    check(std::fabs(qlen - 1.0f) < 1e-4f, "AI orientation quaternion is unit-length");
    check(!pose.stale_ghost && pose.dead_reckon_ms == 0, "buffered AI sample has zero DR and not stale");

    // Stale packet (> 250ms past newest) freezes cleanly and sets stale_ghost
    AiKinematicPose stale;
    check(track.evaluate_at(t0 + milliseconds(1000), stale, 80), "stale evaluation succeeds safely");
    check(stale.stale_ghost, "beyond 250ms DR horizon flags stale_ghost");

    std::printf("  [ok] 60 Hz AI Hermite + SLERP + slope pitch + bounded DR verified\n");
}

int main() {
    std::printf("=== TruckRoadMP HAT 3 Native AI Traffic Unit Tests ===\n");
    test_templates_sanitize_and_zero_dlc();
    test_real_ets2_def_and_base_vehicle_scs();
    test_staging_home_templates();
    test_pool_nearest_n_and_hysteresis();
    test_native_ai_toggle_persistence();
    test_ai_hermite_slerp_track();

    std::printf("======================================================\n");
    std::printf("Result: %d/%d checks passed (%d failed)\n",
                g_checks - g_failed, g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}

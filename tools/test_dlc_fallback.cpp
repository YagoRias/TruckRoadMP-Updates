// Standalone unit tests for Hat D2: 4-Tier DLC Fallback Resolver, multi-block
// SII sanitisation, slave_trailer chain preservation, 1.54+ Cargo DLC proxy,
// and paired slot_name[] / slot_hookup[] compaction.
//
//   g++ -std=c++17 -I client/include -o test_dlc_fallback.exe tools/test_dlc_fallback.cpp

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unordered_set>

#include "dlc_fallback.hpp"
#include "vehicle_customization.hpp"

using namespace TruckRoad;
using namespace TruckRoad::vrm;

static int g_checks = 0;
static int g_failed = 0;

static void check(bool cond, const char* msg) {
    ++g_checks;
    if (!cond) {
        ++g_failed;
        printf("  [FAIL] %s\n", msg);
    }
}

static void test_dlc_table_precision() {
    // Base def.scs trucks MUST NOT match any DLC archive!
    check(dlc_archive_of("/def/vehicle/truck/daf.xf/chassis/4x2.sii").empty(),
          "base daf.xf is not a DLC");
    check(dlc_archive_of("/def/vehicle/truck/iveco.hiway/chassis/4x2.sii").empty(),
          "base iveco.hiway is not a DLC");
    check(dlc_archive_of("/def/vehicle/truck/renault.t/chassis/4x2.sii").empty(),
          "base renault.t is not a DLC");
    check(dlc_archive_of("/def/vehicle/truck/mercedes.actros/chassis/4x2.sii").empty(),
          "base mercedes.actros is not a DLC");

    // Dot-qualified DLC trucks MUST match their exact DLC archive.
    check(dlc_archive_of("/def/vehicle/truck/daf.2021/chassis/4x2.sii") == "dlc_daf_2021.scs",
          "daf.2021 maps to dlc_daf_2021.scs");
    check(dlc_archive_of("/def/vehicle/truck/daf.xd/cabin/sleeper.sii") == "dlc_daf_xd.scs",
          "daf.xd maps to dlc_daf_xd.scs");
    check(dlc_archive_of("/def/vehicle/truck/iveco.sway/chassis/4x2.sii") == "dlc_iveco_sway.scs",
          "iveco.sway maps to dlc_iveco_sway.scs");
    check(dlc_archive_of("/def/vehicle/truck/volvo.fh_2024/chassis/4x2.sii") == "dlc_volvo_fh_2024.scs",
          "volvo.fh_2024 maps to dlc_volvo_fh_2024.scs");
    check(dlc_archive_of("/def/vehicle/cargo/heavy_cargo/accessory_asph_miller.sii") == "dlc_heavy_cargo.scs",
          "heavy_cargo maps to dlc_heavy_cargo.scs");
    check(dlc_archive_of("/def/vehicle/truck/scania.s_2016/accessory/toyhang/toys/dice.sii") == "dlc_toys.scs",
          "toys maps to dlc_toys.scs");
    printf("  [ok] DLC archive table precision\n");
}

static void test_tier_classification_and_fallbacks() {
    // Tier 1: safety-critical never empty
    check(classify_part_tier("/def/vehicle/truck/daf.2021/head_light/led.sii") == PartFallbackTier::Tier1SafetyCritical,
          "head_light is Tier 1");
    check(classify_part_tier("/def/vehicle/truck/daf.2021/accessory/r_bumper/custom.sii") == PartFallbackTier::Tier1SafetyCritical,
          "r_bumper is Tier 1");
    check(classify_part_tier("/def/vehicle/f_tire/michelin_315.sii") == PartFallbackTier::Tier1SafetyCritical,
          "f_tire is Tier 1");
    check(classify_part_tier("/def/vehicle/t_wheel/krone_385_65_r22_5.sii") == PartFallbackTier::Tier1SafetyCritical,
          "t_wheel is Tier 1");

    check(tier1_vanilla_fallback("/def/vehicle/truck/daf.2021/head_light/led.sii") ==
              "/def/vehicle/truck/daf.xf_euro6/head_light/standard.sii",
          "daf.2021 headlight falls back to daf.xf_euro6 standard headlight");
    check(tier1_vanilla_fallback("/def/vehicle/f_tire/michelin_315.sii") ==
              "/def/vehicle/f_tire/1.sii",
          "missing f_tire falls back to vanilla f_tire/1.sii");
    check(tier1_vanilla_fallback("/def/vehicle/t_wheel/krone_385_65_r22_5.sii") ==
              "/def/vehicle/t_wheel/single.sii",
          "missing t_wheel falls back to vanilla t_wheel/single.sii");

    // Tier 2: trailer_def matching (body_type, chain_type, axles, length)
    check(tier2_vanilla_trailer_def_match("trailer_def.feldbinder.kip.single_3.silo") ==
              "trailer_def.scs.silo.single_3_10.silo",
          "feldbinder silo matches vanilla scs.silo");
    check(tier2_vanilla_trailer_def_match("trailer_def.krone.coolliner.bdouble_2_2.reefer") ==
              "trailer_def.scs.box.bdouble_2_2.reefer",
          "krone bdouble reefer matches vanilla scs.box bdouble reefer");
    check(tier2_vanilla_trailer_def_match("trailer_def.krone.boxliner.single_3.container_20") ==
              "trailer_def.scs.gooseneck.single_3_20.container",
          "krone 20ft container matches vanilla 20ft gooseneck");
    check(tier2_vanilla_trailer_def_match("trailer_def.schwarzmuller.lowloader.single_3.heavy") ==
              "trailer_def.scs.lowloader.single_3_ln.long",
          "heavy lowloader matches vanilla scs.lowloader");

    // Tier 3: 1.54+ Cargo DLC proxies
    check(classify_part_tier("/def/vehicle/cargo/asph_miller/accessory_asph_miller.sii", "vehicle_cargo_accessory") ==
              PartFallbackTier::Tier3Cargo,
          "cargo accessory is Tier 3");
    check(tier3_vanilla_cargo_proxy("/def/vehicle/cargo/asph_miller/accessory_asph_miller.sii") ==
              "/def/vehicle/cargo/excavator/accessory_excavator.sii",
          "heavy asphalt miller maps to vanilla excavator proxy");
    check(tier3_vanilla_cargo_proxy("/def/vehicle/cargo/dlc_cont/accessory_cont_20ft.sii") ==
              "/def/vehicle/cargo/acetylene/accessory_container_20.sii",
          "20ft container maps to vanilla 20ft container proxy");
    check(tier3_vanilla_cargo_proxy("/def/vehicle/cargo/forest_harvesting/accessory_timber.sii") ==
              "/def/vehicle/cargo/logs/accessory_area_cylinder_12m.sii",
          "forestry cargo maps to vanilla logs proxy");

    // Tier 4: cosmetic
    check(classify_part_tier("/def/vehicle/truck/scania.s_2016/accessory/toyhang/toys/dice.sii",
                             "vehicle_addon_accessory") == PartFallbackTier::Tier4Cosmetic,
          "cabin toy is Tier 4");
    printf("  [ok] 4-tier classification and vanilla fallbacks\n");
}

static void test_slot_hookup_pair_compaction() {
    SiiBlock addon;
    addon.type = "vehicle_addon_accessory";
    addon.name = ".r_grill";
    addon.body =
        "\t\tslot_name: 4\n"
        "\t\tslot_name[0]: \"slot_0\"\n"
        "\t\tslot_name[1]: \"slot_1\"\n"
        "\t\tslot_name[2]: \"slot_2\"\n"
        "\t\tslot_name[3]: \"slot_3\"\n"
        "\t\tslot_hookup: 4\n"
        "\t\tslot_hookup[0]: \"dlc_light_a.addon_hookup\"\n"
        "\t\tslot_hookup[1]: \"light_stock.addon_hookup\"\n"
        "\t\tslot_hookup[2]: \"dlc_beacon_b.addon_hookup\"\n"
        "\t\tslot_hookup[3]: \"horn_stock.addon_hookup\"\n"
        "\t\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/r_grill/shape1_h.sii\"\n";

    const size_t pruned = prune_slot_hookup_pairs(addon, [](const std::string& h) {
        return h.find("dlc_") == std::string::npos;
    });
    check(pruned == 2, "pruned exactly 2 DLC hookup pairs");
    check(addon.body.find("slot_name: 2\n") != std::string::npos, "slot_name count updated to 2");
    check(addon.body.find("slot_hookup: 2\n") != std::string::npos, "slot_hookup count updated to 2");
    check(addon.body.find("slot_name[0]: \"slot_1\"") != std::string::npos, "slot_name[0] compacted to slot_1");
    check(addon.body.find("slot_name[1]: \"slot_3\"") != std::string::npos, "slot_name[1] compacted to slot_3");
    check(addon.body.find("slot_hookup[0]: \"light_stock.addon_hookup\"") != std::string::npos,
          "slot_hookup[0] paired with slot_1");
    check(addon.body.find("slot_hookup[1]: \"horn_stock.addon_hookup\"") != std::string::npos,
          "slot_hookup[1] paired with slot_3");
    check(addon.body.find("slot_name[2]") == std::string::npos, "no stale slot_name[2]");
    check(addon.body.find("dlc_light_a") == std::string::npos, "removed DLC hookup gone");
    check(addon.body.find("data_path:") != std::string::npos, "data_path preserved");
    printf("  [ok] slot_name[] / slot_hookup[] pair compaction\n");
}

static void test_full_4tier_multiblock_truck_and_trailer() {
    // Multi-block truck export mixing:
    //  - Tier 1 DLC truck chassis + headlight + Michelin front tires (must substitute, NEVER delete)
    //  - Tier 4 DLC cabin toy block (must strip + re-index parent accessories[])
    //  - Surviving addon block with mixed stock + DLC hookups (must compact slot_name[]/slot_hookup[])
    //  - Quoted path containing word "external" (must NOT trip external-directive filter!)
    const std::string truck_sii =
        "SiiNunit\n"
        "{\n"
        "vehicle : _nameless.remote.truck {\n"
        "\taccessories: 5\n"
        "\taccessories[0]: .chassis\n"
        "\taccessories[1]: .headlight\n"
        "\taccessories[2]: .ftire\n"
        "\taccessories[3]: .toy_dice\n"
        "\taccessories[4]: .r_grill\n"
        "}\n"
        "vehicle_accessory : .chassis {\n"
        "\tdata_path: \"/def/vehicle/truck/daf.2021/chassis/4x2.sii\"\n"
        "}\n"
        "vehicle_accessory : .headlight {\n"
        "\tdata_path: \"/def/vehicle/truck/daf.2021/head_light/led.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .ftire {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/f_tire/michelin_315_80.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .toy_dice {\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/toyhang/toys/external_dice.sii\"\n"
        "}\n"
        "vehicle_addon_accessory : .r_grill {\n"
        "\tslot_name: 2\n"
        "\tslot_name[0]: \"slot_0\"\n"
        "\tslot_name[1]: \"slot_1\"\n"
        "\tslot_hookup: 2\n"
        "\tslot_hookup[0]: \"toys_flag.addon_hookup\"\n"
        "\tslot_hookup[1]: \"smalllight1.addon_hookup\"\n"
        "\tdata_path: \"/def/vehicle/truck/scania.s_2016/accessory/r_grill/shape1_h.sii\"\n"
        "}\n"
        "}\n";

    // Simulate a vanilla-only client (owns base def.scs, owns zero DLCs).
    auto is_vanilla = [](const std::string& p) {
        return dlc_family_of(p).empty();
    };
    auto is_hookup_vanilla = [](const std::string& h) {
        return h.find("toys_") == std::string::npos;
    };

    const FourTierResolveResult res =
        resolve_sii_4tier(truck_sii, "trump_7_truck", is_vanilla, is_hookup_vanilla, false);
    check(res.ok, "multi-block truck resolves cleanly");
    check(res.definition.blocks.size() == 5, "root + 4 surviving blocks (1 Tier 4 toy stripped)");
    check(res.stats.tier1_substituted == 3, "3 Tier 1 parts substituted (chassis, headlight, ftire)");
    check(res.stats.tier4_blocks_stripped == 1, "1 Tier 4 cosmetic block stripped");
    check(res.stats.tier4_hookups_pruned == 1, "1 DLC hookup pruned");
    check(res.definition.text.find("/def/vehicle/truck/daf.xf_euro6/chassis/4x2.sii") != std::string::npos,
          "Tier 1 chassis substituted with vanilla daf.xf_euro6");
    check(res.definition.text.find("/def/vehicle/truck/daf.xf_euro6/head_light/standard.sii") != std::string::npos,
          "Tier 1 headlight substituted with vanilla daf.xf_euro6 standard");
    check(res.definition.text.find("/def/vehicle/f_tire/1.sii") != std::string::npos,
          "Tier 1 tire substituted with vanilla f_tire/1.sii");
    check(res.definition.text.find(".toy_dice") == std::string::npos,
          "Tier 4 toy block & parent reference completely removed");
    check(res.definition.text.find("accessories: 4") != std::string::npos,
          "parent accessories count updated to 4");
    check(res.definition.text.find("accessories[3]: .r_grill") != std::string::npos,
          "accessories[3] contiguously re-indexed to .r_grill");
    check(res.definition.text.find("slot_name: 1") != std::string::npos &&
              res.definition.text.find("slot_hookup: 1") != std::string::npos &&
              res.definition.text.find("slot_name[0]: \"slot_1\"") != std::string::npos,
          "surviving addon slot arrays compacted to length 1");

    // Multi-block B-double trailer with slave_trailer + 3 DLC wheels + 1.54+ Cargo DLC.
    const std::string bdouble_sii =
        "SiiNunit\n"
        "{\n"
        "trailer : .master {\n"
        "\ttrailer_definition: trailer_def.krone.coolliner.bdouble_2_2.reefer\n"
        "\tslave_trailer: .slave\n"
        "\taccessories[]: .master.chassis\n"
        "\taccessories[]: .master.w0\n"
        "\taccessories[]: .master.w1\n"
        "\taccessories[]: .master.cargo\n"
        "}\n"
        "vehicle_accessory : .master.chassis {\n"
        "\tdata_path: \"/def/vehicle/trailer/krone/coolliner/chassis.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .master.w0 {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/t_wheel/krone_385_65_r22_5.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .master.w1 {\n"
        "\toffset: 2\n"
        "\tdata_path: \"/def/vehicle/t_wheel/krone_385_65_r22_5.sii\"\n"
        "}\n"
        "vehicle_cargo_accessory : .master.cargo {\n"
        "\tdata_path: \"/def/vehicle/cargo/heavy_cargo/accessory_asph_miller.sii\"\n"
        "}\n"
        "trailer : .slave {\n"
        "\taccessories[]: .slave.chassis\n"
        "\taccessories[]: .slave.w0\n"
        "}\n"
        "vehicle_accessory : .slave.chassis {\n"
        "\tdata_path: \"/def/vehicle/trailer/krone/coolliner/chassis_slave.sii\"\n"
        "}\n"
        "vehicle_wheel_accessory : .slave.w0 {\n"
        "\toffset: 0\n"
        "\tdata_path: \"/def/vehicle/t_wheel/krone_385_65_r22_5.sii\"\n"
        "}\n"
        "}\n";

    const FourTierResolveResult tres =
        resolve_sii_4tier(bdouble_sii, "trump_7_trailer", is_vanilla, is_hookup_vanilla, false);
    check(tres.ok, "multi-block b-double + cargo trailer resolves cleanly");
    check(tres.stats.slave_trailers_preserved == 1, "slave_trailer block preserved");
    check(tres.stats.tier3_substituted == 1, "Tier 3 cargo substituted");
    check(tres.definition.text.find("trailer_def.scs.box.bdouble_2_2.reefer") != std::string::npos,
          "Tier 2 trailer_def matched to vanilla bdouble reefer");
    check(tres.definition.text.find("slave_trailer: .slave") != std::string::npos,
          "slave_trailer link preserved");
    check(tres.definition.text.find("trailer : .slave") != std::string::npos,
          "slave trailer block kept intact");
    check(tres.definition.text.find("/def/vehicle/trailer/scs_box/curtain_sider/chassis_ca.sii") != std::string::npos,
          "slave trailer chassis mapped to vanilla fallback_slave chassis_ca.sii");
    check(tres.definition.text.find("/def/vehicle/cargo/excavator/accessory_excavator.sii") != std::string::npos,
          "Tier 3 heavy_cargo substituted with vanilla excavator proxy");
    check(tres.definition.text.find("krone_385_65_r22_5") == std::string::npos,
          "ALL 3 occurrences of krone wheel substituted (no leftover axles!)");
    check(tres.definition.text.find("/def/vehicle/t_wheel/single.sii") != std::string::npos,
          "trailer wheels mapped to vanilla t_wheel/single.sii");

    // Verify zero remaining unowned DLC paths!
    const auto remaining = collect_definition_paths(tres.definition.text);
    bool all_vanilla = true;
    for (const auto& p : remaining) {
        if (!is_vanilla(p)) all_vanilla = false;
    }
    check(all_vanilla, "every remaining path in resolved b-double is locally owned vanilla");
    printf("  [ok] full 4-tier multi-block truck + b-double + slave_trailer + 1.54 cargo pipeline\n");
}

static void test_vanilla_fallback_truck_template() {
    const std::string raw = vanilla_fallback_truck_sii();
    check(!raw.empty(), "vanilla_fallback_truck_sii() is non-empty");

    // 1. Must pass sii_sanitize directly.
    const SiiDefinition san = sanitize_sii_definition(raw, "truckroad_fallback_truck");
    check(san.ok, "vanilla fallback truck passes sii_sanitize");
    check(san.block_type == "vehicle", "vanilla fallback root block is 'vehicle'");
    check(san.block_name == "truckroad_fallback_truck", "vanilla fallback root block name preserved");
    check(san.blocks.size() == 56, "vanilla fallback has root + 55 verified accessory blocks");

    // 2. Must pass 4-tier dlc_fallback on a zero-DLC vanilla client with ZERO substitutions/strips!
    auto is_vanilla_only = [](const std::string& p) {
        return dlc_family_of(p).empty();
    };
    auto is_hookup_vanilla = [](const std::string&) { return true; };

    const FourTierResolveResult res = resolve_sii_4tier(
        raw, "truckroad_fallback_truck", is_vanilla_only, is_hookup_vanilla, false);
    check(res.ok, "vanilla fallback passes 4-tier dlc_fallback on zero-DLC client");
    check(res.stats.tier1_substituted == 0 && res.stats.tier2_substituted == 0 &&
              res.stats.tier3_substituted == 0 && res.stats.tier4_blocks_stripped == 0 &&
              res.stats.tier4_hookups_pruned == 0,
          "vanilla fallback needs zero DLC substitutions or strips");

    const auto paths = collect_definition_paths(res.definition.text);
    check(paths.size() == 55, "vanilla fallback references 55 /def/vehicle/ paths");
    bool all_non_dlc = true;
    for (const auto& p : paths) {
        if (!dlc_family_of(p).empty() || !is_safe_path(p)) {
            all_non_dlc = false;
            printf("  [FAIL] unexpected non-vanilla or unsafe path: %s\n", p.c_str());
        }
    }
    check(all_non_dlc, "all 55 vanilla fallback paths are safe base-game (non-DLC) paths");

    // 3. If ETS2 def.scs and tools/scs_hashfs.py exist on disk, verify every single
    //    referenced path actually exists inside real def.scs!
    const char* ets2_def_scs = "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\def.scs";
    std::error_code ec;
    if (std::filesystem::exists(ets2_def_scs, ec) &&
        std::filesystem::exists("tools\\scs_hashfs.py", ec)) {
        // Verify SCS# HashFS v2 header first
        FILE* f = std::fopen(ets2_def_scs, "rb");
        char magic[4] = {0};
        if (f) {
            std::fread(magic, 1, 4, f);
            std::fclose(f);
        }
        check(magic[0] == 'S' && magic[1] == 'C' && magic[2] == 'S' && magic[3] == '#',
              "ETS2 def.scs has valid SCS# HashFS header");

        // Cross-check all 55 paths against real def.scs via scs_hashfs.py
        const std::string cmd =
            "python -c \"import re,sys; sys.path.insert(0,'tools'); import scs_hashfs as h; "
            "a=h.HashFsV2(r'D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\def.scs'); "
            "txt=open('client/include/vehicle_customization.hpp','r',encoding='utf-8').read(); "
            "s=txt.find('vanilla_fallback_truck_sii'); "
            "paths=re.findall(r'/def/vehicle/[a-z0-9_./-]+\\.sii', txt[s:]); "
            "missing=[p for p in paths if h.cityhash64(p.lstrip('/')) not in a.entries]; "
            "sys.exit(0 if (len(paths)==55 and len(missing)==0) else 1)\"";
        const int rc = std::system(cmd.c_str());
        check(rc == 0, "all 55 vanilla fallback paths exist in real ETS2 def.scs");
    } else {
        printf("  [skip] real ETS2 def.scs path check (archive not present at default Steam path)\n");
    }

    printf("  [ok] vanilla SCS base-game fallback truck .sii template\n");
}

int main() {
    printf("dlc_fallback tests (Hat D2)\n");
    test_dlc_table_precision();
    test_tier_classification_and_fallbacks();
    test_slot_hookup_pair_compaction();
    test_full_4tier_multiblock_truck_and_trailer();
    test_vanilla_fallback_truck_template();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}

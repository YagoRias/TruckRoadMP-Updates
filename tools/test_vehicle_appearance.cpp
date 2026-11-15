// Standalone tests for the vehicle appearance layer
// (client/include/vehicle_appearance.hpp + client/src/vehicle_appearance.cpp).
//
// The layer turns the configuration a driver sent (cabin variant, chassis,
// wheel type, paint and the definition path of every accessory) into the
// visible description that the 3D renderer uses. It is the answer to
// "do I see the truck of my friend down to its finest modification?" - the
// accessories are recognised from their definition path, so a DLC that is not
// installed locally does not hide them.
//
//   g++ -std=c++17 -I client/include -o test.exe tools/test_vehicle_appearance.cpp \
//       client/src/vehicle_appearance.cpp

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#include "vehicle_appearance.hpp"
#include "vehicle_render_math.hpp"   // the stand-in colour of an accessory

using namespace TruckRoad;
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

// ---------------------------------------------------------------------------
// 1) The trailer families
// ---------------------------------------------------------------------------

static void test_trailer_families() {
    check(classify_trailer_body("krone.profiliner", "") == TrailerBody::CurtainSider,
          "a Krone profiliner is a curtain sider");
    check(classify_trailer_body("", "curtain_sider") == TrailerBody::CurtainSider,
          "the body type of the game is used as well");
    check(classify_trailer_body("schwarzmuller.ebi", "") == TrailerBody::CurtainSider,
          "a Schwarzmuller is a curtain sider");
    check(classify_trailer_body("kramera.pto", "") == TrailerBody::Tipper,
          "a tipper is recognised");
    check(classify_trailer_body("", "tipper") == TrailerBody::Tipper,
          "the tipper body type is recognised");
    check(classify_trailer_body("", "flatbed") == TrailerBody::Flatbed,
          "a flatbed is recognised");
    check(classify_trailer_body("", "tank") == TrailerBody::Tank,
          "a tank is recognised");
    check(classify_trailer_body("", "container") == TrailerBody::Container,
          "a container carrier is recognised");
    check(classify_trailer_body("", "car_carrier") == TrailerBody::CarCarrier,
          "a car carrier is recognised");
    check(classify_trailer_body("", "lowboy") == TrailerBody::Lowboy,
          "a lowboy is recognised");
    check(classify_trailer_body("", "bus") == TrailerBody::Bus,
          "a bus is recognised");
    check(classify_trailer_body("", "dry van") == TrailerBody::Box,
          "a closed box body is recognised");
    check(classify_trailer_body("something_unknown", "") == TrailerBody::Unknown,
          "an unknown trailer stays unknown");

    // The length of the body follows the family - a curtain sider is longer
    // than a tipper.
    assert(trailer_body_length(TrailerBody::CurtainSider) >
           trailer_body_length(TrailerBody::Tipper));
    assert(trailer_body_length(TrailerBody::CarCarrier) >
           trailer_body_length(TrailerBody::CurtainSider));
    assert(trailer_body_length(TrailerBody::Lowboy) <
           trailer_body_length(TrailerBody::CurtainSider));

    printf("  [ok] the trailer families\n");
}

// ---------------------------------------------------------------------------
// 2) The accessories are recognised from their definition path
// ---------------------------------------------------------------------------

static void test_accessories() {
    Appearance app;

    classify_accessory("/def/vehicle/truck/a/accessories/bull_bar/scania.s_2016.sii", app);
    check(app.bull_bar, "a bull bar is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/led_light_bar/xxx.sii", app);
    check(app.roof_light_bar, "a light bar is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/side_skirt/xxx.sii", app);
    check(app.side_skirt, "a side skirt is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/mudflap/xxx.sii", app);
    check(app.mud_flap, "a mud flap is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/exhaust_stack/xxx.sii", app);
    check(app.exhaust_stack, "an exhaust stack is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/roof_deflector/xxx.sii", app);
    check(app.roof_deflector, "a roof deflector is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/rear_spoiler/xxx.sii", app);
    check(app.spoiler, "a spoiler is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/chrome_grille/xxx.sii", app);
    check(app.chrome_grille, "a chrome grille is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/toolbox/xxx.sii", app);
    check(app.toolbox, "a toolbox is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/fuel_tank/xxx.sii", app);
    check(app.fuel_tank, "a fuel tank is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/sun_visor/xxx.sii", app);
    check(app.sun_visor, "a sun visor is recognised");

    classify_accessory("/def/vehicle/truck/a/accessories/roof_beacon_bar/xxx.sii", app);
    check(app.beacon_bar, "a beacon bar is recognised");

    // A path without any accessory must not switch anything on.
    Appearance clean;
    classify_accessory("/def/vehicle/truck/a/brand/scania.s_2016.sii", clean);
    check(!clean.bull_bar && !clean.roof_light_bar && !clean.side_skirt &&
              !clean.mud_flap && !clean.exhaust_stack && !clean.roof_deflector &&
              !clean.spoiler && !clean.chrome_grille && !clean.toolbox &&
              !clean.fuel_tank && !clean.sun_visor && !clean.beacon_bar,
          "an unrelated definition path switches nothing on");

    // An empty path is ignored.
    Appearance none;
    classify_accessory("", none);
    check(!none.bull_bar, "an empty path is ignored");

    printf("  [ok] the accessories\n");
}

// ---------------------------------------------------------------------------
// 3) The chassis decides the number of axles
// ---------------------------------------------------------------------------

static void test_chassis() {
    // 4x2 -> one driven axle, no tag axle -> 3 axles / 6 wheels
    assert(driven_axles(0) == 1);
    assert(tag_axles(0) == 0);
    // 6x2 -> one driven + one tag
    assert(driven_axles(1) == 1);
    assert(tag_axles(1) == 1);
    // 6x4 -> two driven, no tag
    assert(driven_axles(2) == 2);
    assert(tag_axles(2) == 0);
    // 8x4 -> two driven + two tag
    assert(driven_axles(3) == 2);
    assert(tag_axles(3) == 2);

    printf("  [ok] the chassis\n");
}

// ---------------------------------------------------------------------------
// 4) The cabin variant decides the height of the cab
// ---------------------------------------------------------------------------

static void test_cabin() {
    assert(cab_roof_height(0) < cab_roof_height(1));
    assert(cab_roof_height(1) < cab_roof_height(2));
    // A topline cab is more than half a metre taller than a normal one.
    assert(cab_roof_height(2) - cab_roof_height(0) > 0.5f);

    printf("  [ok] the cabin variant\n");
}

// ---------------------------------------------------------------------------
// 5) The complete appearance
// ---------------------------------------------------------------------------

static void test_build_appearance() {
    std::vector<std::string> parts = {
        "/def/vehicle/truck/a/accessories/bull_bar/scania.s_2016.sii",
        "/def/vehicle/truck/a/accessories/led_light_bar/scania.s_2016.sii",
        "/def/vehicle/truck/a/accessories/mudflap/scania.s_2016.sii",
    };

    const Appearance app = build_appearance(
        /*cabin*/ 2, /*chassis*/ 3, /*wheel*/ 1, /*paint*/ 2,
        "scania.s_2016", "krone.profiliner", "curtain_sider", parts);

    check(app.cabin_type == 2, "the cabin variant is kept");
    check(app.chassis_type == 3, "the chassis is kept");
    check(app.wheel_type == 1, "the wheel type is kept");
    check(app.paint_type == 2, "the paint type is kept");
    check(app.trailer_body == TrailerBody::CurtainSider, "the trailer family is derived");
    check(app.has_trailer, "a trailer is announced");
    check(app.bull_bar && app.roof_light_bar && app.mud_flap, "the accessories are found");
    check(app.side_fairing, "a topline cab has side fairings");
    check(app.fifth_wheel, "a 6x2 or bigger has a coupling plate");

    // Out of range values are clamped instead of being passed on.
    const Appearance clamped = build_appearance(9, 9, 9, 9, "", "", "", {});
    check(clamped.cabin_type == 2, "the cabin variant is clamped");
    check(clamped.chassis_type == 3, "the chassis is clamped");
    check(clamped.wheel_type == 3, "the wheel type is clamped");
    check(clamped.paint_type == 2, "the paint type is clamped");

    // A truck without a trailer has no trailer body.
    const Appearance solo = build_appearance(0, 0, 0, 0, "scania.s_2016", "", "", {});
    check(!solo.has_trailer, "a truck without a trailer stays without one");
    check(solo.trailer_body == TrailerBody::Unknown, "an unknown trailer stays unknown");

    printf("  [ok] the complete appearance\n");
}

// ---------------------------------------------------------------------------
// 6) The configuration variants come out of the definition paths
// ---------------------------------------------------------------------------

static void test_configuration_paths() {
    // The cabin variant of the remote truck.
    Appearance cabin;
    classify_configuration_path("/def/vehicle/truck/a/cabin/topline/scania.s_2016.sii", cabin);
    check(cabin.cabin_type == 2, "a topline cabin is recognised from the path");

    Appearance highline;
    classify_configuration_path("/def/vehicle/truck/a/cabin/highline/scania.s_2016.sii", highline);
    check(highline.cabin_type == 1, "a highline cabin is recognised from the path");

    // The chassis - the number of axles follows the name in the path.
    Appearance chassis;
    classify_configuration_path("/def/vehicle/truck/a/chassis/8x4/scania.s_2016.sii", chassis);
    check(chassis.chassis_type == 3, "an 8x4 chassis is recognised from the path");
    assert(driven_axles(chassis.chassis_type) == 2);
    assert(tag_axles(chassis.chassis_type) == 2);

    // The rim.
    Appearance wheel;
    classify_configuration_path("/def/vehicle/truck/a/wheels/alloy_front/xxx.sii", wheel);
    check(wheel.wheel_type == 1, "an alloy rim is recognised from the path");

    // The paint.
    Appearance paint;
    classify_configuration_path("/def/vehicle/truck/a/customization/paint/metallic/xxx.sii", paint);
    check(paint.paint_type == 2, "a metallic paint is recognised from the path");

    Appearance stripe;
    classify_configuration_path("/def/vehicle/truck/a/customization/paint/stripe/xxx.sii", stripe);
    check(stripe.paint_type == 1, "a two tone paint is recognised from the path");

    printf("  [ok] the configuration variants from the paths\n");
}

// ---------------------------------------------------------------------------
// 7) A DLC accessory of a player who does not own the DLC
// ---------------------------------------------------------------------------

static void test_dlc_accessory_without_the_dlc() {
    // The Scania mod pack: a bull bar, a roof light bar and a chrome grille.
    std::vector<std::string> parts = {
        "/def/vehicle/truck/a/accessories/bull_bar/scania.s_2016.sii",
        "/def/vehicle/truck/a/accessories/led_light_bar/scania.s_2016.sii",
        "/def/vehicle/truck/a/accessories/chrome_grille/scania.s_2016.sii",
        "/def/vehicle/truck/a/cabin/topline/scania.s_2016.sii",
        "/def/vehicle/truck/a/chassis/6x4/scania.s_2016.sii",
        "/def/vehicle/truck/a/wheels/alloy_front/scania.s_2016.sii",
        // the Krone curtain sider
        "/def/vehicle/trailer/curtain_sider/krone/krone.profiliner.sii",
    };

    // The receiving player does NOT own the DLC - the configuration is
    // nevertheless complete, because it travels with the definition paths.
    const Appearance app = build_appearance(0, 0, 0, 0, "scania.s_2016", "", "", parts);

    check(app.bull_bar, "the bull bar of the mod pack is visible");
    check(app.roof_light_bar, "the roof light bar of the mod pack is visible");
    check(app.chrome_grille, "the chrome grille of the mod pack is visible");
    check(app.cabin_type == 2, "the topline cabin is visible");
    check(app.chassis_type == 2, "the 6x4 chassis is visible");
    check(app.wheel_type == 1, "the alloy rim is visible");
    check(app.trailer_body == TrailerBody::CurtainSider,
          "the Krone curtain sider is visible as a curtain sider");
    check(app.has_trailer, "the trailer is announced");

    printf("  [ok] the DLC accessories without the DLC\n");
}

// ---------------------------------------------------------------------------
// 8) The DLC ownership of a part
// ---------------------------------------------------------------------------

static void test_dlc_family() {    // The definition path of a DLC part names its family - and the family is
    // the name of the archive in the game root.
    check(dlc_family_of("/def/vehicle/trailer/curtain_sider/krone/krone.profiliner.sii") == "krone",
          "a Krone part belongs to the Krone DLC");
    check(dlc_family_of("/def/vehicle/trailer/curtain_sider/schwarzmuller/ebi.sii") == "schwarzmuller",
          "a Schwarzmuller part belongs to its DLC");
    check(dlc_family_of("/def/vehicle/truck/a/wheels/alloy_front/scania.s_2016.sii").empty(),
          "a base game part belongs to no DLC");
    check(dlc_family_of("").empty(), "an empty path belongs to no DLC");

    // The accessory bit of a path.
    check(accessory_bit("/def/vehicle/truck/a/accessories/bull_bar/scania.s_2016.sii") == kAccBullBar,
          "the bull bar has its own bit");
    check(accessory_bit("/def/vehicle/truck/a/accessories/led_light_bar/x.sii") == kAccRoofLightBar,
          "the light bar has its own bit");
    check(accessory_bit("/def/vehicle/truck/a/brand/scania.s_2016.sii") == 0,
          "a part that is not an accessory has no bit");

    // A part whose DLC is missing locally is drawn LIKE the original one, so
    // the remote truck looks complete for everybody. The neutral colour is
    // the optional "honest" mode.
    Appearance app;
    app.bull_bar = true;
    const Color normal{0.34f, 0.35f, 0.38f};
    check(accessory_color(app, kAccBullBar, normal).r == normal.r,
          "an owned accessory keeps its colour");

    app.stand_in_mask = kAccBullBar;
    check(accessory_color(app, kAccBullBar, normal).r == normal.r,
          "a missing accessory looks like the original one by default");
    check(accessory_color(app, kAccBullBar, normal, StandInStyle::Neutral).r != normal.r,
          "the neutral mode marks the missing accessory");
    check(accessory_color(app, kAccSunVisor, normal, StandInStyle::Neutral).r == normal.r,
          "an owned accessory stays untouched in the neutral mode");

    printf("  [ok] the DLC ownership\n");
}

// ---------------------------------------------------------------------------
// 9) The DLC trailer models
// ---------------------------------------------------------------------------

static void test_dlc_trailer_models() {
    // The Krone DLC - every model of it has to be recognised.
    check(classify_trailer_model("krone.profiliner") == TrailerBody::CurtainSider,
          "the Krone profiliner is a curtain sider");
    check(classify_trailer_model("krone.ebi") == TrailerBody::CurtainSider,
          "the Krone EBI is a curtain sider");
    check(classify_trailer_model("krone.trailainer") == TrailerBody::CurtainSider,
          "the Krone trailainer is a curtain sider");
    check(classify_trailer_model("krone.coolliner") == TrailerBody::Box,
          "the Krone coolliner is a box");
    check(classify_trailer_model("krone.pto") == TrailerBody::Tipper,
          "the Krone PTO is a tipper");
    check(classify_trailer_model("kramera.pto") == TrailerBody::Tipper,
          "the Kramera PTO is a tipper");

    // The other trailer DLCs.
    check(classify_trailer_model("schwarzmuller.ebi") == TrailerBody::CurtainSider,
          "the Schwarzmuller EBI is a curtain sider");
    check(classify_trailer_model("kassbohrer.ebi") == TrailerBody::CurtainSider,
          "the Kassbohrer EBI is a curtain sider");
    check(classify_trailer_model("kogel.ebi") == TrailerBody::CurtainSider,
          "the Koegel EBI is a curtain sider");
    check(classify_trailer_model("schmitz.ebi") == TrailerBody::CurtainSider,
          "the Schmitz EBI is a curtain sider");
    check(classify_trailer_model("hs_schoch.ebi") == TrailerBody::CurtainSider,
          "the HS-Schoch EBI is a curtain sider");
    check(classify_trailer_model("wielton.euros") == TrailerBody::CurtainSider,
          "the Wielton Euros is a curtain sider");
    check(classify_trailer_model("synagro.tank") == TrailerBody::Tank,
          "the Synagro tank is a tanker");
    check(classify_trailer_model("trebm.flat") == TrailerBody::Flatbed,
          "the Trebm flat is a flatbed");
    check(classify_trailer_model("euler.dumper") == TrailerBody::Tipper,
          "the Euler dumper is a tipper");
    check(classify_trailer_model("zorse.low") == TrailerBody::Lowboy,
          "the Zorse low is a lowboy");

    // An unknown EBI (a brand we do not know) is still a curtain sider.
    check(classify_trailer_model("somebrand.ebi") == TrailerBody::CurtainSider,
          "an unknown EBI is a curtain sider");
    check(classify_trailer_model("something.unknown") == TrailerBody::Unknown,
          "an unknown model stays unknown");

    // The model id wins over the body type.
    check(classify_trailer_body("krone.pto", "curtain_sider", "") == TrailerBody::Tipper,
          "the model id decides the family");

    // The archive of every known family.
    check(dlc_archive_of("/def/vehicle/trailer/curtain_sider/krone/krone.profiliner.sii") ==
              "dlc_krone.scs",
          "the Krone part belongs to the Krone archive");
    check(dlc_archive_of("/def/vehicle/trailer/curtain_sider/nore/nore.semi.sii") ==
              "dlc_trailers.scs",
          "a Nore part belongs to the trailers archive");
    check(dlc_archive_of("/def/vehicle/truck/a/brand/scania.s_2016.sii").empty(),
          "a base game part belongs to no archive");

    printf("  [ok] the DLC trailer models\n");
}

// ---------------------------------------------------------------------------
// 10) The definition path carries the structure - every DLC works
// ---------------------------------------------------------------------------

static void test_definition_paths() {
    // The trailer: the family is the segment behind "/def/vehicle/trailer/".
    const DefinitionPathInfo trailer =
        parse_definition_path("/def/vehicle/trailer/curtain_sider/krone/krone.profiliner.sii");
    check(trailer.valid, "a trailer path is parsed");
    check(trailer.kind == "trailer", "the kind is trailer");
    check(trailer.family == "curtain_sider", "the body family comes from the path");
    check(trailer.brand == "krone", "the brand comes from the path");
    check(trailer.model == "krone.profiliner", "the model comes from the path");

    // A trailer DLC that is NOT in any table - it still works.
    const DefinitionPathInfo tirsan =
        parse_definition_path("/def/vehicle/trailer/flatbed/tirsan/tirsan.tr_plate.sii");
    check(tirsan.family == "flatbed", "an unknown DLC still names its family");
    check(tirsan.brand == "tirsan", "an unknown DLC still names its brand");

    // The truck: the chassis is the segment behind "/def/vehicle/truck/".
    const DefinitionPathInfo truck =
        parse_definition_path("/def/vehicle/truck/6x4/scania/scania.s_2016.sii");
    check(truck.kind == "truck", "the kind is truck");
    check(truck.family == "6x4", "the chassis comes from the path");

    // The accessories.
    const DefinitionPathInfo bull_bar =
        parse_definition_path("/def/vehicle/truck/a/accessories/bull_bar/scania/scania.s_2016.sii");
    check(bull_bar.accessory == "bull_bar", "the accessory comes from the path");

    // The paint jobs.
    const DefinitionPathInfo paint =
        parse_definition_path("/def/vehicle/truck/a/customization/paint/modern_lines/scania/xxx.sii");
    check(paint.paint_job == "modern_lines", "the paint job comes from the path");

    // A path that belongs to nothing.
    check(!parse_definition_path("/def/vehicle/fuel/xxx.sii").valid,
          "a path outside the vehicles is not parsed");
    check(!parse_definition_path("").valid, "an empty path is not parsed");

    // The families that come out of the path segment.
    check(trailer_family_from_word("curtain_sider") == TrailerBody::CurtainSider,
          "curtain_sider is a curtain sider");
    check(trailer_family_from_word("dump") == TrailerBody::Tipper, "dump is a tipper");
    check(trailer_family_from_word("flatbed") == TrailerBody::Flatbed, "flatbed is a flatbed");
    check(trailer_family_from_word("tank") == TrailerBody::Tank, "tank is a tanker");
    check(trailer_family_from_word("container") == TrailerBody::Container,
          "container is a container carrier");
    check(trailer_family_from_word("car_carrier") == TrailerBody::CarCarrier,
          "car_carrier is a car carrier");
    check(trailer_family_from_word("bus") == TrailerBody::Bus, "bus is a bus");
    check(trailer_family_from_word("something") == TrailerBody::Unknown,
          "an unknown family stays unknown");

    printf("  [ok] the definition paths\n");
}

// ---------------------------------------------------------------------------
// 11) The paint job packs
// ---------------------------------------------------------------------------

static void test_paint_jobs() {
    check(classify_paint_job("super_stripes") == PaintStyle::TwoTone,
          "the stripes pack is a two tone paint");
    check(classify_paint_job("metallics") == PaintStyle::Metallic,
          "the metallics pack is a metallic paint");
    check(classify_paint_job("streetart") == PaintStyle::Graphic,
          "the street art pack is a graphic paint");
    check(classify_paint_job("dragon") == PaintStyle::Graphic,
          "the dragon pack is a graphic paint");
    check(classify_paint_job("christmas") == PaintStyle::Graphic,
          "the christmas pack is a graphic paint");
    check(classify_paint_job("vikings") == PaintStyle::Graphic,
          "the vikings pack is a graphic paint");
    check(classify_paint_job("plain") == PaintStyle::Solid,
          "an ordinary paint is solid");

    // The paint job of a vehicle comes out of its definition path.
    std::vector<std::string> parts = {
        "/def/vehicle/truck/a/customization/paint/modern_lines/scania/scania.s_2016.sii",
    };
    const Appearance app = build_appearance(0, 0, 0, 0, "scania.s_2016", "", "", parts);
    check(app.paint_job == "modern_lines", "the paint job is read from the path");
    check(app.paint_style == PaintStyle::TwoTone, "the paint style is read from the path");

    // A trailer of a DLC that is not in the table still gets its family.
    std::vector<std::string> tirsan_parts = {
        "/def/vehicle/trailer/flatbed/tirsan/tirsan.tr_plate.sii",
    };
    const Appearance tirsan = build_appearance(0, 0, 0, 0, "", "", "", tirsan_parts);
    check(tirsan.trailer_body == TrailerBody::Flatbed,
          "a trailer DLC that is not in the table still gets its family");
    check(tirsan.trailer_brand == "tirsan", "the trailer brand comes from the path");

    printf("  [ok] the paint job packs\n");
}

// ---------------------------------------------------------------------------
// 12) The coaches
// ---------------------------------------------------------------------------

static void test_buses() {
    // The coach brands do not make trucks, so they are safe.
    check(classify_vehicle_kind("setra.s_400") == VehicleKind::Bus,
          "a Setra is a coach");
    check(classify_vehicle_kind("neoplan.joule") == VehicleKind::Bus,
          "a Neoplan is a coach");
    check(classify_vehicle_kind("vdl.bus") == VehicleKind::Bus,
          "a VDL is a coach");
    check(classify_vehicle_kind("solaris.urbino") == VehicleKind::Bus,
          "a Solaris is a coach");
    check(classify_vehicle_kind("irisbus.citadis") == VehicleKind::Bus,
          "an Irisbus is a coach");

    // The brands that also make trucks need a model word.
    check(classify_vehicle_kind("man.tgx") == VehicleKind::Truck,
          "a MAN TGX is a truck");
    check(classify_vehicle_kind("man.lions_city") == VehicleKind::Bus,
          "the MAN Lion's City is a coach");
    check(classify_vehicle_kind("mercedes.actros") == VehicleKind::Truck,
          "a Mercedes Actros is a truck");
    check(classify_vehicle_kind("mercedes.tourismo") == VehicleKind::Bus,
          "the Mercedes Tourismo is a coach");
    check(classify_vehicle_kind("iveco.sway") == VehicleKind::Truck,
          "an Iveco S-Way is a truck");
    check(classify_vehicle_kind("scania.s_2016") == VehicleKind::Truck,
          "a Scania is a truck");

    // The definition path says it directly.
    check(classify_vehicle_kind("/def/vehicle/bus/setra/s_400") == VehicleKind::Bus,
          "a bus definition path is a coach");

    // A bus has no trailer.
    const Appearance app = build_appearance(0, 0, 0, 0, "setra.s_400", "", "", {});
    check(app.vehicle_kind == VehicleKind::Bus, "the appearance knows it is a coach");
    check(!app.has_trailer, "a coach carries no trailer");

    printf("  [ok] the coaches\n");
}

// ---------------------------------------------------------------------------
// 13) The details of the DLC trailer models
// ---------------------------------------------------------------------------

static void test_trailer_looks() {
    // The Krone Profiliner: the ribbed aluminium side and the rounded roof.
    const uint32_t profiliner = classify_trailer_look("krone.profiliner");
    check((profiliner & kLookAluminiumSide) != 0,
          "the Krone profiliner has the ribbed aluminium side");
    check((profiliner & kLookRoundedRoof) != 0,
          "the Krone profiliner has the rounded roof");

    // The EBI platform: the big rear doors.
    check((classify_trailer_look("schwarzmuller.ebi") & kLookTwinDoors) != 0,
          "the EBI platform has the twin rear doors");

    // The tanker and the tipper sit high, the curtain master low.
    check((classify_trailer_look("synagro.tank") & kLookHighBogie) != 0,
          "a tanker has a high bogie");
    check((classify_trailer_look("krone.pto") & kLookHighBogie) != 0,
          "a tipper has a high bogie");
    check((classify_trailer_look("schmitz.curtain_master") & kLookLowBogie) != 0,
          "a curtain master has a low bogie");

    // The box has the corner posts.
    check((classify_trailer_look("krone.coolliner") & kLookBoxCornerPost) != 0,
          "a box has the corner posts");

    // The details reach the appearance.
    const Appearance app = build_appearance(0, 0, 0, 0, "", "krone.profiliner", "", {});
    check((app.trailer_look & kLookAluminiumSide) != 0,
          "the appearance carries the model details");

    printf("  [ok] the details of the DLC trailer models\n");
}

// ---------------------------------------------------------------------------
// 14) The stand-in substitution (the ATS approach)
// ---------------------------------------------------------------------------

static void test_standin_substitution() {
    // A part of a DLC the local player does not own is replaced by the
    // stand-in of the mod. Every kind has its own file, so the engine always
    // finds the block type it expects in the file it loads.
    check(standin_path_of("/def/vehicle/trailer/krone/dryliner/chassis.sii") ==
              "/def/vehicle/trailer/trump_standin_krone_chassis.sii",
          "a Krone chassis is replaced by the Krone chassis stand-in");
    check(standin_path_of("/def/vehicle/trailer/krone/dryliner/accessory/body.sii") ==
              "/def/vehicle/trailer/trump_standin_krone_body.sii",
          "a Krone body is replaced by the Krone body stand-in");
    check(standin_path_of("/def/vehicle/trailer/krone/dryliner/company_paint_job/default.sii") ==
              "/def/vehicle/trailer/trump_standin_krone_paint.sii",
          "a Krone paint job is replaced by the Krone paint stand-in");
    check(standin_path_of("/def/vehicle/t_wheel/krone_385_65_r22_5.sii") ==
              "/def/vehicle/trailer/trump_standin_krone_wheel.sii",
          "a Krone wheel is replaced by the Krone wheel stand-in");

    // A part of the base game is never replaced.
    check(standin_path_of("/def/vehicle/truck/6x4/scania/scania.s_2016.sii").empty(),
          "a base game part is not replaced");

    // A kind without a stand-in is left alone - the crash guard then decides.
    check(standin_path_of("/def/vehicle/trailer/krone/dryliner/accessory/trlr_cables.sii").empty(),
          "a part without a stand-in is not replaced");

    // The stand-in of the trailer and the stand-in of the truck are different.
    check(standin_path_of("/def/vehicle/trailer/krone/dryliner/chassis.sii") !=
              standin_path_of("/def/vehicle/trailer/schwarzmuller/ebi/chassis.sii"),
          "two families have their own stand-in");

    // The physical definition of a DLC trailer is named by a block name.
    check(standin_definition_name_of("trailer_def.krone.dryliner.single_3.dryvan") ==
              "trailer_def.trump_standin.krone",
          "the physical definition of a DLC trailer is replaced");
    check(standin_definition_name_of("trailer_def.scs.box.bdouble_2_2.curtain").empty(),
          "the physical definition of the base game is not replaced");
    check(standin_definition_name_of("").empty(),
          "an empty name has no stand-in");

    // The stand-in paths are recognised.
    check(is_standin_path("/def/vehicle/trailer/trump_standin_krone_chassis.sii"),
          "a stand-in path is recognised");
    check(!is_standin_path("/def/vehicle/trailer/krone/dryliner/chassis.sii"),
          "a normal path is not a stand-in");

    printf("  [ok] the stand-in substitution\n");
}

int main() {
    printf("vehicle_appearance tests\n");
    test_trailer_families();
    test_accessories();
    test_chassis();
    test_cabin();
    test_build_appearance();
    test_configuration_paths();
    test_dlc_accessory_without_the_dlc();
    test_dlc_family();
    test_dlc_trailer_models();
    test_definition_paths();
    test_paint_jobs();
    test_buses();
    test_trailer_looks();
    test_standin_substitution();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}

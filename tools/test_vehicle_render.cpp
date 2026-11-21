// Standalone test for the 3D vehicle renderer (client/include/vehicle_render_math.hpp).
//
// The renderer builds the geometry of a remote vehicle from primitives. This
// test builds every body kind (truck, bus, car, van) and checks that the model
// is not empty and that the wheels are placed - a broken body would show up
// here as a vehicle without any face.
//
//   g++ -std=c++17 -I client/include -o test.exe tools/test_vehicle_render.cpp

#include <cstdio>
#include <string>
#include <vector>

#include "vehicle_render_math.hpp"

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

static VehicleVisual make_visual(VehicleKind kind) {
    VehicleVisual vis;
    vis.pose.x = 100.0;
    vis.pose.y = 0.0;
    vis.pose.z = -200.0;
    vis.pose.yaw_deg = 45.0f;
    vis.paint_r = 0.2f;
    vis.paint_g = 0.4f;
    vis.paint_b = 0.8f;
    vis.appearance.vehicle_kind = kind;
    return vis;
}

static void test_body(VehicleKind kind, const char* label) {
    VehicleVisual vis = make_visual(kind);
    RenderModel model;
    build_vehicle_model(vis, DetailLevel::Near, model);

    char message[128];
    snprintf(message, sizeof(message), "the %s body has faces", label);
    check(!model.faces.empty(), message);

    snprintf(message, sizeof(message), "the %s body has more than four faces", label);
    check(model.faces.size() > 4, message);

    // The wheels have to be there - a vehicle without wheels would float.
    snprintf(message, sizeof(message), "the %s body has wheels", label);
    bool wheel = false;
    for (const Face& f : model.faces) {
        if (f.kind == FaceKind::Wheel) { wheel = true; break; }
    }
    check(wheel, message);

    printf("  [ok] %-6s : %zu faces, %zu lines\n", label, model.faces.size(), model.lines.size());
}

static void test_trailer() {
    VehicleVisual vis = make_visual(VehicleKind::Truck);
    vis.has_trailer = true;
    vis.appearance.has_trailer = true;
    RenderModel model;
    build_vehicle_model(vis, DetailLevel::Near, model);
    check(!model.faces.empty(), "the truck with a trailer has faces");
    printf("  [ok] trailer: %zu faces\n", model.faces.size());
}

static void test_detail_levels() {
    for (int level = 0; level <= 2; ++level) {
        VehicleVisual vis = make_visual(VehicleKind::Truck);
        RenderModel model;
        build_vehicle_model(vis, static_cast<DetailLevel>(level), model);
        check(!model.faces.empty(), "every detail level produces a model");
    }
    printf("  [ok] the detail levels\n");
}

int main() {
    printf("vehicle_render_math tests\n");
    test_body(VehicleKind::Truck, "truck");
    test_body(VehicleKind::Bus, "bus");
    test_body(VehicleKind::Car, "car");
    test_body(VehicleKind::Van, "van");
    test_trailer();
    test_detail_levels();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}

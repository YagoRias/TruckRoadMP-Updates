// Standalone tests for the world map projection model (client/include/map_projection.hpp).
//
// The file is intentionally free of any game / Windows / ImGui dependency so
// it can be compiled and run standalone:
//
//   g++ -std=c++17 -I client/include -o test.exe tools/test_map_projection.cpp
//
// Run it after changing map_projection.hpp (the same maths is used by the
// client when it draws the remote drivers on the game's full screen map).

#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

#include "map_projection.hpp"

using namespace TruckRoad;
using namespace TruckRoad::mapproj;

static const double kEps = 1e-9;

static bool nearly(double a, double b, double eps = kEps) {
    return std::fabs(a - b) <= eps;
}

// ---------------------------------------------------------------------------
// 1) North-up mapping
// ---------------------------------------------------------------------------

static void test_north_up_mapping() {
    MapCalibration cal;                      // defaults: scale 1.0, no offset
    const MapProjection proj = build_projection(1000.0, 2000.0,   // map centre
                                                3000.0,             // visible world radius
                                                1920.0,             // screen width
                                                cal);
    assert(proj.valid);

    const double cx = 960.0;
    const double cy = 540.0;

    // Due north of the centre: the world uses -Z for north, so the point is
    // drawn ABOVE the centre (smaller screen Y).
    double px = 0.0, py = 0.0;
    project_to_pixel(proj, 1000.0, 2000.0 - 500.0, cx, cy, px, py);
    assert(nearly(px, cx));
    assert(py < cy);

    // Due east of the centre: +X is east, so the point is drawn to the RIGHT.
    project_to_pixel(proj, 1000.0 + 500.0, 2000.0, cx, cy, px, py);
    assert(px > cx);
    assert(nearly(py, cy));

    // Due south (+Z) is drawn below the centre.
    project_to_pixel(proj, 1000.0, 2000.0 + 500.0, cx, cy, px, py);
    assert(py > cy);
    assert(nearly(px, cx));

    // Due west (-X) is drawn to the left.
    project_to_pixel(proj, 1000.0 - 500.0, 2000.0, cx, cy, px, py);
    assert(px < cx);
    assert(nearly(py, cy));

    // The centre itself is the screen centre.
    project_to_pixel(proj, 1000.0, 2000.0, cx, cy, px, py);
    assert(nearly(px, cx));
    assert(nearly(py, cy));

    // A 45 degree north-east point is up AND to the right.
    project_to_pixel(proj, 1000.0 + 100.0, 2000.0 - 100.0, cx, cy, px, py);
    assert(px > cx);
    assert(py < cy);

    printf("  [ok] north-up mapping (north=up, east=right)\n");
}

// ---------------------------------------------------------------------------
// 2) Scale
// ---------------------------------------------------------------------------

static void test_scale() {
    MapCalibration cal;
    const double view_radius_m = 2000.0;
    const double screen_w = 1600.0;
    const MapProjection proj = build_projection(0.0, 0.0, view_radius_m, screen_w, cal);
    assert(proj.valid);

    // The visible map radius covers `view_radius_m` world metres over
    // kScreenRadiusFraction of the screen half width.
    const double expected_ppm = (screen_w * 0.5 * kScreenRadiusFraction) / view_radius_m;
    assert(nearly(pixels_per_meter(proj), expected_ppm));
    assert(nearly(proj.meters_per_pixel, 1.0 / expected_ppm));

    // Two points N metres apart are N / meters_per_pixel pixels apart
    // (equivalently N * pixels_per_meter pixels).
    const double N = 500.0;
    double ax = 0.0, ay = 0.0, bx = 0.0, by = 0.0;
    project_to_pixel(proj, 0.0, 0.0, 800.0, 450.0, ax, ay);
    project_to_pixel(proj, N, 0.0, 800.0, 450.0, bx, by);
    assert(nearly(std::fabs(bx - ax), N * pixels_per_meter(proj)));
    assert(nearly(std::fabs(bx - ax), N / proj.meters_per_pixel));

    // The same holds on the Z axis (north / south).
    project_to_pixel(proj, 0.0, 0.0, 800.0, 450.0, ax, ay);
    project_to_pixel(proj, 0.0, -N, 800.0, 450.0, bx, by);
    assert(nearly(std::fabs(by - ay), N * pixels_per_meter(proj)));

    // A diagonal distance is scaled the same way.
    project_to_pixel(proj, 0.0, 0.0, 800.0, 450.0, ax, ay);
    project_to_pixel(proj, N, -N, 800.0, 450.0, bx, by);
    const double diagonal_px = std::sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
    assert(nearly(diagonal_px, N * std::sqrt(2.0) * pixels_per_meter(proj)));

    printf("  [ok] scale (N metres -> N * pixels_per_meter pixels)\n");
}

// ---------------------------------------------------------------------------
// 3) Calibration: offset and scale multiplier
// ---------------------------------------------------------------------------

static void test_calibration_offset() {
    MapCalibration cal;
    cal.offset_x_m = 120.0f;   // +120 m east
    cal.offset_z_m = -80.0f;   // -80 m => 80 m north

    const MapProjection proj = build_projection(0.0, 0.0, 2000.0, 1600.0, cal);
    assert(proj.valid);

    // The offset is a world space shift of the overlay: the projected pixel
    // moves by exactly offset * pixels_per_meter.
    const double ppm = pixels_per_meter(proj);

    double ax = 0.0, ay = 0.0, bx = 0.0, by = 0.0;
    project_to_pixel(proj, 0.0, 0.0, 800.0, 450.0, ax, ay);
    project_to_pixel(proj, 0.0, 0.0, 800.0, 450.0, bx, by);
    assert(nearly(ax, bx) && nearly(ay, by));   // same input, same output

    // Reference projection without the offset.
    MapCalibration plain;
    const MapProjection proj_plain = build_projection(0.0, 0.0, 2000.0, 1600.0, plain);

    double px = 0.0, py = 0.0, qx = 0.0, qy = 0.0;
    project_to_pixel(proj, 500.0, -300.0, 800.0, 450.0, px, py);
    project_to_pixel(proj_plain, 500.0, -300.0, 800.0, 450.0, qx, qy);

    assert(nearly(px - qx, 120.0 * ppm));       // 120 m east -> to the right
    assert(nearly(py - qy, -80.0 * ppm));       // 80 m north -> upwards

    // The offset is applied in world space, so it is independent of the zoom.
    MapCalibration zoomed = cal;
    zoomed.zoom_scale = 2.0f;
    const MapProjection proj_zoomed = build_projection(0.0, 0.0, 2000.0, 1600.0, zoomed);
    double zx = 0.0, zy = 0.0;
    project_to_pixel(proj_zoomed, 500.0, -300.0, 800.0, 450.0, zx, zy);
    assert(nearly((zx - 800.0) - (500.0 * pixels_per_meter(proj_zoomed)), 120.0 * pixels_per_meter(proj_zoomed)));

    printf("  [ok] calibration offset shifts the pixel exactly\n");
}

static void test_calibration_scale_multiplier() {
    const double view_radius_m = 2000.0;
    const double screen_w = 1600.0;

    MapCalibration cal;
    cal.scale_multiplier = 1.0f;
    const MapProjection base = build_projection(0.0, 0.0, view_radius_m, screen_w, cal);

    for (float factor : { 0.25f, 0.5f, 1.5f, 2.0f, 4.0f }) {
        MapCalibration scaled;
        scaled.scale_multiplier = factor;
        const MapProjection proj = build_projection(0.0, 0.0, view_radius_m, screen_w, scaled);
        assert(proj.valid);

        // The pixel distance from the centre is scaled by exactly the factor.
        double ax = 0.0, ay = 0.0, bx = 0.0, by = 0.0;
        project_to_pixel(base, 750.0, -250.0, 800.0, 450.0, ax, ay);
        project_to_pixel(proj, 750.0, -250.0, 800.0, 450.0, bx, by);

        const double base_dist = std::sqrt((ax - 800.0) * (ax - 800.0) + (ay - 450.0) * (ay - 450.0));
        const double scaled_dist = std::sqrt((bx - 800.0) * (bx - 800.0) + (by - 450.0) * (by - 450.0));
        assert(nearly(scaled_dist, base_dist * factor, 1e-6));

        // The centre itself does not move.
        project_to_pixel(proj, 0.0, 0.0, 800.0, 450.0, bx, by);
        assert(nearly(bx, 800.0) && nearly(by, 450.0));
    }

    // Out of range values are clamped into the documented limits.
    MapCalibration wild;
    wild.scale_multiplier = 99.0f;
    wild.offset_x_m = 99999.0f;
    wild.zoom_scale = 0.0f;
    const MapCalibration clamped = clamp_calibration(wild);
    assert(nearly(clamped.scale_multiplier, kMaxScaleMultiplier));
    assert(nearly(clamped.offset_x_m, kMaxOffsetM));
    assert(nearly(clamped.zoom_scale, kMinZoomScale));

    printf("  [ok] calibration scale multiplier scales the distance exactly\n");
}

// ---------------------------------------------------------------------------
// 4) Road alignment helper
// ---------------------------------------------------------------------------

static void test_nearest_road_and_alignment() {
    // Three known road segments (the road network of the game).
    std::vector<Segment2D> segs;
    {
        Segment2D s; s.x1 = 0.0;  s.z1 = 0.0;  s.x2 = 1000.0; s.z2 = 0.0;   segs.push_back(s);
        s.x1 = 0.0;  s.z1 = 0.0;  s.x2 = 0.0;    s.z2 = 1000.0; segs.push_back(s);
        s.x1 = 500.0; s.z1 = 500.0; s.x2 = 1500.0; s.z2 = 500.0; segs.push_back(s);
    }

    // A point that lies exactly ON the first segment.
    const NearestRoad nr = nearest_road(segs.data(), segs.size(), 400.0, 0.0);
    assert(nr.found);
    assert(nearly(nr.distance_m, 0.0));
    assert(nearly(nr.x, 400.0));
    assert(nearly(nr.z, 0.0));
    assert(nearly(nr.dir_x, 1.0));
    assert(nearly(nr.dir_z, 0.0));

    // The second segment is picked for a point that lies on it.
    const NearestRoad nr2 = nearest_road(segs.data(), segs.size(), 0.0, 750.0);
    assert(nr2.found);
    assert(nearly(nr2.distance_m, 0.0));
    assert(nearly(nr2.x, 0.0));
    assert(nearly(nr2.z, 750.0));
    // A point between two roads snaps to the closer one.
    const NearestRoad nr3 = nearest_road(segs.data(), segs.size(), 100.0, 40.0);
    assert(nr3.found);
    assert(nearly(nr3.distance_m, 40.0));      // distance to the X axis
    assert(nearly(nr3.x, 100.0));
    assert(nearly(nr3.z, 0.0));

    // The alignment offset is the vector that moves the point onto the road.
    const RoadAlignment align = alignment_to_road(segs.data(), segs.size(), 100.0, 40.0, 50.0);
    assert(align.valid);
    assert(nearly(align.offset_x, 0.0));
    assert(nearly(align.offset_z, -40.0));
    assert(nearly(align.distance_m, 40.0));

    // A point that is too far away from every road is not aligned (the truck is
    // not on the road - e.g. in a garage - or the data set does not cover it).
    const RoadAlignment far = alignment_to_road(segs.data(), segs.size(), 100.0, 300.0, 25.0);
    assert(!far.valid);

    // The same computation on an already resolved nearest road (this is the
    // path the client uses: the road network resolves the road, the pure
    // helper turns it into the correction vector).
    const RoadAlignment from_nearest =
        alignment_from_nearest(nr3, 100.0, 40.0, 50.0);
    assert(from_nearest.valid);
    assert(nearly(from_nearest.offset_x, align.offset_x));
    assert(nearly(from_nearest.offset_z, align.offset_z));
    assert(nearly(from_nearest.distance_m, align.distance_m));

    // The median combines several measurements robustly.
    std::vector<double> values = { 12.0, -4.0, 8.0, 100.0, 10.0 };
    assert(nearly(median_of(values), 10.0));
    std::vector<double> even = { 1.0, 2.0, 3.0, 4.0 };
    assert(nearly(median_of(even), 2.5));

    printf("  [ok] nearest road / alignment helper\n");
}

// ---------------------------------------------------------------------------
// 5) The visible world radius is derived from the road network extent
// ---------------------------------------------------------------------------

static void test_view_radius_from_extent() {
    // The real road network of ETS2 covers roughly 128 x 142 km, so the extent
    // radius is ~96 km and the default zoom shows ~3 % of it (~2.9 km).
    const double extent_radius = 95900.0;
    const double radius = view_radius_from_extent(extent_radius, 1.0f);
    assert(radius > 2000.0 && radius < 4000.0);

    // The zoom scale moves the radius linearly.
    assert(nearly(view_radius_from_extent(extent_radius, 2.0f), radius * 2.0));
    assert(nearly(view_radius_from_extent(extent_radius, 0.5f), radius * 0.5));

    // A broken extent does not produce a broken projection.
    assert(nearly(view_radius_from_extent(0.0, 1.0f), 0.0));

    printf("  [ok] visible world radius derived from the network extent\n");
}

int main() {
    printf("map_projection tests\n");
    test_north_up_mapping();
    test_scale();
    test_calibration_offset();
    test_calibration_scale_multiplier();
    test_nearest_road_and_alignment();
    test_view_radius_from_extent();
    printf("ALL TESTS PASSED\n");
    return 0;
}

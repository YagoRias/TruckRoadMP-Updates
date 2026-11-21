// Standalone verification of the 3D remote vehicle rendering maths.
//
//   * the world -> screen projection must be the SAME pinhole projection the
//     nametag uses (client/src/gui.cpp), otherwise the vehicles would not
//     land where the nametags are,
//   * a point behind the camera must be rejected (no division by zero, no
//     "vehicle in front of the player" artefacts),
//   * the wheel angle must follow the remote driver's `wheel_rotation`,
//   * the trailer must articulate around the SHARED pivot (the truck's rear
//     axle) and its yaw must differ from the truck's yaw by exactly the
//     reported articulation,
//   * the lamp state (FLAG_* and LSTATE_*) must really produce the matching
//     lamp geometry.
//
// The test only includes client/include/vehicle_render_math.hpp, which has no
// ImGui / Windows dependency.
//
// Build (MinGW g++):
//   g++ -std=c++17 -I client/include -o tools/test_vehicle_render_math.exe
//       tools/test_vehicle_render_math.cpp
//
// Build (MSVC):
//   cl /std:c++17 /EHsc /Iclient\include tools\test_vehicle_render_math.cpp

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>

#include "../client/include/vehicle_render_math.hpp"

using namespace TruckRoad;
using namespace TruckRoad::vrm;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const std::string& what) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cout << "  [FAIL] " << what << std::endl;
    } else {
        std::cout << "  [ OK ] " << what << std::endl;
    }
}

bool nearly(double a, double b, double eps = 1e-4) {
    return std::fabs(a - b) <= eps;
}

/// A camera that looks to the north (heading 0) from the origin.
Camera make_camera() {
    Camera cam;
    cam.pos_x = 0.0;
    cam.pos_y = 0.0;
    cam.pos_z = 0.0;
    cam.heading_deg = 0.0f;
    cam.fov_scale = 1632.0f;    // 1920 * 0.85
    cam.center_x = 960.0f;
    cam.center_y = 540.0f;
    prepare_camera(cam);
    return cam;
}

bool model_has_lamp(const RenderModel& model, LampRole role) {
    for (const auto& f : model.faces) {
        if (f.kind == FaceKind::Lamp && f.lamp == role) return true;
    }
    return false;
}

int count_lamps(const RenderModel& model, LampRole role) {
    int n = 0;
    for (const auto& f : model.faces) {
        if (f.kind == FaceKind::Lamp && f.lamp == role) ++n;
    }
    return n;
}

// ---------------------------------------------------------------------------
//  1. The world -> screen projection
// ---------------------------------------------------------------------------

void test_projection() {
    std::cout << "[1] world -> screen projection" << std::endl;
    const Camera cam = make_camera();

    // A vehicle 10 m directly in front of the camera (heading 0 => north = -Z)
    // lands exactly on the screen centre.
    const Projected front = project_point(cam, 0.0, 0.0, -10.0);
    check(front.valid, "the point in front of the camera is valid");
    check(nearly(front.x, cam.center_x), "10 m in front -> screen centre X");
    check(nearly(front.y, cam.center_y), "10 m in front -> screen centre Y");
    check(nearly(front.depth, 10.0), "the depth is the distance in front (10 m)");

    // 10 m to the right (and 10 m in front) projects to the RIGHT of the centre.
    const Projected right = project_point(cam, 10.0, 0.0, -10.0);
    check(right.valid, "the point to the right is valid");
    check(right.x > cam.center_x, "10 m to the right -> RIGHT of the centre");
    check(nearly(right.x, cam.center_x + cam.fov_scale), "the horizontal offset is right/fwd * fov_scale");

    // A point above the camera projects UP (the screen Y grows downwards).
    const Projected up = project_point(cam, 0.0, 5.0, -10.0);
    check(up.valid, "the point above is valid");
    check(up.y < cam.center_y, "a point above -> UP (smaller screen Y)");
    check(nearly(up.y, cam.center_y - (5.0f / 10.0f) * cam.fov_scale), "the vertical offset is up/fwd * fov_scale");

    // The left side is the mirror image of the right side.
    const Projected left = project_point(cam, -10.0, 0.0, -10.0);
    check(left.x < cam.center_x, "10 m to the left -> LEFT of the centre");
    check(nearly(cam.center_x - left.x, right.x - cam.center_x), "left and right are symmetric");

    // The camera rotates with the heading: at heading 90 the east (+X) is in
    // front of the camera.
    Camera turned = cam;
    turned.heading_deg = 90.0f;
    prepare_camera(turned);
    const Projected east = project_point(turned, 10.0, 0.0, 0.0);
    check(east.valid && nearly(east.x, turned.center_x) && nearly(east.y, turned.center_y),
          "at heading 90 the point at +X is in front of the camera");
}

// ---------------------------------------------------------------------------
//  2. The points behind the camera are rejected
// ---------------------------------------------------------------------------

void test_behind_camera() {
    std::cout << "[2] the points behind the camera are rejected" << std::endl;
    const Camera cam = make_camera();

    const Projected behind = project_point(cam, 0.0, 0.0, 10.0);
    check(!behind.valid, "a point behind the camera is rejected");
    check(behind.depth < 0.0f, "the depth of a point behind the camera is negative");

    const Projected side = project_point(cam, 10.0, 0.0, 0.0);
    check(!side.valid, "a point with fwd == 0 is rejected (fwd <= 0)");

    const CameraSpace cs = to_camera_space(cam, 0.0, 0.0, 10.0);
    check(cs.fwd <= 0.0f && !cs.valid, "the camera space reports fwd <= 0 behind the camera");

    // The nametag anchor (2.6 m above the vehicle) is projected with the same
    // maths as the nametag in gui.cpp - it must stay above the vehicle body.
    const Projected body = project_point(cam, 0.0, 0.0, -10.0);
    const Projected tag = project_point(cam, 0.0, 0.0, -10.0, kNametagHeightOffset);
    check(tag.y < body.y, "the nametag anchor is drawn above the vehicle body");
}

// ---------------------------------------------------------------------------
//  3. The wheel rotation
// ---------------------------------------------------------------------------

void test_wheel_rotation() {
    std::cout << "[3] the wheel rotation" << std::endl;

    VehiclePose pose;
    pose.x = 0.0; pose.y = 0.0; pose.z = -30.0;
    pose.yaw_deg = 0.0f;

    WheelSpec wheel;
    wheel.lx = -1.02f; wheel.ly = 0.52f; wheel.lz = 1.90f;
    wheel.radius = 0.52f; wheel.half_width = 0.17f; wheel.steerable = true;

    const Vec3 hub = wheel_hub_world(pose, wheel);
    const Vec3 fwd = pose_forward(pose);

    // The rim angle 0 is the top of the wheel, pi/2 is its front.
    const Vec3 top    = wheel_rim_point(pose, wheel, 0.0f, 0.0f);
    const Vec3 front_ = wheel_rim_point(pose, wheel, 0.0f, kPi * 0.5f);
    check(dot(top - hub, pose_up(pose)) > 0.0f, "the rim angle 0 is the top of the wheel");
    check(dot(front_ - hub, fwd) > 0.0f, "the rim angle pi/2 is the front of the wheel");

    // +PI/2 of wheel rotation moves the spoke by exactly 90 degrees.
    const float spin = kPi * 0.5f;
    const Vec3 p0 = wheel_rim_point(pose, wheel, 0.0f, wheel_spin_angle(0.0f));
    const Vec3 p1 = wheel_rim_point(pose, wheel, 0.0f, wheel_spin_angle(spin));
    const Vec3 a = p0 - hub;
    const Vec3 b = p1 - hub;
    const float cos_angle = dot(a, b) / (length(a) * length(b));
    const float angle = std::acos(cos_angle > 1.0f ? 1.0f : (cos_angle < -1.0f ? -1.0f : cos_angle));
    check(nearly(angle, kPi * 0.5f, 1e-3), "+PI/2 of wheel rotation turns the spoke by exactly 90 degrees");

    // The projected spoke advances on the screen as well (the wheel is
    // visibly spinning and it matches the remote driver's wheel angle).
    const Camera cam = make_camera();
    const Projected s0 = project_point(cam, p0.x, p0.y, p0.z);
    const Projected s1 = project_point(cam, p1.x, p1.y, p1.z);
    check(s0.valid && s1.valid, "the wheel points are projected");
    const float screen_move = std::sqrt((s1.x - s0.x) * (s1.x - s0.x) + (s1.y - s0.y) * (s1.y - s0.y));
    check(screen_move > 1.0f, "the projected spoke moves when the wheel rotates");

    // The projected angle between two spokes (90 degrees apart in the wheel
    // plane) stays 90 degrees on the screen (a small deviation is allowed
    // because of the perspective).
    const Vec3 q0 = wheel_rim_point(pose, wheel, 0.0f, 0.0f);
    const Vec3 q1 = wheel_rim_point(pose, wheel, 0.0f, kPi * 0.5f);
    const Projected ps0 = project_point(cam, q0.x, q0.y, q0.z);
    const Projected ps1 = project_point(cam, q1.x, q1.y, q1.z);
    const float dx = ps1.x - ps0.x;
    const float dy = ps1.y - ps0.y;
    const float screen_angle = std::atan2(dy, dx) * kRadToDeg;
    check(std::fabs(std::fabs(screen_angle) - 90.0f) < 4.0f,
          "two spokes that are 90 degrees apart stay ~90 degrees apart on the screen");

    // The steering angle turns the front wheel.
    const float steer = wheel_steer_angle(1.0f);
    const Vec3 steered = wheel_rim_point(pose, wheel, steer, kPi * 0.5f);
    check(dot(steered - hub, pose_right(pose)) > 0.0f,
          "a positive steering angle turns the front wheel to the right");
}

// ---------------------------------------------------------------------------
//  4. The trailer articulation
// ---------------------------------------------------------------------------

void test_trailer() {
    std::cout << "[4] the trailer articulation" << std::endl;

    VehiclePose truck;
    truck.x = 1200.0; truck.y = 42.0; truck.z = -3400.0;
    truck.yaw_deg = 37.0f;

    const float articulation = 23.5f;
    const TrailerTransform t = compute_trailer_transform(truck, articulation, 0.0, 0.0, 0.0, false);

    // The hitch pivot is the truck's rear axle - the truck and the trailer
    // share that single point.
    const Vec3 rear = truck_rear_axle_world(truck);
    check(t.valid, "the trailer transform is valid");
    check(nearly(t.pivot.x, rear.x, 1e-3) && nearly(t.pivot.y, rear.y, 1e-3) && nearly(t.pivot.z, rear.z, 1e-3),
          "the trailer hitch pivot is the truck's rear axle");

    // The trailer yaw differs from the truck's yaw by exactly the articulation.
    check(nearly(t.yaw_deg, wrap_360(truck.yaw_deg + articulation), 1e-3),
          "the trailer yaw = truck yaw + trailer_yaw");

    const float between = std::acos(std::max(-1.0f, std::min(1.0f,
        dot(pose_forward(truck), pose_forward(trailer_pose(t)))))) * kRadToDeg;
    check(nearly(between, articulation, 1e-2),
          "the trailer is articulated by exactly the reported angle");

    // The trailer body extends BACKWARDS from the shared pivot.
    const Vec3 trailer_back = pose_to_world(trailer_pose(t), 0.0f, 0.0f, -t.length_m);
    check(dot(trailer_back - t.pivot, pose_forward(trailer_pose(t))) < 0.0f,
          "the trailer body extends backwards from the hitch");

    // A different articulation moves the trailer, not the truck.
    const TrailerTransform t2 = compute_trailer_transform(truck, -15.0f, 0.0, 0.0, 0.0, false);
    check(nearly(t2.yaw_deg, wrap_360(truck.yaw_deg - 15.0f), 1e-3), "a negative articulation is applied too");
    check(nearly(t2.pivot.x, rear.x, 1e-3) && nearly(t2.pivot.z, rear.z, 1e-3),
          "the pivot does not move with the articulation");

    // The remote's reported trailer position is used as a length hint only.
    const double wire_x = truck.x - std::sin(truck.yaw_deg * kDegToRad) * 5.0;
    const double wire_z = truck.z + std::cos(truck.yaw_deg * kDegToRad) * 5.0;
    const TrailerTransform t3 = compute_trailer_transform(truck, 0.0f, wire_x, truck.y, wire_z, true);
    check(t3.length_m >= kMinTrailerLength && t3.length_m <= kMaxTrailerLength,
          "the reported trailer position stays inside the length limits");
    check(nearly(t3.pivot.x, rear.x, 1e-3), "the reported trailer position does not move the pivot");
}

// ---------------------------------------------------------------------------
//  5. The lamp state mapping
// ---------------------------------------------------------------------------

void test_lights() {
    std::cout << "[5] the lamp state mapping" << std::endl;

    const LampSet none = decode_lamps(0, 0);
    check(!none.brake && !none.reverse && !none.blinker_left && !none.blinker_right &&
          !none.headlight_low && !none.headlight_high && !none.beacon && !none.parking &&
          !none.hazard && !none.engine_on, "no bits -> no lamp is lit");

    check(decode_lamps(FLAG_LIGHTS_BRAKE, 0).brake, "FLAG_LIGHTS_BRAKE -> the brake lamp");
    check(decode_lamps(0, LSTATE_BRAKE_LIGHT).brake, "LSTATE_BRAKE_LIGHT -> the brake lamp");
    check(decode_lamps(FLAG_LIGHTS_REVERSE, 0).reverse, "FLAG_LIGHTS_REVERSE -> the reverse lamp");
    check(decode_lamps(0, LSTATE_REVERSE).reverse, "LSTATE_REVERSE -> the reverse lamp");
    check(decode_lamps(FLAG_BLINKER_LEFT, 0).blinker_left, "FLAG_BLINKER_LEFT -> the left blinker");
    check(decode_lamps(0, LSTATE_BLINKER_LEFT_TRL).blinker_left, "LSTATE_BLINKER_LEFT_TRL -> the left blinker");
    check(decode_lamps(FLAG_BLINKER_RIGHT, 0).blinker_right, "FLAG_BLINKER_RIGHT -> the right blinker");
    check(decode_lamps(0, LSTATE_BLINKER_RIGHT_TRL).blinker_right, "LSTATE_BLINKER_RIGHT_TRL -> the right blinker");
    check(decode_lamps(FLAG_LIGHTS_BEAM_LOW, 0).headlight_low, "FLAG_LIGHTS_BEAM_LOW -> the low beam");
    check(decode_lamps(0, LSTATE_HEADLIGHT_LOW).headlight_low, "LSTATE_HEADLIGHT_LOW -> the low beam");
    check(decode_lamps(FLAG_LIGHTS_BEAM_HIGH, 0).headlight_high, "FLAG_LIGHTS_BEAM_HIGH -> the high beam");
    check(decode_lamps(0, LSTATE_HEADLIGHT_HIGH).headlight_high, "LSTATE_HEADLIGHT_HIGH -> the high beam");
    check(decode_lamps(FLAG_LIGHTS_PARKING, 0).parking, "FLAG_LIGHTS_PARKING -> the parking lamp");
    check(decode_lamps(0, LSTATE_PARKING).parking, "LSTATE_PARKING -> the parking lamp");
    check(decode_lamps(FLAG_LIGHTS_HAZARD, 0).hazard, "FLAG_LIGHTS_HAZARD -> the hazard");
    check(decode_lamps(0, LSTATE_HAZARD).hazard, "LSTATE_HAZARD -> the hazard");
    check(decode_lamps(FLAG_LIGHTS_BEACON, 0).beacon, "FLAG_LIGHTS_BEACON -> the beacon");
    check(decode_lamps(0, LSTATE_BEACON_ON).beacon, "LSTATE_BEACON_ON -> the beacon");
    check(decode_lamps(FLAG_WIPERS, 0).wipers, "FLAG_WIPERS -> the wipers");
    check(decode_lamps(FLAG_HORN, 0).horn, "FLAG_HORN -> the horn");
    check(decode_lamps(0, LSTATE_ENGINE_ON).engine_on, "LSTATE_ENGINE_ON -> the engine");

    // The decoded state must really produce the matching geometry.
    VehicleVisual vis;
    vis.pose.x = 0.0; vis.pose.z = -40.0;
    vis.has_trailer = true;

    RenderModel model;
    build_vehicle_model(vis, DetailLevel::Near, model);
    check(!model_has_lamp(model, LampRole::Brake), "no brake lamp without the brake flag");
    check(!model_has_lamp(model, LampRole::BlinkerLeft), "no left blinker without the flag");

    vis.lamps = decode_lamps(FLAG_LIGHTS_BRAKE, 0);
    build_vehicle_model(vis, DetailLevel::Near, model);
    check(model_has_lamp(model, LampRole::Brake), "the brake flag -> a visible brake lamp");
    check(count_lamps(model, LampRole::Brake) >= 2, "the brake lamps are drawn on the truck and the trailer");

    vis.lamps = decode_lamps(FLAG_BLINKER_LEFT, 0);
    build_vehicle_model(vis, DetailLevel::Near, model);
    check(model_has_lamp(model, LampRole::BlinkerLeft), "the left blinker flag -> a visible left blinker");
    check(!model_has_lamp(model, LampRole::BlinkerRight), "the left blinker flag does not light the right blinker");

    vis.lamps = decode_lamps(0, LSTATE_BEACON_ON);
    build_vehicle_model(vis, DetailLevel::Near, model);
    check(model_has_lamp(model, LampRole::Beacon), "LSTATE_BEACON_ON -> a visible beacon");

    vis.lamps = decode_lamps(FLAG_LIGHTS_BEAM_LOW, 0);
    build_vehicle_model(vis, DetailLevel::Near, model);
    check(model_has_lamp(model, LampRole::HeadlightLow), "the low beam -> a visible head light");
}

// ---------------------------------------------------------------------------
//  6. The model, the LOD and the painter's algorithm
// ---------------------------------------------------------------------------

void test_model() {
    std::cout << "[6] the model, the LOD and the draw order" << std::endl;

    VehicleVisual vis;
    vis.pose.x = 0.0; vis.pose.z = -30.0;
    vis.has_trailer = true;
    vis.wheel_spin_rad = 0.7f;
    vis.normalized_steer = 0.5f;

    RenderModel near_model;
    build_vehicle_model(vis, DetailLevel::Near, near_model);
    check(!near_model.faces.empty(), "the model has faces");
    check(!near_model.lines.empty(), "the near model has the wheel spokes");

    RenderModel far_model;
    build_vehicle_model(vis, DetailLevel::Far, far_model);
    check(far_model.faces.size() < near_model.faces.size(), "the far model has less geometry");
    check(far_model.lines.empty(), "the far model has no spokes");

    // The painter's algorithm: the far faces come first.
    const Camera cam = make_camera();
    RenderModel model = near_model;
    sort_faces_by_depth(model, cam);
    float previous = 1e30f;
    bool ordered = true;
    for (const auto& f : model.faces) {
        float sum = 0.0f;
        for (int v = 0; v < f.count; ++v) {
            sum += to_camera_space(cam, f.v[v].x, f.v[v].y, f.v[v].z).fwd;
        }
        const float depth = sum / static_cast<float>(f.count);
        if (depth > previous + 1e-3f) ordered = false;
        previous = depth;
    }
    check(ordered, "the faces are sorted from the far one to the near one");

    // Every vertex of the model must be projectable for a vehicle in front of
    // the camera.
    bool all_projected = true;
    for (const auto& f : model.faces) {
        for (int v = 0; v < f.count; ++v) {
            if (!project_point(cam, f.v[v].x, f.v[v].y, f.v[v].z).valid) all_projected = false;
        }
    }
    check(all_projected, "every vertex of a vehicle in front of the camera is projected");
}

} // namespace

// ---------------------------------------------------------------------------
// The trailer families get their own model
// ---------------------------------------------------------------------------

static size_t model_faces(RenderModel& model) {
    return model.faces.size();
}

static void test_trailer_families_have_own_shape() {
    VehicleVisual vis;
    vis.pose.x = 0; vis.pose.y = 0; vis.pose.z = 0;
    vis.has_trailer = true;

    // Every family has to produce its own silhouette - that is what makes a
    // Krone look like a Krone on a client without the Krone DLC.
    size_t previous = 0;
    const TrailerBody families[] = {
        TrailerBody::CurtainSider, TrailerBody::Box, TrailerBody::Tipper,
        TrailerBody::Flatbed, TrailerBody::Tank, TrailerBody::Container,
        TrailerBody::CarCarrier, TrailerBody::Lowboy, TrailerBody::Bus,
    };

    RenderModel model;
    size_t smallest = 100000;
    size_t largest = 0;
    for (TrailerBody family : families) {
        vis.appearance.trailer_body = family;
        vis.appearance.has_trailer = true;
        build_vehicle_model(vis, DetailLevel::Near, model);
        const size_t faces = model_faces(model);
        assert(faces > 0);
        smallest = (std::min)(smallest, faces);
        largest = (std::max)(largest, faces);
        previous = faces;
        (void)previous;
    }

    // The families must NOT all collapse into the same number of polygons.
    assert(largest > smallest);

    // A curtain sider has more detail than a plain box (the curtains, the roof
    // rail and the rear doors).
    vis.appearance.trailer_body = TrailerBody::CurtainSider;
    build_vehicle_model(vis, DetailLevel::Near, model);
    const size_t curtain_faces = model_faces(model);
    vis.appearance.trailer_body = TrailerBody::Unknown;
    build_vehicle_model(vis, DetailLevel::Near, model);
    const size_t plain_faces = model_faces(model);
    assert(curtain_faces > plain_faces);

    // A bus has a window band (a glass face).
    vis.appearance.trailer_body = TrailerBody::Bus;
    build_vehicle_model(vis, DetailLevel::Near, model);
    bool has_glass = false;
    for (const auto& f : model.faces) {
        if (f.kind == FaceKind::Glass) has_glass = true;
    }
    assert(has_glass && "the bus has no window band");

    printf("  -> the trailer families have their own model [OK]\n");
}

// ---------------------------------------------------------------------------
// A coach is a complete vehicle
// ---------------------------------------------------------------------------

static void test_bus_model() {
    VehicleVisual vis;
    vis.pose.x = 0; vis.pose.y = 0; vis.pose.z = 0;
    vis.appearance.vehicle_kind = VehicleKind::Bus;

    RenderModel bus;
    build_vehicle_model(vis, DetailLevel::Near, bus);
    assert(!bus.faces.empty());

    // A coach has no tractor unit and no trailer: the model is a single body.
    bool has_glass = false;
    for (const auto& f : bus.faces) {
        if (f.kind == FaceKind::Glass) has_glass = true;
    }
    assert(has_glass && "the coach has no window band");

    // A truck and a coach must not look the same.
    VehicleVisual truck = vis;
    truck.appearance.vehicle_kind = VehicleKind::Truck;
    RenderModel truck_model;
    build_vehicle_model(truck, DetailLevel::Near, truck_model);
    assert(truck_model.faces.size() != bus.faces.size() &&
           "the coach and the truck have the same silhouette");

    // A coach carries no trailer.
    vis.has_trailer = false;
    RenderModel without_trailer;
    build_vehicle_model(vis, DetailLevel::Near, without_trailer);
    assert(without_trailer.faces.size() == bus.faces.size());

    printf("  -> the coach has its own model [OK]\n");
}

// ---------------------------------------------------------------------------
// 7. Coordinate precision regression at +-150,000 m (sub-millimetre accuracy)
// ---------------------------------------------------------------------------

static void test_high_coordinate_precision_at_150km() {
    std::cout << "[7] coordinate precision at +-150,000 m (< 0.5 mm)" << std::endl;

    // Test both exact (150000, -150000) and worst-case near 512 m tile boundary
    const double test_origins[][2] = {
        { 150000.0, -150000.0 },
        { 150271.997, -150271.993 },
    };

    for (const auto& orig : test_origins) {
        const double ox = orig[0];
        const double oz = orig[1];
        const double oy = 42.375;

        // Fractional-millimetre relative offset 25 m in front of camera
        const double rel_x = 1.2345;
        const double rel_y = 0.1234;
        const double rel_z = -25.6789;

        Camera ref_cam = make_camera();
        Camera far_cam = make_camera();
        far_cam.pos_x = ox;
        far_cam.pos_y = oy;
        far_cam.pos_z = oz;
        prepare_camera(far_cam);

        VehicleVisual ref_vis;
        ref_vis.pose.x = rel_x;
        ref_vis.pose.y = rel_y;
        ref_vis.pose.z = rel_z;
        ref_vis.pose.yaw_deg = 27.5f;
        ref_vis.pose.pitch_deg = 1.5f;
        ref_vis.pose.roll_deg = -0.8f;
        ref_vis.wheel_spin_rad = 1.23f;
        ref_vis.normalized_steer = 0.25f;
        ref_vis.has_trailer = true;
        ref_vis.trailer_articulation_deg = -14.0f;
        ref_vis.lamps = decode_lamps(FLAG_LIGHTS_BEAM_LOW | FLAG_LIGHTS_BRAKE, LSTATE_BEACON_ON);

        VehicleVisual far_vis = ref_vis;
        far_vis.pose.x = ox + rel_x;
        far_vis.pose.y = oy + rel_y;
        far_vis.pose.z = oz + rel_z;

        RenderModel ref_model, far_model;
        build_vehicle_model(ref_vis, DetailLevel::Near, ref_model);
        build_vehicle_model(far_vis, DetailLevel::Near, far_model);

        check(far_model.origin_x != 0.0 && far_model.origin_z != 0.0,
              "tile origin rebase is active at +-150 km");
        check(far_model.faces.size() == ref_model.faces.size() && !far_model.faces.empty(),
              "same face count at +-150 km as at origin");
        check(far_model.lines.size() == ref_model.lines.size() && !far_model.lines.empty(),
              "same spoke line count at +-150 km as at origin");

        double max_world_err_m = 0.0;
        double max_pixel_err = 0.0;
        bool all_valid = true;

        for (size_t i = 0; i < ref_model.faces.size(); ++i) {
            const Face& rf = ref_model.faces[i];
            const Face& ff = far_model.faces[i];
            for (int v = 0; v < rf.count; ++v) {
                const CameraSpace rcs = to_camera_space(ref_cam, ref_model, rf.v[v]);
                const CameraSpace fcs = to_camera_space(far_cam, far_model, ff.v[v]);
                const double ex = static_cast<double>(fcs.right) - static_cast<double>(rcs.right);
                const double ey = static_cast<double>(fcs.up)    - static_cast<double>(rcs.up);
                const double ez = static_cast<double>(fcs.fwd)   - static_cast<double>(rcs.fwd);
                const double err = std::sqrt(ex * ex + ey * ey + ez * ez);
                if (err > max_world_err_m) max_world_err_m = err;

                const Projected rp = project_point(ref_cam, ref_model, rf.v[v]);
                const Projected fp = project_point(far_cam, far_model, ff.v[v]);
                if (!rp.valid || !fp.valid) all_valid = false;
                const double px_err = std::hypot(fp.x - rp.x, fp.y - rp.y);
                if (px_err > max_pixel_err) max_pixel_err = px_err;
            }
        }

        for (size_t i = 0; i < ref_model.lines.size(); ++i) {
            const Vec3 rpts[2] = { ref_model.lines[i].a, ref_model.lines[i].b };
            const Vec3 fpts[2] = { far_model.lines[i].a, far_model.lines[i].b };
            for (int k = 0; k < 2; ++k) {
                const CameraSpace rcs = to_camera_space(ref_cam, ref_model, rpts[k]);
                const CameraSpace fcs = to_camera_space(far_cam, far_model, fpts[k]);
                const double err = std::sqrt(
                    std::pow(static_cast<double>(fcs.right - rcs.right), 2) +
                    std::pow(static_cast<double>(fcs.up - rcs.up), 2) +
                    std::pow(static_cast<double>(fcs.fwd - rcs.fwd), 2));
                if (err > max_world_err_m) max_world_err_m = err;
            }
        }

        printf("    origin=(%.3f, %.3f) max_3d_err=%.6f m (%.4f mm), max_px_err=%.5f px\n",
               ox, oz, max_world_err_m, max_world_err_m * 1000.0, max_pixel_err);
        check(all_valid, "all truck+trailer vertices project validly at +-150 km");
        check(max_world_err_m < 0.0005, "3D camera-space accuracy < 0.5 mm at +-150 km");
        check(max_pixel_err < 0.05, "screen-space projection accuracy < 0.05 px at +-150 km");

        // Painter's algorithm depth sort must also preserve strict far-to-near order at +-150 km
        sort_faces_by_depth(far_model, far_cam);
        float prev_d = 1e30f;
        bool sorted_ok = true;
        for (const auto& f : far_model.faces) {
            float sum = 0.0f;
            for (int v = 0; v < f.count; ++v) {
                sum += to_camera_space(far_cam, far_model, f.v[v]).fwd;
            }
            const float d = sum / static_cast<float>(f.count);
            if (d > prev_d + 1e-3f) sorted_ok = false;
            prev_d = d;
        }
        check(sorted_ok, "depth sort maintains far-to-near ordering at +-150 km");
    }
}

int main() {
    std::cout << "=== TruckRoad 3D vehicle render maths ===" << std::endl;

    test_projection();
    test_behind_camera();
    test_wheel_rotation();
    test_trailer();
    test_lights();
    test_model();
    test_trailer_families_have_own_shape();
    test_bus_model();
    test_high_coordinate_precision_at_150km();

    std::cout << "--------------------------------------" << std::endl;
    std::cout << g_checks << " checks, " << g_failures << " failures" << std::endl;
    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED" << std::endl;
        return 0;
    }
    std::cout << "TESTS FAILED" << std::endl;
    return 1;
}

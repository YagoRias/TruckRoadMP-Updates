#pragma once

/// Client side interpolation, bounded dead reckoning, and Ghost/NCZ safety
/// policy for remote vehicles.
///
/// Design standard (60 Hz engine-native & ImGui remote vehicles):
///  * 80 ms interpolation delay (`kInterpolationDelayMs`, within the 67–100 ms
///    sweet spot) removes server-rate stepping completely.
///  * Cubic Hermite Spline position interpolation with overshoot-clamped
///    Catmull-Rom tangents gives smooth C^1 highway curves while remaining exact
///    at midpoint when only 2 samples are present.
///  * Unit Quaternion SLERP (`quat_slerp` with shortest-hemisphere dot flip)
///    eliminates Euler gimbal lock and heading wrap jitter.
///  * Bounded Dead Reckoning (0..250 ms) with linear velocity deceleration
///    smoothly bridges short UDP micro-jitter; beyond 250 ms (`kMaxDeadReckoningMs`)
///    extrapolation freezes cleanly and raises `desync_ghost = true` so lagging
///    trucks become non-colliding ghosts instead of rubber-banding into players.
///  * 10-second Spawn Ghost Mode stays active until bounding boxes fully
///    separate (`!aabb_overlap_2d`), plus NCZ protection.
///
/// Header-only and platform-independent so unit tests run standalone.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace TruckRoad {
namespace interp {

/// Number of received states kept per remote player (ring buffer).
constexpr size_t kHistorySize = 12;

/// Remote players are rendered this many milliseconds in the past (67–100 ms
/// standard) so two neighbouring states are available for Hermite + SLERP.
constexpr int kInterpolationDelayMs = 80;

/// Maximum forward dead-reckoning horizon during packet jitter (ms).
/// Beyond this window the remote vehicle freezes smoothly and turns ghost.
constexpr int kMaxDeadReckoningMs = 250;

/// A state that is older than this is pruned as timed-out.
constexpr int kMaxStateAgeMs = 2000;

/// Initial spawn ghost duration (seconds). Never exits ghost while overlapping.
constexpr int kSpawnGhostDurationSec = 10;

/// AOI despawn hysteresis distance (metres, just outside server's 500 m AOI).
constexpr double kNativeAoiDespawnMeters = 520.0;

struct Quat4 {
    float w = 1.0f;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

/// One received (or interpolated) state of a remote vehicle.
struct Sample {
    double pos_x = 0.0;
    double pos_y = 0.0;
    double pos_z = 0.0;
    float  heading = 0.0f;
    float  pitch = 0.0f;
    float  roll = 0.0f;
    float  speed_kph = 0.0f;
    float  steer_angle = 0.0f;
    uint32_t flags = 0;
    /// LOCAL receive timestamp (steady clock) of this state.
    std::chrono::steady_clock::time_point stamp{};
};

/// Output of full 60 Hz kinematic evaluation (Hermite + SLERP + Bounded DR).
struct KinematicPose {
    Sample sample{};
    Quat4  orientation{};
    int    dead_reckon_ms = 0;   ///< >0 when extrapolating past newest sample
    bool   desync_ghost = false; ///< true when staleness > kMaxDeadReckoningMs
};

inline double lerp(double a, double b, float t) {
    return a + (b - a) * static_cast<double>(t);
}

/// Interpolates an angle in degrees along the SHORTEST arc.
/// 350 deg -> 10 deg passes through 0 deg (and not backwards through 180 deg).
inline float lerp_heading(float a, float b, float t) {
    float diff = b - a;
    while (diff > 180.0f) diff -= 360.0f;
    while (diff < -180.0f) diff += 360.0f;
    float result = a + diff * static_cast<float>(t);
    result = std::fmod(result, 360.0f);
    if (result < 0.0f) result += 360.0f;
    return result;
}

inline Quat4 normalize_quat(Quat4 q) {
    const float len2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (!(len2 > 1e-12f) || !std::isfinite(len2)) return Quat4{1.0f, 0.0f, 0.0f, 0.0f};
    const float inv = 1.0f / std::sqrt(len2);
    return Quat4{q.w * inv, q.x * inv, q.y * inv, q.z * inv};
}

/// Right-handed Prism3D orientation quaternion from TruckRoadMP compass heading
/// (0=North -Z, 90=East +X, CW deg), pitch (+nose up, CCW around +X, deg), and
/// roll (+CCW around +Z, matching Prism3D `quat_to_euler` `0x1413CF580`, deg).
/// Formula: `q = Qy(-heading) * Qx(+pitch) * Qz(+roll)` in `{w, x, y, z}` order.
inline Quat4 euler_deg_to_quat(float heading_deg, float pitch_deg, float roll_deg) {
    if (!std::isfinite(heading_deg)) heading_deg = 0.0f;
    if (!std::isfinite(pitch_deg))   pitch_deg = 0.0f;
    if (!std::isfinite(roll_deg))    roll_deg = 0.0f;
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float hy = -heading_deg * kDegToRad * 0.5f;
    const float hp =  pitch_deg   * kDegToRad * 0.5f;
    const float hr =  roll_deg    * kDegToRad * 0.5f;

    const float cy = std::cos(hy), sy = std::sin(hy);
    const float cp = std::cos(hp), sp = std::sin(hp);
    const float cr = std::cos(hr), sr = std::sin(hr);

    Quat4 q;
    q.w = cy * cp * cr + sy * sp * sr;
    q.x = cy * sp * cr + sy * cp * sr;
    q.y = sy * cp * cr - cy * sp * sr;
    q.z = cy * cp * sr - sy * sp * cr;
    return normalize_quat(q);
}

/// Shortest-arc SLERP between two unit quaternions.
inline Quat4 slerp_quat(Quat4 a, Quat4 b, float t) {
    a = normalize_quat(a);
    b = normalize_quat(b);
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    float dot = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (dot < 0.0f) {
        dot = -dot;
        b.w = -b.w; b.x = -b.x; b.y = -b.y; b.z = -b.z;
    }
    if (dot > 0.9995f) {
        return normalize_quat(Quat4{
            a.w + (b.w - a.w) * t,
            a.x + (b.x - a.x) * t,
            a.y + (b.y - a.y) * t,
            a.z + (b.z - a.z) * t
        });
    }
    const float theta0 = std::acos(dot);
    const float sin0 = std::sin(theta0);
    const float theta = theta0 * t;
    const float s0 = std::cos(theta) - dot * std::sin(theta) / sin0;
    const float s1 = std::sin(theta) / sin0;
    return normalize_quat(Quat4{
        s0 * a.w + s1 * b.w,
        s0 * a.x + s1 * b.x,
        s0 * a.y + s1 * b.y,
        s0 * a.z + s1 * b.z
    });
}

/// Evaluates 1D Cubic Hermite spline `p(t)` on `[0, 1]` given endpoints `(p0, p1)`
/// and segment-scaled tangents `(m0, m1)`.
inline double cubic_hermite(double p0, double m0, double p1, double m1, double t) {
    const double t2 = t * t;
    const double t3 = t2 * t;
    const double h00 =  2.0 * t3 - 3.0 * t2 + 1.0;
    const double h10 =        t3 - 2.0 * t2 + t;
    const double h01 = -2.0 * t3 + 3.0 * t2;
    const double h11 =        t3 -       t2;
    return h00 * p0 + h10 * m0 + h01 * p1 + h11 * m1;
}

/// Blends two states linearly (retained for backward compatibility).
inline Sample blend(const Sample& a, const Sample& b, float t) {
    Sample out;
    out.pos_x = lerp(a.pos_x, b.pos_x, t);
    out.pos_y = lerp(a.pos_y, b.pos_y, t);
    out.pos_z = lerp(a.pos_z, b.pos_z, t);
    out.heading = lerp_heading(a.heading, b.heading, t);
    out.pitch = lerp(a.pitch, b.pitch, t);
    out.roll = lerp(a.roll, b.roll, t);
    out.speed_kph = lerp(a.speed_kph, b.speed_kph, t);
    out.steer_angle = lerp(a.steer_angle, b.steer_angle, t);
    out.flags = (t < 0.5f) ? a.flags : b.flags;
    out.stamp = a.stamp + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(b.stamp - a.stamp) * static_cast<double>(t));
    return out;
}

/// Ring buffer with the last `kHistorySize` received states of one player.
class History {
public:
    void clear() { m_samples.clear(); }
    size_t size() const { return m_samples.size(); }
    bool empty() const { return m_samples.empty(); }

    /// Appends a new state. States that are not newer than the newest known
    /// one (duplicate / out of order packet) are dropped.
    void push(const Sample& s) {
        if (!m_samples.empty() && s.stamp <= m_samples.back().stamp) {
            return;
        }
        m_samples.push_back(s);
        while (m_samples.size() > kHistorySize) {
            m_samples.erase(m_samples.begin());
        }
    }

    const Sample& newest() const { return m_samples.back(); }
    const Sample& oldest() const { return m_samples.front(); }

    /// Evaluates the interpolated state at `render_time` using Cubic Hermite
    /// position spline and shortest-arc heading. Holds newest state when
    /// `render_time >= newest().stamp` (strict zero-extrapolation contract).
    bool sample_at(std::chrono::steady_clock::time_point render_time, Sample& out) const {
        KinematicPose kp;
        if (!sample_kinematic(render_time, kp, /*enable_bounded_dr=*/false)) {
            return false;
        }
        out = kp.sample;
        return true;
    }

    /// Full 60 Hz kinematic evaluation:
    ///  * Cubic Hermite Spline for position (Catmull-Rom tangents clamped to
    ///    prevent overshoot on sudden braking/teleports),
    ///  * Unit Quaternion SLERP for smooth 3D pitch/yaw/roll orientation,
    ///  * Optional 250 ms Bounded Dead Reckoning with smooth velocity decay
    ///    (`v(t) = v0 * (1 - t/T_max)` -> `d(t) = v0 * (t - 0.5*t^2/T_max)`),
    ///    freezing cleanly at `kMaxDeadReckoningMs` and setting `desync_ghost = true`.
    bool sample_kinematic(std::chrono::steady_clock::time_point render_time,
                          KinematicPose& out,
                          bool enable_bounded_dr = true) const {
        if (m_samples.empty()) return false;

        // Before oldest sample -> clamp to oldest (no backward extrapolation).
        if (render_time <= m_samples.front().stamp) {
            out.sample = m_samples.front();
            out.orientation = euler_deg_to_quat(out.sample.heading, out.sample.pitch, out.sample.roll);
            out.dead_reckon_ms = 0;
            out.desync_ghost = false;
            return true;
        }

        // Past newest sample -> Bounded Dead Reckoning (0..250 ms) or hold.
        if (render_time >= m_samples.back().stamp) {
            const Sample& last = m_samples.back();
            out.sample = last;
            out.orientation = euler_deg_to_quat(last.heading, last.pitch, last.roll);

            const double past_ms =
                std::chrono::duration<double, std::milli>(render_time - last.stamp).count();
            out.dead_reckon_ms = (past_ms > 0.0) ? static_cast<int>(past_ms) : 0;
            out.desync_ghost = (past_ms > static_cast<double>(kMaxDeadReckoningMs));

            if (enable_bounded_dr && past_ms > 0.0) {
                const double t_max_s = static_cast<double>(kMaxDeadReckoningMs) / 1000.0;
                const double dt_s = (std::min)(past_ms / 1000.0, t_max_s);
                // Smoothly decelerating integral of v(u) = v0 * (1 - u / t_max_s)
                const double dt_eff = dt_s - 0.5 * (dt_s * dt_s) / t_max_s;

                double vx = 0.0, vy = 0.0, vz = 0.0;
                if (m_samples.size() >= 2) {
                    const Sample& prev = m_samples[m_samples.size() - 2];
                    const double span = std::chrono::duration<double>(last.stamp - prev.stamp).count();
                    if (span > 1e-4 && span <= 0.5) {
                        vx = (last.pos_x - prev.pos_x) / span;
                        vy = (last.pos_y - prev.pos_y) / span;
                        vz = (last.pos_z - prev.pos_z) / span;
                    }
                }
                // Fallback to reported heading + speed if finite-diff unavailable
                if (vx == 0.0 && vz == 0.0 && std::fabs(last.speed_kph) > 0.5f) {
                    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
                    const double speed_mps = static_cast<double>(last.speed_kph) / 3.6;
                    const double rad = static_cast<double>(last.heading) * kDegToRad;
                    vx =  std::sin(rad) * speed_mps;
                    vz = -std::cos(rad) * speed_mps;
                }
                // Guard against teleport spikes (> 55 m/s ~ 200 km/h)
                const double horiz_speed = std::sqrt(vx * vx + vz * vz);
                if (horiz_speed <= 55.0) {
                    out.sample.pos_x += vx * dt_eff;
                    out.sample.pos_y += vy * dt_eff;
                    out.sample.pos_z += vz * dt_eff;
                    out.sample.speed_kph = static_cast<float>(
                        static_cast<double>(last.speed_kph) * (1.0 - dt_s / t_max_s));
                }
            }
            return true;
        }

        // Inside buffered interval -> Cubic Hermite (position) + SLERP (orientation).
        for (size_t i = 0; i + 1 < m_samples.size(); ++i) {
            const Sample& a = m_samples[i];
            const Sample& b = m_samples[i + 1];
            if (render_time < a.stamp || render_time > b.stamp) continue;

            const double span = std::chrono::duration<double>(b.stamp - a.stamp).count();
            double t = 0.0;
            if (span > 1e-6) {
                t = std::chrono::duration<double>(render_time - a.stamp).count() / span;
            }
            t = std::clamp(t, 0.0, 1.0);
            const float tf = static_cast<float>(t);

            // Compute chord displacement and Catmull-Rom / finite-difference tangents.
            const double dx = b.pos_x - a.pos_x;
            const double dy = b.pos_y - a.pos_y;
            const double dz = b.pos_z - a.pos_z;
            const double seg_dist = std::sqrt(dx * dx + dy * dy + dz * dz);

            auto clamp_tangent = [](double m, double chord) -> double {
                // Monotonicity / overshoot guard (prevents ringing on abrupt stops).
                const double lim = std::fabs(chord) * 2.0 + 0.25;
                if (m >  lim) return  lim;
                if (m < -lim) return -lim;
                return m;
            };

            double m0x = dx, m0y = dy, m0z = dz;
            double m1x = dx, m1y = dy, m1z = dz;

            // Only apply curved tangents for normal driving segments (not teleports > 40 m).
            if (seg_dist < 40.0 && span > 1e-4) {
                if (i > 0) {
                    const Sample& prev = m_samples[i - 1];
                    const double span_prev = std::chrono::duration<double>(b.stamp - prev.stamp).count();
                    if (span_prev > 1e-4 && span_prev < 1.0) {
                        m0x = clamp_tangent(((b.pos_x - prev.pos_x) / span_prev) * span, dx);
                        m0y = clamp_tangent(((b.pos_y - prev.pos_y) / span_prev) * span, dy);
                        m0z = clamp_tangent(((b.pos_z - prev.pos_z) / span_prev) * span, dz);
                    }
                }
                if (i + 2 < m_samples.size()) {
                    const Sample& next = m_samples[i + 2];
                    const double span_next = std::chrono::duration<double>(next.stamp - a.stamp).count();
                    if (span_next > 1e-4 && span_next < 1.0) {
                        m1x = clamp_tangent(((next.pos_x - a.pos_x) / span_next) * span, dx);
                        m1y = clamp_tangent(((next.pos_y - a.pos_y) / span_next) * span, dy);
                        m1z = clamp_tangent(((next.pos_z - a.pos_z) / span_next) * span, dz);
                    }
                }
            }

            Sample s;
            s.pos_x = cubic_hermite(a.pos_x, m0x, b.pos_x, m1x, t);
            s.pos_y = cubic_hermite(a.pos_y, m0y, b.pos_y, m1y, t);
            s.pos_z = cubic_hermite(a.pos_z, m0z, b.pos_z, m1z, t);
            s.heading = lerp_heading(a.heading, b.heading, tf);
            s.pitch = static_cast<float>(lerp(a.pitch, b.pitch, tf));
            s.roll = static_cast<float>(lerp(a.roll, b.roll, tf));
            s.speed_kph = static_cast<float>(lerp(a.speed_kph, b.speed_kph, tf));
            s.steer_angle = static_cast<float>(lerp(a.steer_angle, b.steer_angle, tf));
            s.flags = (tf < 0.5f) ? a.flags : b.flags;
            s.stamp = a.stamp + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                    std::chrono::duration<double>(b.stamp - a.stamp) * t);

            const Quat4 qa = euler_deg_to_quat(a.heading, a.pitch, a.roll);
            const Quat4 qb = euler_deg_to_quat(b.heading, b.pitch, b.roll);

            out.sample = s;
            out.orientation = slerp_quat(qa, qb, tf);
            out.dead_reckon_ms = 0;
            out.desync_ghost = false;
            return true;
        }

        out.sample = m_samples.back();
        out.orientation = euler_deg_to_quat(out.sample.heading, out.sample.pitch, out.sample.roll);
        out.dead_reckon_ms = 0;
        out.desync_ghost = false;
        return true;
    }

private:
    std::vector<Sample> m_samples;
};

// ─────────────────────────────────────────────────────────────────────────────
//  10-Second Spawn Ghost Mode + Separation Guard + NCZ + AOI Despawn Policy
// ─────────────────────────────────────────────────────────────────────────────

/// Oriented 2D ground-plane bounding box overlap check (Separating Axis Theorem
/// on XZ plane, with safety margin) so Ghost Mode NEVER turns solid while two
/// trucks/trailers intersect.
inline bool vehicles_overlap_xz(double ax, double az, float a_heading_deg,
                                double a_half_w, double a_half_l,
                                double bx, double bz, float b_heading_deg,
                                double b_half_w, double b_half_l,
                                double margin_m = 0.6) {
    const double dx = bx - ax;
    const double dz = bz - az;
    const double max_r = std::hypot(a_half_w + margin_m, a_half_l + margin_m) +
                         std::hypot(b_half_w + margin_m, b_half_l + margin_m);
    if (dx * dx + dz * dz > max_r * max_r) return false;

    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    const double ar = a_heading_deg * kDegToRad;
    const double br = b_heading_deg * kDegToRad;

    // Forward = (sin(h), -cos(h)), Right = (cos(h), sin(h))
    const double afx =  std::sin(ar), afz = -std::cos(ar);
    const double arx =  std::cos(ar), arz =  std::sin(ar);
    const double bfx =  std::sin(br), bfz = -std::cos(br);
    const double brx =  std::cos(br), brz =  std::sin(br);

    const double aw = a_half_w + margin_m;
    const double al = a_half_l + margin_m;
    const double bw = b_half_w + margin_m;
    const double bl = b_half_l + margin_m;

    auto separated_on = [&](double axis_x, double axis_z) -> bool {
        const double dist = std::fabs(dx * axis_x + dz * axis_z);
        const double proj_a = aw * std::fabs(arx * axis_x + arz * axis_z) +
                              al * std::fabs(afx * axis_x + afz * axis_z);
        const double proj_b = bw * std::fabs(brx * axis_x + brz * axis_z) +
                              bl * std::fabs(bfx * axis_x + bfz * axis_z);
        return dist > (proj_a + proj_b);
    };

    if (separated_on(arx, arz)) return false;
    if (separated_on(afx, afz)) return false;
    if (separated_on(brx, brz)) return false;
    if (separated_on(bfx, bfz)) return false;
    return true;
}

struct GhostStateDecision {
    bool is_ghost = true;
    bool held_by_overlap = false;
    bool held_by_timer = false;
    bool held_by_ncz = false;
    bool held_by_desync = false;
};

/// Evaluates whether a remote vehicle must stay in Ghost Mode (collision layer 0).
/// Once a vehicle enters Ghost Mode, it NEVER transitions to solid while
/// `overlapping_local` is true — even after the 10-second spawn timer expires.
inline GhostStateDecision evaluate_ghost_mode(
    std::chrono::steady_clock::time_point now,
    std::chrono::steady_clock::time_point spawn_time,
    bool currently_ghost,
    bool overlapping_local,
    bool in_ncz,
    bool desync_ghost) {
    GhostStateDecision d;
    const auto ghost_until = spawn_time + std::chrono::seconds(kSpawnGhostDurationSec);
    d.held_by_timer = (now < ghost_until);
    d.held_by_ncz = in_ncz;
    d.held_by_desync = desync_ghost;
    d.held_by_overlap = currently_ghost && overlapping_local;
    d.is_ghost = d.held_by_timer || d.held_by_ncz || d.held_by_desync || d.held_by_overlap;
    return d;
}

} // namespace interp
} // namespace TruckRoad

#pragma once

/// Client side interpolation of remote player states.
///
/// The server broadcasts the state of every nearby driver at its own tick
/// rate (20 - 60 Hz). Rendering the newest received state directly makes the
/// remote trucks "step" at exactly that rate (visible jitter / teleport like
/// motion). The client therefore keeps the last N received states of every
/// remote player together with the LOCAL receive timestamp and renders the
/// state that was true `kInterpolationDelayMs` milliseconds ago. Two
/// neighbouring states are then always available, so the position and the
/// heading can be interpolated smoothly.
///
/// Rules:
///  * the render time is `now - kInterpolationDelayMs` (never the newest
///    state) - that is what removes the stepping,
///  * when the render time lies BEHIND the oldest known state the oldest
///    state is returned (no backwards extrapolation),
///  * when the render time is AHEAD of the newest known state the newest
///    state is HELD (no forward extrapolation) - a driver that stops sending
///    must not fly off,
///  * the heading is interpolated along the SHORTEST arc, so a truck that
///    turns from 350 deg to 10 deg passes through 0 deg and not backwards
///    through 180 deg.
///
/// This header has NO game/Windows dependency on purpose: the interpolation
/// maths is unit tested standalone in
/// tools/test_interpolation_and_payload_guard.cpp.

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace TruckRoad {
namespace interp {

/// Number of received states kept per remote player (ring buffer).
constexpr size_t kHistorySize = 8;

/// Remote players are rendered this many milliseconds in the past so that two
/// neighbouring states are always available for the interpolation.
constexpr int kInterpolationDelayMs = 100;

/// A state that is older than this is not used for the interpolation anymore.
constexpr int kMaxStateAgeMs = 2000;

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

/// Blends two states (position/angles are interpolated, the flags are taken
/// from the closer state).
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

    /// Returns the state that was true at `render_time`.
    /// Returns false when no state was received at all.
    bool sample_at(std::chrono::steady_clock::time_point render_time, Sample& out) const {
        if (m_samples.empty()) return false;

        // Older than everything we know -> hold the oldest state.
        if (render_time <= m_samples.front().stamp) {
            out = m_samples.front();
            return true;
        }
        // Newer than everything we know -> HOLD the newest state (no
        // extrapolation, a silent driver must not fly off).
        if (render_time >= m_samples.back().stamp) {
            out = m_samples.back();
            return true;
        }

        for (size_t i = 0; i + 1 < m_samples.size(); ++i) {
            const Sample& a = m_samples[i];
            const Sample& b = m_samples[i + 1];
            if (render_time >= a.stamp && render_time <= b.stamp) {
                const double span = std::chrono::duration<double>(b.stamp - a.stamp).count();
                float t = 0.0f;
                if (span > 0.0) {
                    t = static_cast<float>(std::chrono::duration<double>(render_time - a.stamp).count() / span);
                }
                if (t < 0.0f) t = 0.0f;
                if (t > 1.0f) t = 1.0f;
                out = blend(a, b, t);
                return true;
            }
        }

        out = m_samples.back();
        return true;
    }

private:
    std::vector<Sample> m_samples;
};

} // namespace interp
} // namespace TruckRoad

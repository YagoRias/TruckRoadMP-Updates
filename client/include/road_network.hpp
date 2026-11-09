#pragma once

#include <vector>
#include <string>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <mutex>

namespace TruckRoad {

#pragma pack(push, 1)
struct RoadSegment {
    float x1, z1;
    float x2, z2;
};
#pragma pack(pop)

class RoadNetworkManager {
public:
    static RoadNetworkManager& get() {
        static RoadNetworkManager s_instance;
        return s_instance;
    }

    void load();
    bool is_loaded() const;
    size_t segment_count() const;

    /// O(1) uzamsal sorgu: (center_x, center_z) merkezli ve radius_m yarıçaplı daire içindeki yol segmentlerini çeker.
    void query_segments(double center_x, double center_z, float radius_m, std::vector<RoadSegment>& out_segments) const;

private:
    RoadNetworkManager() = default;
    ~RoadNetworkManager() = default;

    bool load_from_file(const std::string& path);
    void populate_fallback_highways();

    mutable std::recursive_mutex m_mutex;
    bool m_loaded = false;
    std::vector<RoadSegment> m_segments;
    float m_cell_size = 1000.0f;
    std::unordered_map<uint64_t, std::vector<uint32_t>> m_grid;
};

} // namespace TruckRoad

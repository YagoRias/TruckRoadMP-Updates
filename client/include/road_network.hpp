#pragma once

#include "map_projection.hpp"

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

    /// Yol ağının kapladığı dünya bölgesinin sınırları. Oyunun haritası bu
    /// bölgeyi gösterebildiği için harita projeksiyonunun varsayılan
    /// yakınlaştırması buradan türetilir.
    bool get_world_extent(double& min_x, double& min_z, double& max_x, double& max_z) const;

    /// Dünya bölgesinin yarıçapı (köşegenin yarısı) - haritanın gösterebileceği
    /// bölgenin yarıçapı.
    double world_extent_radius() const;

    /// Verilen konuma en yakın yol segmentini arar (arama yarıçapı ile).
    /// Dönen bilgi map_projection.hpp içindeki saf geometri ile üretilir.
    bool find_nearest_road(double x, double z, double search_radius_m, mapproj::NearestRoad& out) const;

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

    // Kapsanan dunya bolgesi (yukleme sirasinda bir kez hesaplanir).
    double m_extent_min_x = 0.0;
    double m_extent_min_z = 0.0;
    double m_extent_max_x = 0.0;
    double m_extent_max_z = 0.0;
    double m_extent_radius = 0.0;

    /// Kapsanan dunya bolgesini yeniden hesaplar.
    void compute_extent();
};

} // namespace TruckRoad

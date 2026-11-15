#include "road_network.hpp"
#include <windows.h>
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <filesystem>
#include <iostream>

namespace TruckRoad {

static inline uint64_t MakeGridKey(int gx, int gz) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(gx)) << 32) | static_cast<uint32_t>(gz);
}

void RoadNetworkManager::load() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_loaded) return;

    // Aday dosya konumları
    std::vector<std::string> candidates;

    // 1. DLL'in çalıştığı dizin
    char modulePath[MAX_PATH] = { 0 };
    HMODULE hMod = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&RoadNetworkManager::get), &hMod);
    if (hMod && GetModuleFileNameA(hMod, modulePath, sizeof(modulePath)) > 0) {
        std::filesystem::path p(modulePath);
        candidates.push_back((p.parent_path() / "roads.bin").string());
        candidates.push_back((p.parent_path().parent_path() / "bin" / "roads.bin").string());
        candidates.push_back((p.parent_path().parent_path() / "assets" / "roads.bin").string());
    }

    // 2. Mevcut çalışma dizini ve proje kökü
    candidates.push_back("roads.bin");
    candidates.push_back("bin\\roads.bin");
    candidates.push_back("assets\\roads.bin");
    candidates.push_back("client\\build\\bin\\roads.bin");
    candidates.push_back("D:\\TruckRoadMP\\bin\\roads.bin");
    candidates.push_back("D:\\TruckRoadMP\\assets\\roads.bin");
    candidates.push_back("D:\\TruckRoadMP\\client\\build\\bin\\roads.bin");

    // 3. AppData klasörü
    char appdata[MAX_PATH] = { 0 };
    if (GetEnvironmentVariableA("APPDATA", appdata, sizeof(appdata)) > 0) {
        std::string app_bin = std::string(appdata) + "\\truckroad-launcher\\roads.bin";
        candidates.push_back(app_bin);
    }

    for (const auto& path : candidates) {
        if (std::filesystem::exists(path)) {
            if (load_from_file(path)) {
                return;
            }
        }
    }

    // Harici ikili dosya bulunamazsa kritik Avrupa otoyol koridorlarını (Duisburg-Calais vb.) hafızaya ekle
    populate_fallback_highways();
}

bool RoadNetworkManager::load_from_file(const std::string& path) {
    FILE* fp = nullptr;
    if (fopen_s(&fp, path.c_str(), "rb") != 0 || !fp) return false;

    uint32_t header[3] = { 0 };
    if (fread(header, sizeof(uint32_t), 3, fp) != 3) {
        fclose(fp);
        return false;
    }

    if (header[0] != 0x524F4144) { // "ROAD" Magic
        fclose(fp);
        return false;
    }

    uint32_t count = header[2];
    if (count == 0 || count > 500000) {
        fclose(fp);
        return false;
    }

    m_segments.resize(count);
    size_t read_count = fread(m_segments.data(), sizeof(RoadSegment), count, fp);
    fclose(fp);

    if (read_count != count) {
        m_segments.resize(read_count);
    }

    // O(1) Uzamsal ızgara indekslemesi oluştur (1000m hücre boyutu)
    m_grid.clear();
    for (uint32_t i = 0; i < m_segments.size(); ++i) {
        const auto& s = m_segments[i];
        if (!std::isfinite(s.x1) || !std::isfinite(s.z1) || !std::isfinite(s.x2) || !std::isfinite(s.z2) ||
            s.x1 < -1.0e8f || s.x1 > 1.0e8f || s.z1 < -1.0e8f || s.z1 > 1.0e8f ||
            s.x2 < -1.0e8f || s.x2 > 1.0e8f || s.z2 < -1.0e8f || s.z2 > 1.0e8f) {
            continue;
        }

        int gx1 = static_cast<int>(std::floor(s.x1 / m_cell_size));
        int gz1 = static_cast<int>(std::floor(s.z1 / m_cell_size));
        int gx2 = static_cast<int>(std::floor(s.x2 / m_cell_size));
        int gz2 = static_cast<int>(std::floor(s.z2 / m_cell_size));

        int min_gx = (std::min)(gx1, gx2);
        int max_gx = (std::max)(gx1, gx2);
        int min_gz = (std::min)(gz1, gz2);
        int max_gz = (std::max)(gz1, gz2);

        for (int gx = min_gx; gx <= max_gx; ++gx) {
            for (int gz = min_gz; gz <= max_gz; ++gz) {
                m_grid[MakeGridKey(gx, gz)].push_back(i);
            }
        }
    }

    m_loaded = true;
    compute_extent();
    return true;
}

void RoadNetworkManager::populate_fallback_highways() {
    m_segments.clear();
    m_grid.clear();

    // Calais - Duisburg efsanevi C-D rotası segmentleri (Prism3D koordinatları)
    struct Node { float x, z; };
    static const Node cd_corridor[] = {
        { -28500.0f,  4120.0f },
        { -28200.0f,  3950.0f },
        { -27800.0f,  3800.0f },
        { -27200.0f,  3600.0f },
        { -26500.0f,  3400.0f },
        { -25800.0f,  3250.0f },
        { -25000.0f,  3100.0f },
        { -24200.0f,  2950.0f },
        { -23400.0f,  2850.0f },
        { -22600.0f,  2750.0f },
        { -21800.0f,  2650.0f },
        { -21000.0f,  2550.0f },
        { -20200.0f,  2450.0f },
        { -19400.0f,  2350.0f },
        { -18600.0f,  2250.0f },
        { -17800.0f,  2150.0f },
        { -17000.0f,  2050.0f },
        { -16200.0f,  1950.0f },
        { -15400.0f,  1850.0f },
        { -14600.0f,  1750.0f },
        { -13800.0f,  1650.0f },
        { -13000.0f,  1550.0f },
        { -12200.0f,  1450.0f },
        { -11400.0f,  1350.0f },
        { -10600.0f,  1250.0f },
        {  -9800.0f,  1150.0f },
        {  -9000.0f,  1050.0f },
        {  -8200.0f,   950.0f },
        {  -7400.0f,   850.0f },
        {  -6600.0f,   750.0f },
        {  -5800.0f,   650.0f },
        {  -5000.0f,   550.0f },
        {  -4200.0f,   450.0f },
        {  -3400.0f,   350.0f }
    };

    size_t n = sizeof(cd_corridor) / sizeof(cd_corridor[0]);
    for (size_t i = 0; i + 1 < n; ++i) {
        RoadSegment seg{ cd_corridor[i].x, cd_corridor[i].z, cd_corridor[i+1].x, cd_corridor[i+1].z };
        uint32_t idx = static_cast<uint32_t>(m_segments.size());
        m_segments.push_back(seg);

        int gx1 = static_cast<int>(std::floor(seg.x1 / m_cell_size));
        int gz1 = static_cast<int>(std::floor(seg.z1 / m_cell_size));
        int gx2 = static_cast<int>(std::floor(seg.x2 / m_cell_size));
        int gz2 = static_cast<int>(std::floor(seg.z2 / m_cell_size));

        int min_gx = (std::min)(gx1, gx2);
        int max_gx = (std::max)(gx1, gx2);
        int min_gz = (std::min)(gz1, gz2);
        int max_gz = (std::max)(gz1, gz2);

        for (int gx = min_gx; gx <= max_gx; ++gx) {
            for (int gz = min_gz; gz <= max_gz; ++gz) {
                m_grid[MakeGridKey(gx, gz)].push_back(idx);
            }
        }
    }

    m_loaded = true;
    compute_extent();
}

bool RoadNetworkManager::is_loaded() const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_loaded;
}

size_t RoadNetworkManager::segment_count() const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_segments.size();
}

void RoadNetworkManager::query_segments(double center_x, double center_z, float radius_m, std::vector<RoadSegment>& out_segments) const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_loaded) {
        const_cast<RoadNetworkManager*>(this)->load();
    }
    if (!m_loaded || m_segments.empty()) return;

    if (!std::isfinite(center_x) || !std::isfinite(center_z) || !std::isfinite(radius_m) || radius_m <= 0.0f ||
        center_x < -1.0e8 || center_x > 1.0e8 || center_z < -1.0e8 || center_z > 1.0e8) {
        return;
    }

    int r_cells = static_cast<int>(std::ceil(radius_m / m_cell_size));
    r_cells = (std::min)(r_cells, 50);

    int center_gx = static_cast<int>(std::floor(center_x / m_cell_size));
    int center_gz = static_cast<int>(std::floor(center_z / m_cell_size));

    double r2 = static_cast<double>(radius_m) * static_cast<double>(radius_m);
    std::unordered_set<uint32_t> seen;

    for (int dx = -r_cells; dx <= r_cells; ++dx) {
        for (int dz = -r_cells; dz <= r_cells; ++dz) {
            uint64_t key = MakeGridKey(center_gx + dx, center_gz + dz);
            auto it = m_grid.find(key);
            if (it != m_grid.end()) {
                for (uint32_t idx : it->second) {
                    if (seen.insert(idx).second) {
                        const auto& seg = m_segments[idx];
                        double mx = static_cast<double>((seg.x1 + seg.x2) * 0.5f) - center_x;
                        double mz = static_cast<double>((seg.z1 + seg.z2) * 0.5f) - center_z;
                        if (mx * mx + mz * mz <= r2 * 2.0) {
                            out_segments.push_back(seg);
                        }
                    }
                }
            }
        }
    }
}

bool RoadNetworkManager::get_world_extent(double& min_x, double& min_z, double& max_x, double& max_z) const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_loaded) {
        const_cast<RoadNetworkManager*>(this)->load();
    }
    if (!m_loaded || m_segments.empty()) return false;

    min_x = m_extent_min_x;
    min_z = m_extent_min_z;
    max_x = m_extent_max_x;
    max_z = m_extent_max_z;
    return true;
}

double RoadNetworkManager::world_extent_radius() const {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_loaded) {
        const_cast<RoadNetworkManager*>(this)->load();
    }
    return m_extent_radius;
}

void RoadNetworkManager::compute_extent() {
    m_extent_min_x = m_extent_min_z = m_extent_max_x = m_extent_max_z = 0.0;
    m_extent_radius = 0.0;

    bool first = true;
    for (const auto& s : m_segments) {
        const float xs[2] = { s.x1, s.x2 };
        const float zs[2] = { s.z1, s.z2 };
        for (int i = 0; i < 2; ++i) {
            if (!std::isfinite(xs[i]) || !std::isfinite(zs[i])) continue;
            if (first) {
                m_extent_min_x = m_extent_max_x = xs[i];
                m_extent_min_z = m_extent_max_z = zs[i];
                first = false;
                continue;
            }
            if (xs[i] < m_extent_min_x) m_extent_min_x = xs[i];
            if (xs[i] > m_extent_max_x) m_extent_max_x = xs[i];
            if (zs[i] < m_extent_min_z) m_extent_min_z = zs[i];
            if (zs[i] > m_extent_max_z) m_extent_max_z = zs[i];
        }
    }
    if (first) return;

    // Köşegenin yarısı = dikdörtgenin içine çizilen dairenin yarıçapı.
    const double dx = (m_extent_max_x - m_extent_min_x) * 0.5;
    const double dz = (m_extent_max_z - m_extent_min_z) * 0.5;
    m_extent_radius = std::sqrt(dx * dx + dz * dz);
}

bool RoadNetworkManager::find_nearest_road(double x, double z, double search_radius_m, mapproj::NearestRoad& out) const {
    out = mapproj::NearestRoad{};

    std::vector<RoadSegment> segments;
    query_segments(x, z, static_cast<float>(search_radius_m), segments);
    if (segments.empty()) return false;

    // Saf geometri map_projection.hpp icinde: ayni kod hem oyun icinde hem
    // de testte kullanilir.
    std::vector<mapproj::Segment2D> flat;
    flat.reserve(segments.size());
    for (const auto& s : segments) {
        mapproj::Segment2D seg;
        seg.x1 = s.x1;
        seg.z1 = s.z1;
        seg.x2 = s.x2;
        seg.z2 = s.z2;
        flat.push_back(seg);
    }

    out = mapproj::nearest_road(flat.data(), flat.size(), x, z);
    return out.found;
}

} // namespace TruckRoad

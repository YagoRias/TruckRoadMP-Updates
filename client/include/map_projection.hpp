#pragma once

/// Projeksiyon modeli - ETS2 tam ekran dunya haritasi (M tusu).
///
/// Haritanin cizimi oyun motoruna aittir; mod sadece uzak suruculeri
/// ImGui ile HARITA UZERINE bindiriyor. Bindirmenin yollarin tam ustune
/// oturmesi icin overlay, oyunun haritasiyla ayni projeksiyonu kullanmak
/// zorundadir:
///
///   * Dunya konumu, harita goruntusunun merkezi etrafinda tek bir olcek
///     (piksel / metre) ile ekrana yansitilir.
///   * Harita kuzey yukari (north-up) yonindedir: dunya eksenleri dogrudan
///     kullanilir, +X dogu (sag), -Z kuzey (yukari).
///
/// Oyun, haritanin yakinlastirma / kaydirma (zoom / pan) durumunu DIŞARI
/// vermedigi icin modelin uc degeri olculemez; bunlar kullanici tarafindan
/// ayarlanan ve kaydedilen sabitlerdir:
///   * gorunur dunya yaricapi (kacin kilometrelik alan gorunuyor),
///   * kalibrasyon olcek carpani (kalan olcek hatasi),
///   * dunya uzeyinde kayma (harita tam olarak yerel aracin uzerinde
///     degilse).
///
/// Bu baslik bilerek Oyun / Windows / ImGui bagimliligi ICERMEZ: projeksiyon
/// matematiği standalone olarak tools/test_map_projection.cpp icinde test
/// edilir.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace TruckRoad {
namespace mapproj {

// ---------------------------------------------------------------------------
// Model sabitleri
// ---------------------------------------------------------------------------

/// Ekranin yarı genişliğinin bu kadarı harita alanını kaplar. Oyunun harita
/// çerçevesi ekrandan biraz küçüktür, bu yüzden 1.0 degil.
constexpr double kScreenRadiusFraction = 0.46;

/// Haritanin gosterebilecegi dunya bolgesinin yaricapinin bu kadari varsayilan
/// (yerel) yakinlastirma seviyesinde gorunur. Yol aginin kapsadigi alan
/// oyunun haritasinda gosterilebilen alanin kendisidir, bu yuzden gorunur
/// yaricap veriden turetilir.
constexpr double kDefaultZoomCoverage = 0.030;

/// Kullanici kalibrasyonunun sinirlari.
constexpr float kMinScaleMultiplier = 0.25f;
constexpr float kMaxScaleMultiplier = 4.00f;
constexpr float kMinOffsetM = -2000.0f;
constexpr float kMaxOffsetM = 2000.0f;
constexpr float kMinZoomScale = 0.20f;
constexpr float kMaxZoomScale = 3.00f;

/// Bir yol segmenti (dunya uzayinda). Yol agi float saklar, bu yardimci
/// double hassasiyetle calisir.
struct Segment2D {
    double x1 = 0.0;
    double z1 = 0.0;
    double x2 = 0.0;
    double z2 = 0.0;
};

/// Harita projeksiyonu.
///
/// center_x / center_z : harita goruntusunun merkezinin dunya koordinati.
/// meters_per_pixel     : olcek - bir ekran pikseli kac dunya metresi.
/// rotation_rad         : harita dondurmesi (0 = kuzey yukari).
struct MapProjection {
    double center_x = 0.0;
    double center_z = 0.0;
    double meters_per_pixel = 0.0;
    double rotation_rad = 0.0;
    bool valid = false;
};

/// Kullanici kalibrasyonu (ayarlar ekranindan degistirilir, JSON'a yazilir).
struct MapCalibration {
    /// Olcek carpani: 1.0 = varsayilan, > 1 oyun haritasi daha cok yakinlastirilmis
    /// (blipler ekranda daha fazla acilir), < 1 uzaklastirilmis.
    float scale_multiplier = 1.0f;
    /// Dunya uzeyinde X kaymasi (metre, + = dogu). Overlay'in butununu harita
    /// merkezine gore kaydirir: projeksiyon merkezini bu kadar kaydirir.
    float offset_x_m = 0.0f;
    /// Dunya uzeyinde Z kaymasi (metre, + = guney / - = kuzey).
    float offset_z_m = 0.0f;
    /// Harita yakinlastirma carpani: gorunur dunya yaricapini buyutur.
    float zoom_scale = 1.0f;
};

// ---------------------------------------------------------------------------
// Saf matematik
// ---------------------------------------------------------------------------

/// Kalibrasyonu sinirlar icinde tutar.
inline MapCalibration clamp_calibration(const MapCalibration& cal) {
    MapCalibration out = cal;
    if (!(out.scale_multiplier >= kMinScaleMultiplier)) out.scale_multiplier = kMinScaleMultiplier;
    if (out.scale_multiplier > kMaxScaleMultiplier) out.scale_multiplier = kMaxScaleMultiplier;
    if (!(out.offset_x_m >= kMinOffsetM)) out.offset_x_m = kMinOffsetM;
    if (out.offset_x_m > kMaxOffsetM) out.offset_x_m = kMaxOffsetM;
    if (!(out.offset_z_m >= kMinOffsetM)) out.offset_z_m = kMinOffsetM;
    if (out.offset_z_m > kMaxOffsetM) out.offset_z_m = kMaxOffsetM;
    if (!(out.zoom_scale >= kMinZoomScale)) out.zoom_scale = kMinZoomScale;
    if (out.zoom_scale > kMaxZoomScale) out.zoom_scale = kMaxZoomScale;
    return out;
}

/// Yol aginin kapsadigi dunya bolgesinin yaricapi (yaricap = ceyrek kosegen).
/// Veriden turetilir: oyunun haritasi bu alani gosterebilir.
inline double view_radius_from_extent(double extent_radius_m, float zoom_scale) {
    if (!(extent_radius_m > 0.0)) return 0.0;
    double zoom = zoom_scale;
    if (!(zoom >= kMinZoomScale)) zoom = kMinZoomScale;
    if (zoom > kMaxZoomScale) zoom = kMaxZoomScale;
    return extent_radius_m * kDefaultZoomCoverage * static_cast<double>(zoom);
}

/// Projeksiyonu olusturur.
///
/// @param center_x/center_z  harita goruntusunun merkezinin dunya koordinati
/// @param view_radius_m      gorunur dunya yaricapi (metre)
/// @param screen_w           ekran genisligi (piksel)
/// @param cal                kullanici kalibrasyonu
/// @param rotation_rad       harita dondurmesi (0 = kuzey yukari)
inline MapProjection build_projection(double center_x, double center_z,
                                       double view_radius_m,
                                       double screen_w,
                                       const MapCalibration& cal,
                                       double rotation_rad = 0.0) {
    MapProjection proj;
    if (!(view_radius_m > 1.0) || !(screen_w > 1.0)) {
        proj.valid = false;
        return proj;
    }

    const MapCalibration c = clamp_calibration(cal);

    // Harita alani ekranin ortasinda duran bir disk olarak cizilir.
    const double screen_radius_px = screen_w * 0.5 * kScreenRadiusFraction;

    // Piksel / metre. Kalibrasyon carpani olcegi duzeltir.
    double pixels_per_m = screen_radius_px / view_radius_m;
    pixels_per_m *= static_cast<double>(c.scale_multiplier);
    if (!(pixels_per_m > 1e-9)) {
        proj.valid = false;
        return proj;
    }

    proj.center_x = center_x - static_cast<double>(c.offset_x_m);
    proj.center_z = center_z - static_cast<double>(c.offset_z_m);
    proj.meters_per_pixel = 1.0 / pixels_per_m;
    proj.rotation_rad = rotation_rad;
    proj.valid = true;
    return proj;
}

/// Projeksiyonun piksel / metre degeri (meters_per_pixel'in tersi).
inline double pixels_per_meter(const MapProjection& proj) {
    if (!proj.valid || !(proj.meters_per_pixel > 1e-9)) return 0.0;
    return 1.0 / proj.meters_per_pixel;
}

/// Dunya konumunu harita ekranina yansitir (kuzey yukari).
///
/// +X (dogu) -> saga, -Z (kuzey) -> yukari. Harita dondurulmus ise dondurme
/// yonunde saat yonunde uygulanir (donme 0 iken harita aynen durur).
inline void project_to_pixel(const MapProjection& proj,
                             double world_x, double world_z,
                             double screen_center_x, double screen_center_y,
                             double& out_x, double& out_y) {
    if (!proj.valid) {
        out_x = screen_center_x;
        out_y = screen_center_y;
        return;
    }

    const double dx = world_x - proj.center_x;
    const double dz = world_z - proj.center_z;

    const double c = std::cos(proj.rotation_rad);
    const double s = std::sin(proj.rotation_rad);
    const double map_x = dx * c + dz * s;   // harita yerel X (donme 0'da dogu)
    const double map_z = -dx * s + dz * c;  // harita yerel Z (donme 0'da guney)

    const double ppm = pixels_per_meter(proj);
    out_x = screen_center_x + map_x * ppm;
    out_y = screen_center_y + map_z * ppm;
}

// ---------------------------------------------------------------------------
// Yol agi ile hizalama
// ---------------------------------------------------------------------------

/// Bir noktanin bir segmentin uzerindeki en yakin noktasi.
inline void closest_point_on_segment(double x1, double z1, double x2, double z2,
                                     double px, double pz,
                                     double& out_x, double& out_z) {
    const double dx = x2 - x1;
    const double dz = z2 - z1;
    const double len2 = dx * dx + dz * dz;

    double t = 0.0;
    if (len2 > 1e-12) {
        t = ((px - x1) * dx + (pz - z1) * dz) / len2;
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
    }
    out_x = x1 + dx * t;
    out_z = z1 + dz * t;
}

/// En yakin yolun bulundugu konum.
struct NearestRoad {
    bool found = false;
    double x = 0.0;          ///< yolun uzerindeki en yakin nokta
    double z = 0.0;
    double distance_m = 0.0; ///< nokta ile bu nokta arasindaki mesafe
    double dir_x = 0.0;      ///< yolun birim yon vektoru
    double dir_z = 1.0;
};

/// Verilen segmentler icinde (x, z) noktasina en yakin yolu bulur.
inline NearestRoad nearest_road(const Segment2D* segments, size_t count, double x, double z) {
    NearestRoad best;
    for (size_t i = 0; i < count; ++i) {
        const Segment2D& s = segments[i];
        double cx = 0.0;
        double cz = 0.0;
        closest_point_on_segment(s.x1, s.z1, s.x2, s.z2, x, z, cx, cz);

        const double ddx = cx - x;
        const double ddz = cz - z;
        const double d2 = ddx * ddx + ddz * ddz;

        if (!best.found || d2 < best.distance_m * best.distance_m) {
            best.found = true;
            best.x = cx;
            best.z = cz;
            best.distance_m = std::sqrt(d2);

            const double sx = s.x2 - s.x1;
            const double sz = s.z2 - s.z1;
            const double len = std::sqrt(sx * sx + sz * sz);
            if (len > 1e-9) {
                best.dir_x = sx / len;
                best.dir_z = sz / len;
            }
        }
    }
    return best;
}

/// Bir konumun yola gore hizalanma duzeltmesi.
struct RoadAlignment {
    bool valid = false;
    double offset_x = 0.0;   ///< yol noktasi - konum
    double offset_z = 0.0;
    double distance_m = 0.0; ///< konumun yola uzakligi
};

/// Bulunan yola gore duzeltme vektorunu hesaplar (mesafe sinirini uygular).
inline RoadAlignment alignment_from_nearest(const NearestRoad& nr, double x, double z, double max_distance_m) {
    RoadAlignment out;
    if (!nr.found) return out;
    if (!(nr.distance_m <= max_distance_m)) return out;

    out.valid = true;
    out.offset_x = nr.x - x;
    out.offset_z = nr.z - z;
    out.distance_m = nr.distance_m;
    return out;
}

/// Konumu en yakin yola oturtur ve duzeltme vektorunu dondurur.
/// Mesafe max_distance_m'yi asarsa gecersiz sayilir (arac yol ustunde
/// degildir veya veri seti bu bolgeyi kapsamiyor).
inline RoadAlignment alignment_to_road(const Segment2D* segments, size_t count,
                                       double x, double z, double max_distance_m) {
    return alignment_from_nearest(nearest_road(segments, count, x, z), x, z, max_distance_m);
}

/// Siralanmis bir sayi dizisinin medyani (cift sayida ortalama).
inline double median_of(std::vector<double>& values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    if (n % 2 == 1) return values[n / 2];
    return 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

} // namespace mapproj
} // namespace TruckRoad

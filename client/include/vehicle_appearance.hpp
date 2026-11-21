#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  Vehicle appearance - the VISIBLE configuration of a remote vehicle.
///
///  The owner of a vehicle sends the complete configuration with the
///  customization blob: the cabin variant, the chassis, the wheel type, the
///  paint and the definition path of every single accessory. This header
///  turns that configuration into a compact description that the 3D renderer
///  can use - so a remote truck is not a generic box but the actual truck of
///  the other driver, down to the bull bar and the roof light bar.
///
///  IMPORTANT: the renderer rebuilds the shape from the CONFIGURATION, not from
///  the local game archives. A player therefore sees the complete truck of a
///  friend even when the DLC that contains an accessory is not installed
///  locally - the accessory is drawn from its definition path, not from the
///  local mesh.
///
///  Everything in this header is free of any platform dependency so that it
///  can be unit tested standalone:
///
///      g++ -std=c++17 -I client/include -o test_vehicle_appearance.exe \
///          tools/test_vehicle_appearance.cpp
/// ─────────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

namespace TruckRoad {
namespace vrm {
/// The silhouette family of a trailer body.
enum class TrailerBody : uint8_t {
    Unknown = 0,
    CurtainSider,   ///< the classic side curtain ("profiliner", "great")
    Box,            ///< a closed box body
    Tipper,         ///< a dump body
    Flatbed,        ///< an open flat bed with a headboard
    Tank,           ///< a tank trailer
    Container,      ///< a container carrier
    CarCarrier,     ///< a car transporter
    Lowboy,         ///< a low bed
    Bus             ///< a passenger bus
};

/// The accessories of a vehicle, as a bit mask.
///
/// The mask has two purposes: it decides which accessory is drawn, and it
/// carries the information WHICH accessory the local player does not own
/// (the stand-in). A stand-in is drawn in a neutral colour, so the viewer can
/// see that the shape is a placeholder and not the real part.
enum AccessoryBit : uint32_t {
    kAccBullBar       = 1u << 0,
    kAccRoofLightBar  = 1u << 1,
    kAccSideSkirt     = 1u << 2,
    kAccMudFlap       = 1u << 3,
    kAccExhaustStack  = 1u << 4,
    kAccRoofDeflector = 1u << 5,
    kAccSpoiler       = 1u << 6,
    kAccChromeGrille  = 1u << 7,
    kAccToolbox       = 1u << 8,
    kAccFuelTank      = 1u << 9,
    kAccSunVisor      = 1u << 10,
    kAccSideFairing   = 1u << 11,
    kAccBeaconBar     = 1u << 12,
};

/// The DLC family a definition path belongs to ("krone", "schwarzmuller",
/// "wielton", ...). Empty when the path belongs to the base game.
///
/// The family is the name of the DLC archive in the game root
/// ("dlc_krone.scs"), so the local ownership of a part can be decided
/// WITHOUT unpacking the archives.
inline std::string dlc_family_of(const std::string& definition_path);

/// The characteristic details of a trailer model.
///
/// The trailer packs are not all the same shape: the Krone Profiliner has the
/// ribbed aluminium side and the rounded roof, the Schwarzmüller EBI the big
/// rear doors, the Schmitz Curtain Master the low bogie. The details come out
/// of the model id, so the stand-in of a DLC trailer looks like the original.
enum TrailerLookBit : uint32_t {
    kLookAluminiumSide = 1u << 0,  ///< the ribbed side of a curtain sider
    kLookRoundedRoof   = 1u << 1,  ///< the roof curves down at the front
    kLookTwinDoors    = 1u << 2,  ///< two big rear doors
    kLookLowBogie     = 1u << 3,  ///< the bogie sits low
    kLookHighBogie     = 1u << 4,  ///< the bogie sits high (a tank / a tipper)
    kLookBoxCornerPost = 1u << 5,  ///< the corner posts of a box
};

// The helpers are defined further down in this header - the classifiers below
// already need them.
inline std::string to_lower_ascii(const std::string& text);
inline bool contains(const std::string& haystack, const char* needle);

/// The details of a trailer model id.
inline uint32_t classify_trailer_look(const std::string& model) {    if (model.empty()) return 0;
    const std::string name = to_lower_ascii(model);
    uint32_t look = 0;

    // The Krone curtain liners: the ribbed aluminium side and the round roof.
    if (contains(name, "profiliner") || contains(name, "trailainer")) {
        look |= kLookAluminiumSide | kLookRoundedRoof;
    }
    // The EBI platform (Schwarzmuller, Kassbohrer, Koegel, Schmitz, ...).
    if (contains(name, ".ebi")) {
        look |= kLookTwinDoors;
    }
    if (contains(name, "kurv") || contains(name, "coolliner")) {
        look |= kLookRoundedRoof;
    }
    if (contains(name, "curtain_master") || contains(name, "megastar")) {
        look |= kLookLowBogie;
    }
    if (contains(name, "tank") || contains(name, "pto") || contains(name, "dumper")) {
        look |= kLookHighBogie;
    }
    if (contains(name, "box") || contains(name, "dryliner") || contains(name, "coolliner") ||
        contains(name, "van")) {
        look |= kLookBoxCornerPost;
    }
    return look;
}

/// The kind of the vehicle.
enum class VehicleKind : uint8_t {
    Truck = 0,   ///< a tractor unit with an optional trailer
    Bus = 1,     ///< a coach (the "Coaches" pack) - a complete vehicle
    Car = 2,     ///< a passenger car - a complete vehicle
    Van = 3,     ///< a panel van - a complete vehicle
};

/// The style of a paint job.
///
/// The paint job packs (there are more than twenty of them) are not a single
/// colour - some of them are a stripe, some of them a big graphic. The style
/// decides what the renderer draws on the body.
enum class PaintStyle : uint8_t {
    Solid = 0,      ///< one colour
    TwoTone = 1,    ///< a stripe along the body
    Metallic = 2,   ///< a bright, reflective colour
    Graphic = 3,    ///< a big picture on the side of the body
};

/// The visible configuration of a remote vehicle.
struct Appearance {
    // ── The base configuration ─────────────────────────────────────────────
    uint8_t cabin_type = 0;    ///< 0 = Normal, 1 = Highline, 2 = Topline
    uint8_t chassis_type = 0;  ///< 0 = 4x2, 1 = 6x2, 2 = 6x4, 3 = 8x4
    uint8_t wheel_type = 0;    ///< the rim style (0 = steel, 1 = alloy, ...)
    uint8_t paint_type = 0;    ///< 0 = solid, 1 = two tone, 2 = metallic
    /// The style of the paint job (a paint job pack is often a graphic).
    PaintStyle paint_style = PaintStyle::Solid;
    /// The id of the selected paint job ("modern_lines", "street_art", ...).
    std::string paint_job;
    /// The brand of the trailer ("krone", "schwarzmuller", ...).
    std::string trailer_brand;
    /// The model of the trailer ("krone.profiliner", ...).
    std::string trailer_model_id;
    /// The kind of the vehicle - a coach is a complete vehicle, not a truck.
    VehicleKind vehicle_kind = VehicleKind::Truck;
    /// The characteristic details of the trailer model.
    uint32_t trailer_look = 0;
    TrailerBody trailer_body = TrailerBody::Unknown;

    // ── The accessories that are visible from the outside ──────────────────
    bool bull_bar = false;        ///< a front bull bar / push bar
    bool roof_light_bar = false;  ///< a light bar on the cab roof
    bool side_skirt = false;      ///< side skirts along the chassis
    bool mud_flap = false;        ///< mud flaps behind the wheels
    bool exhaust_stack = false;   ///< the exhaust stack behind the cab
    bool roof_deflector = false;  ///< the roof deflector of a highline cab
    bool spoiler = false;         ///< a roof spoiler
    bool chrome_grille = false;   ///< a chrome front grille
    bool toolbox = false;         ///< a toolbox on the side of the chassis
    bool fuel_tank = false;       ///< a side fuel tank
    bool sun_visor = false;       ///< a sun visor above the windscreen
    bool side_fairing = false;    ///< side fairings of a topline cab
    bool fifth_wheel = false;     ///< a fifth wheel / coupling plate
    bool beacon_bar = false;      ///< a rotating beacon bar on the roof

    /// True when the vehicle carries a trailer at all.
    bool has_trailer = false;

    /// The accessories that the local player does NOT own (the DLC is not
    /// installed). They are drawn as a stand-in in a neutral colour.
    uint32_t stand_in_mask = 0;
};

/// Lower cases an ASCII string (the definition paths are ASCII).
inline std::string to_lower_ascii(const std::string& text);

/// True when the (lower cased) haystack contains the needle.
inline bool contains(const std::string& haystack, const char* needle);

/// Classifies a trailer from its model name ("krone.profiliner") and from the
/// body type the game reports ("curtain_sider").
///
/// The definition id ("krone.profiliner") is accepted as well: it is the most
/// reliable source, because the game reports it for the coupled trailer.
inline TrailerBody classify_trailer_body(const std::string& model, const std::string& body_type,
                                         const std::string& definition = std::string());

/// Reads the accessories out of a single definition path. The path of an
/// accessory carries its name ("/def/vehicle/truck/a/accessories/bull_bar/..."),
/// which is how an accessory of a DLC the local player does not own is still
/// recognised.
inline void classify_accessory(const std::string& definition_path, Appearance& out);

/// Reads the CONFIGURATION variants out of a definition path: the cabin
/// variant ("highline" / "topline"), the chassis ("4x2" ... "8x4") and the
/// wheel type ("steel" / "alloy" / "chrome").
///
/// This is the fallback for the numeric values of the exported .sii: the
/// definition paths are always transmitted, the numeric values are not.
inline void classify_configuration_path(const std::string& definition_path, Appearance& out);

/// Builds the complete appearance of a vehicle.
inline Appearance build_appearance(uint8_t cabin_type, uint8_t chassis_type, uint8_t wheel_type,
                            uint8_t paint_type, const std::string& truck_model,
                            const std::string& trailer_model, const std::string& trailer_body_type,
                            const std::vector<std::string>& parts,
                            const std::string& trailer_definition = std::string());

/// The number of driven axles of a chassis type (4x2 -> 1, 6x4 -> 2, ...).
inline int driven_axles(uint8_t chassis_type);

/// The number of tag axles of a chassis type (the axles behind the driven ones).
inline int tag_axles(uint8_t chassis_type);

/// The height of the cab roof in metres (the normal cab is the lowest one).
inline float cab_roof_height(uint8_t cabin_type);

/// The typical length of a trailer body in metres.
inline float trailer_body_length(TrailerBody body);

inline std::string to_lower_ascii(const std::string& text) {
    std::string out = text;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return out;
}

inline bool contains(const std::string& haystack, const char* needle) {
    if (needle == nullptr || *needle == '\0') return false;
    return haystack.find(needle) != std::string::npos;
}

/// The trailer models of the DLCs and the family they belong to.
///
/// The game reports the model id ("krone.profiliner"), not the body type, so
/// the family has to be read out of the model name. The table covers every
/// trailer DLC of ETS2 / ATS - without it a Krone dump trailer ("krone.pto")
/// would be drawn as an unknown box.
struct TrailerModelEntry {
    const char* model;          ///< the model id, lower case
    TrailerBody family;
};

inline const TrailerModelEntry* trailer_model_table(size_t& out_count) {
    static const TrailerModelEntry kTable[] = {
        // ── Krone ────────────────────────────────────────────────────────
        { "krone.profiliner",  TrailerBody::CurtainSider },
        { "krone.ebi",         TrailerBody::CurtainSider },
        { "krone.trailainer",  TrailerBody::CurtainSider },
        { "krone.coolliner",   TrailerBody::Box },
        { "krone.multi",       TrailerBody::Box },
        { "krone.pto",         TrailerBody::Tipper },
        { "kramera.pto",       TrailerBody::Tipper },
        { "kramera.dumper",    TrailerBody::Tipper },
        { "kramera.pro",       TrailerBody::CurtainSider },

        // ── The other trailer DLCs ────────────────────────────────────────
        { "schwarzmuller.ebi", TrailerBody::CurtainSider },
        { "kassbohrer.ebi",    TrailerBody::CurtainSider },
        { "kogel.ebi",         TrailerBody::CurtainSider },
        { "schmitz.ebi",       TrailerBody::CurtainSider },
        { "hs_schoch.ebi",     TrailerBody::CurtainSider },
        { "wielton.euros",     TrailerBody::CurtainSider },
        { "nore.semi",         TrailerBody::CurtainSider },
        { "stoka.ebi",         TrailerBody::CurtainSider },
        { "grote.ebi",         TrailerBody::Box },
        { "zawiesie.ebi",      TrailerBody::CurtainSider },
        { "eurostar.ebi",      TrailerBody::CurtainSider },
        { "synergy.ebi",       TrailerBody::CurtainSider },
        { "synagro.tank",      TrailerBody::Tank },
        { "sun_roll.tank",     TrailerBody::Tank },
        { "trebm.flat",        TrailerBody::Flatbed },
        { "fassi.flat",        TrailerBody::Flatbed },
        { "euler.dumper",      TrailerBody::Tipper },
        { "koenig.tanker",     TrailerBody::Tank },
        { "vulcan.tanker",     TrailerBody::Tank },
        { "agroliner.tanker",  TrailerBody::Tank },
        { "zorse.low",         TrailerBody::Lowboy },
        { "lowboy.trailer",    TrailerBody::Lowboy },
        { "car_carrier.trailer", TrailerBody::CarCarrier },
        { "container.trailer", TrailerBody::Container },
    };
    out_count = sizeof(kTable) / sizeof(kTable[0]);
    return kTable;
}

/// The family of a trailer model id ("krone.profiliner"). Unknown when the
/// model is not in the table.
inline TrailerBody classify_trailer_model(const std::string& model) {
    if (model.empty()) return TrailerBody::Unknown;
    const std::string name = to_lower_ascii(model);

    size_t count = 0;
    const TrailerModelEntry* table = trailer_model_table(count);
    for (size_t i = 0; i < count; ++i) {
        if (name == table[i].model) return table[i].family;
    }

    // The EBI platform is a curtain sider at every brand ("kassbohrer.ebi",
    // "kogel.ebi", "schmitz.ebi", ...) - that is the most common name in the
    // trailer DLCs.
    if (contains(name, ".ebi")) return TrailerBody::CurtainSider;

    return TrailerBody::Unknown;
}

inline TrailerBody classify_trailer_body(const std::string& model, const std::string& body_type,
                                         const std::string& definition) {
    // 1) The model id - the most precise source (the game reports the model
    //    of the coupled trailer, not its body type).
    for (const std::string& source : { model, definition }) {
        const TrailerBody family = classify_trailer_model(source);
        if (family != TrailerBody::Unknown) return family;
    }

    // 2) The body type the game reports ("curtain_sider", "box", "tipper", ...).
    const std::string type = to_lower_ascii(body_type);
    const std::string name = to_lower_ascii(model);
    const std::string def = to_lower_ascii(definition);

    const auto has = [&](const char* needle) {
        return contains(type, needle) || contains(name, needle) || contains(def, needle);
    };

    if (has("curtain_sider") || has("curtain") || has("profiliner") || has("great") ||
        has("side_curtain") || has("schwarzmuller") || has("schwarzmuller") ||
        has("kramera_pro") || has("gp_pro")) {
        return TrailerBody::CurtainSider;
    }
    if (has("tipper") || has("dump") || has("dumper") || has("kramera")) {
        return TrailerBody::Tipper;
    }
    if (has("flatbed") || has("flat_bed") || has("flatbed_trailer") || has("platform")) {
        return TrailerBody::Flatbed;
    }
    if (has("tank") || has("tanker")) return TrailerBody::Tank;
    if (has("container") || has("container_carrier")) return TrailerBody::Container;
    if (has("car_carrier") || has("car_transporter") || has("car_trailer")) {
        return TrailerBody::CarCarrier;
    }
    if (has("lowboy") || has("low_boy") || has("lowbed")) return TrailerBody::Lowboy;
    if (has("bus") || has("coaching")) return TrailerBody::Bus;
    if (has("box") || has("dry") || has("van")) return TrailerBody::Box;

    return TrailerBody::Unknown;
}

/// The structure that was read out of a definition path.
///
/// The game organises EVERY vehicle definition the same way, so the path
/// itself is the source of truth - no per DLC table is needed:
///
///   /def/vehicle/trailer/curtain_sider/krone/krone.profiliner.sii
///         -> kind = trailer, family = curtain_sider, brand = krone
///   /def/vehicle/truck/6x4/scania/scania.s_2016.sii
///         -> kind = truck, family = 6x4, brand = scania
///   /def/vehicle/truck/a/accessories/bull_bar/scania/scania.s_2016.sii
///         -> kind = truck, accessory = bull_bar
///   /def/vehicle/truck/a/customization/paint/modern_lines/scania/xxx.sii
///         -> kind = truck, paint job = modern_lines
struct DefinitionPathInfo {
    bool valid = false;
    std::string kind;        ///< "truck" or "trailer"
    std::string family;      ///< the trailer body family / the truck chassis
    std::string brand;       ///< "krone", "scania", ...
    std::string model;       ///< "krone.profiliner"
    std::string accessory;   ///< "bull_bar"
    std::string paint_job;   ///< "modern_lines"
};

/// Splits a definition path into its parts.
inline DefinitionPathInfo parse_definition_path(const std::string& definition_path) {
    DefinitionPathInfo info;
    if (definition_path.empty()) return info;

    // The path uses "/" - it is normalised so the segments can be read.
    std::string path = definition_path;
    for (char& c : path) {
        if (c == '\\') c = '/';
    }
    const std::string lower = to_lower_ascii(path);

    // The segments between the slashes.
    std::vector<std::string> segments;
    size_t pos = 0;
    while (pos < path.size()) {
        const size_t end = path.find('/', pos);
        const std::string segment = path.substr(pos, (end == std::string::npos ? path.size() : end) - pos);
        if (!segment.empty()) segments.push_back(to_lower_ascii(segment));
        if (end == std::string::npos) break;
        pos = end + 1;
    }

    // "/def/vehicle/<kind>/..."
    for (size_t i = 0; i + 2 < segments.size(); ++i) {
        if (segments[i] != "def" || segments[i + 1] != "vehicle") continue;
        const std::string& kind = segments[i + 2];
        if (kind != "truck" && kind != "trailer" && kind != "bus") break;

        info.valid = true;
        info.kind = kind;

        // The trailer: /def/vehicle/trailer/<family>/<brand>/<model>.sii
        // The truck:    /def/vehicle/truck/<chassis>/<brand>/<model>.sii
        if (kind == "trailer" && i + 5 < segments.size()) {
            info.family = segments[i + 3];
            info.brand = segments[i + 4];
            info.model = segments[i + 5];
            // The file name carries the extension ("krone.profiliner.sii").
            const size_t dot = info.model.rfind(".sii");
            if (dot != std::string::npos && dot + 4 == info.model.size()) {
                info.model.erase(dot);
            }
        } else if (kind == "truck") {
            // The chassis appears as its own segment (".../6x4/..."), not
            // necessarily right behind the kind - the variant folder ("a")
            // sits between them.
            for (size_t k = i + 3; k < segments.size(); ++k) {
                const std::string& candidate = segments[k];
                if (candidate.size() == 3 && candidate[1] == 'x' &&
                    candidate[0] >= '4' && candidate[0] <= '8' &&
                    candidate[2] >= '2' && candidate[2] <= '4') {
                    info.family = candidate;
                    break;
                }
            }
            // The accessories: /def/vehicle/truck/a/accessories/<name>/...
            // The paint jobs:  /def/vehicle/truck/a/customization/paint/<job>/...
            for (size_t k = i + 3; k + 1 < segments.size(); ++k) {
                if (segments[k] == "accessories" && k + 1 < segments.size()) {
                    if (info.accessory.empty()) info.accessory = segments[k + 1];
                }
                if (segments[k] == "paint" && k + 1 < segments.size()) {
                    if (info.paint_job.empty()) info.paint_job = segments[k + 1];
                }
            }
            // The brand and the model of the truck.
            for (size_t k = i + 3; k + 1 < segments.size(); ++k) {
                if (segments[k] == "accessories" || segments[k] == "customization") break;
                if (info.brand.empty() && !segments[k].empty()) {
                    info.brand = segments[k];
                    info.model = segments[k + 1];
                    break;
                }
            }
        }
        break;
    }
    return info;
}

/// The style of a paint job id.
inline PaintStyle classify_paint_job(const std::string& paint_job) {
    if (paint_job.empty()) return PaintStyle::Solid;
    const std::string job = to_lower_ascii(paint_job);

    if (contains(job, "stripe") || contains(job, "lines") || contains(job, "line")) {
        return PaintStyle::TwoTone;
    }
    if (contains(job, "metallic") || contains(job, "pearl")) {
        return PaintStyle::Metallic;
    }
    // The picture packs: a big graphic on the side of the body.
    static const char* const kGraphic[] = {
        "dragon", "raven", "streetart", "street_art", "pirates", "prehistoric",
        "vikings", "fantasy", "christmas", "halloween", "space", "nature",
        "valentine", "winter", "toys", "lunar", "north", "greek", "pink_ribbon",
        "ribbon", "art",
    };
    for (const char* needle : kGraphic) {
        if (contains(job, needle)) return PaintStyle::Graphic;
    }
    return PaintStyle::Solid;
}

inline void classify_accessory(const std::string& definition_path, Appearance& out) {
    if (definition_path.empty()) return;
    const std::string path = to_lower_ascii(definition_path);

    // The keywords are ordered from the most specific to the most general one:
    // "light bar" has to be checked before "bar", "mud flap" before "flap" and
    // so on, otherwise one accessory would trigger several flags.
    if (contains(path, "bull_bar") || contains(path, "bullbar") ||
        contains(path, "bumper_bull") || contains(path, "push_bar")) {
        out.bull_bar = true;
    }
    if (contains(path, "light_bar") || contains(path, "led_bar") ||
        contains(path, "roof_light") || contains(path, "lighthouse") ||
        contains(path, "beacon_bar") || contains(path, "bar_light")) {
        out.roof_light_bar = true;
    }
    if (contains(path, "beacon")) {
        out.beacon_bar = true;
    }
    if (contains(path, "side_skirt") || contains(path, "skirt")) {
        out.side_skirt = true;
    }
    if (contains(path, "mudflap") || contains(path, "mud_flap")) {
        out.mud_flap = true;
    }
    if (contains(path, "exhaust")) {
        out.exhaust_stack = true;
    }
    if (contains(path, "deflector")) {
        out.roof_deflector = true;
    }
    if (contains(path, "spoiler")) {
        out.spoiler = true;
    }
    if (contains(path, "grille") || contains(path, "grill")) {
        out.chrome_grille = true;
    }
    if (contains(path, "toolbox") || contains(path, "tool_box")) {
        out.toolbox = true;
    }
    if (contains(path, "fuel_tank") || contains(path, "fuel_tank_large") ||
        contains(path, "tank_fuel")) {
        out.fuel_tank = true;
    }
    if (contains(path, "visor")) {
        out.sun_visor = true;
    }
    if (contains(path, "fairing")) {
        out.side_fairing = true;
    }
    if (contains(path, "fifth_wheel")) {
        out.fifth_wheel = true;
    }
}

/// The accessory bit of a definition path (0 when the path is not an accessory).
inline uint32_t accessory_bit(const std::string& definition_path) {
    if (definition_path.empty()) return 0;
    const std::string path = to_lower_ascii(definition_path);

    if (contains(path, "bull_bar") || contains(path, "bullbar") ||
        contains(path, "bumper_bull") || contains(path, "push_bar")) {
        return kAccBullBar;
    }
    if (contains(path, "light_bar") || contains(path, "led_bar") ||
        contains(path, "roof_light") || contains(path, "lighthouse") ||
        contains(path, "beacon_bar") || contains(path, "bar_light")) {
        return kAccRoofLightBar;
    }
    if (contains(path, "beacon")) return kAccBeaconBar;
    if (contains(path, "side_skirt") || contains(path, "skirt")) return kAccSideSkirt;
    if (contains(path, "mudflap") || contains(path, "mud_flap")) return kAccMudFlap;
    if (contains(path, "exhaust")) return kAccExhaustStack;
    if (contains(path, "deflector")) return kAccRoofDeflector;
    if (contains(path, "spoiler")) return kAccSpoiler;
    if (contains(path, "grille") || contains(path, "grill")) return kAccChromeGrille;
    if (contains(path, "toolbox") || contains(path, "tool_box")) return kAccToolbox;
    if (contains(path, "fuel_tank") || contains(path, "fuel_tank_large") ||
        contains(path, "tank_fuel")) {
        return kAccFuelTank;
    }
    if (contains(path, "visor")) return kAccSunVisor;
    if (contains(path, "fairing")) return kAccSideFairing;
    return 0;
}

/// A DLC family and the archive that carries it.
struct DlcArchiveEntry {
    const char* family;         ///< the family as it appears in the path
    const char* archive;         ///< the archive in the game root ("dlc_krone.scs")
};

inline const DlcArchiveEntry* dlc_archive_table(size_t& out_count) {
    static const DlcArchiveEntry kTable[] = {
        // ── The trailer DLCs ──────────────────────────────────────────────
        { "krone",         "dlc_krone.scs" },
        { "schwarzmuller", "dlc_schwarzmuller.scs" },
        { "kassbohrer",    "dlc_kassbohrer.scs" },
        { "kogel",         "dlc_kogel.scs" },
        { "schmitz",       "dlc_schmitz.scs" },
        { "wielton",       "dlc_wielton.scs" },
        { "tirsan",        "dlc_tirsan.scs" },
        { "feldbinder",    "dlc_feldbinder.scs" },
        { "hs_schoch",     "dlc_hs_schoch.scs" },
        { "jcb",           "dlc_jcb.scs" },
        { "trailers",      "dlc_trailers.scs" },
        // The "Trailers" pack carries several brands.
        { "nore",          "dlc_trailers.scs" },
        { "stoka",         "dlc_trailers.scs" },
        { "zawiesie",      "dlc_trailers.scs" },
        { "grote",         "dlc_trailers.scs" },
        { "synagro",       "dlc_trailers.scs" },
        { "eurostar",      "dlc_trailers.scs" },
        { "synergy",       "dlc_trailers.scs" },
        { "sun_roll",      "dlc_trailers.scs" },
        { "trebm",         "dlc_trailers.scs" },
        { "fassi",         "dlc_trailers.scs" },
        { "euler",         "dlc_trailers.scs" },
        { "koenig",        "dlc_trailers.scs" },
        { "vulcan",        "dlc_trailers.scs" },
        { "agroliner",     "dlc_trailers.scs" },
        { "zorse",         "dlc_trailers.scs" },

        // ── The paint job packs ───────────────────────────────────────────
        { "lines",          "dlc_lines.scs" },
        { "streetart",      "dlc_streetart.scs" },
        { "super_stripes",  "dlc_super_stripes.scs" },
        { "metallics",      "dlc_metallics.scs" },
        { "metallics2",     "dlc_metallics2.scs" },
        { "christmas",      "dlc_christmas.scs" },
        { "halloween",      "dlc_halloween.scs" },
        { "fantasy",        "dlc_fantasy.scs" },
        { "nature",         "dlc_nature.scs" },
        { "north",          "dlc_north.scs" },
        { "pirates",        "dlc_pirates.scs" },
        { "prehistoric",     "dlc_prehistoric.scs" },
        { "vikings",        "dlc_vikings.scs" },
        { "valentine",      "dlc_valentine.scs" },
        { "pink_ribbon",    "dlc_pink_ribbon.scs" },
        { "space",          "dlc_space.scs" },
        { "toys",           "dlc_toys.scs" },
        { "winter",         "dlc_winter.scs" },
        { "dragon",         "dlc_dragon.scs" },
        { "raven",          "dlc_raven.scs" },
        { "greek",          "dlc_greek_paintjobs.scs" },
        { "lunar",          "dlc_lunar_new_year.scs" },
        { "dutch_style",    "dlc_dutch_style.scs" },

        // ── The tuning packs ──────────────────────────────────────────────
        { "actros",       "dlc_actros_tuning.scs" },
        { "daf_tuning",   "dlc_daf_tuning_pack.scs" },
        { "mighty",       "dlc_mighty_griffin.scs" },
        { "renault_t",    "dlc_renault_t_tuning.scs" },
        { "volvo_tuning", "dlc_volvo_tuning_pack.scs" },
        { "rims",         "dlc_rims.scs" },
        { "goodyear",     "dlc_goodyear.scs" },
        { "michelin",     "dlc_michelin.scs" },

        // ── The truck DLCs ─────────────────────────────────────────────────
        { "daf",          "dlc_daf_xd.scs" },
        { "man_tgx",      "dlc_man_tgx_2020.scs" },
        { "iveco",        "dlc_iveco_sway.scs" },
        { "renault",      "dlc_renault_etech_t.scs" },
        { "scania_s",     "dlc_scania_s_2024e.scs" },
        { "volvo_fh",     "dlc_volvo_fh_2021.scs" },
        { "vabis",        "dlc_vabis.scs" },
        { "westfalia",    "dlc_westfalia.scs" },
    };
    out_count = sizeof(kTable) / sizeof(kTable[0]);
    return kTable;
}

/// The archive of the DLC a definition path belongs to ("dlc_krone.scs").
///
/// The family is a segment of the definition path ("/krone/...") and the
/// archive sits in the game root under the same name - so the local ownership
/// of a part is decided by looking at the game folder, without unpacking the
/// (LZMA compressed) archives.
///
/// Empty when the family is unknown: the part is then kept (never hide a part
/// that the player may own).
inline std::string dlc_archive_of(const std::string& definition_path) {
    if (definition_path.empty()) return std::string();
    const std::string path = to_lower_ascii(definition_path);

    size_t count = 0;
    const DlcArchiveEntry* table = dlc_archive_table(count);
    for (size_t i = 0; i < count; ++i) {
        if (path.find(std::string("/") + table[i].family + "/") != std::string::npos) {
            return std::string(table[i].archive);
        }
        // The wheel of a DLC is named after it, not after a folder:
        // "/def/vehicle/t_wheel/krone_385_65_r22_5.sii".
        if (path.find("/t_wheel/") != std::string::npos &&
            path.find(std::string("/t_wheel/") + table[i].family + "_") != std::string::npos) {
            return std::string(table[i].archive);
        }
    }
    return std::string();
}

/// The DLC family a definition path belongs to ("krone", "schwarzmuller", ...).
/// Empty when the path belongs to the base game.
inline std::string dlc_family_of(const std::string& definition_path) {
    if (definition_path.empty()) return std::string();
    const std::string path = to_lower_ascii(definition_path);

    size_t count = 0;
    const DlcArchiveEntry* table = dlc_archive_table(count);
    for (size_t i = 0; i < count; ++i) {
        if (path.find(std::string("/") + table[i].family + "/") != std::string::npos) {
            return std::string(table[i].family);
        }
        // The wheel of a DLC is named after it, not after a folder:
        // "/def/vehicle/t_wheel/krone_385_65_r22_5.sii".
        if (path.find("/t_wheel/") != std::string::npos &&
            path.find(std::string("/t_wheel/") + table[i].family + "_") != std::string::npos) {
            return std::string(table[i].family);
        }
    }
    return std::string();
}

/// The kind of a definition - the stand-in pack holds one file per kind, so
/// the engine always finds the block type it expects in the file it loads.
enum class StandInKind {
    Chassis,    ///< accessory_chassis_data
    Body,       ///< accessory_trailer_body_data
    Paint,      ///< accessory_paint_job_data
    Wheel,      ///< accessory_wheel_data
    Unknown,    ///< no stand-in exists for this kind
};

/// Classifies a DLC definition path.
///
/// The DLCs name their parts after the role they have ("chassis.sii",
/// "accessory/body.sii", "company_paint_job/default.sii", "/t_wheel/...").
inline StandInKind standin_kind_of(const std::string& definition_path) {
    if (definition_path.empty()) return StandInKind::Unknown;
    const std::string path = to_lower_ascii(definition_path);

    // The wheel of a trailer lives outside the trailer folder.
    if (path.find("/t_wheel/") != std::string::npos) return StandInKind::Wheel;
    if (path.find("paint_job") != std::string::npos) return StandInKind::Paint;
    if (path.find("chassis") != std::string::npos) return StandInKind::Chassis;
    if (path.find("/body") != std::string::npos) return StandInKind::Body;
    if (path.find("body/") != std::string::npos) return StandInKind::Body;
    return StandInKind::Unknown;
}

/// The stand-in definition path of a DLC family.
///
/// The stand-in pack of the mod (the launcher generates and installs it before
/// the game starts) puts a definition under this path. When a remote vehicle
/// uses a DLC that the local player does not own, the definition is rewritten
/// to the stand-in - the vehicle then loads with the stand-in instead of
/// crashing on the missing asset.
///
/// One file per kind: the engine resolves a path to the block TYPE it expects
/// ("accessory_chassis_data", "accessory_trailer_body_data", ...), so every
/// file holds exactly one block of that type.
///
/// The path is only a NAME: whether the pack is really installed is decided by
/// the caller (the file has to exist in the game's mod folder).
inline std::string standin_path_of(const std::string& definition_path) {
    if (definition_path.empty()) return std::string();
    const std::string family = dlc_family_of(definition_path);
    if (family.empty()) return std::string();

    const StandInKind kind = standin_kind_of(definition_path);
    const char* suffix = nullptr;
    switch (kind) {
        case StandInKind::Chassis: suffix = "_chassis"; break;
        case StandInKind::Body:    suffix = "_body";    break;
        case StandInKind::Paint:   suffix = "_paint";   break;
        case StandInKind::Wheel:   suffix = "_wheel";   break;
        case StandInKind::Unknown: break;
    }
    if (suffix == nullptr) return std::string();

    // The wheel of a trailer lives outside the trailer folder, every other
    // part of a trailer belongs to the trailer itself.
    const std::string lower = to_lower_ascii(definition_path);
    const bool is_trailer = kind == StandInKind::Wheel ||
                            lower.find("/def/vehicle/trailer/") != std::string::npos;
    if (!is_trailer) return std::string();

    return "/def/vehicle/trailer/trump_standin_" + family + suffix + ".sii";
}

/// The stand-in block name of a DLC definition block name.
///
/// The vehicle definition of a DLC names its physical definition by a BLOCK
/// NAME ("trailer_def.krone.dryliner.single_3.dryvan"), not by a path. That
/// block lives inside the DLC as well, so it has to be replaced by the
/// stand-in of the family - otherwise the engine does not find the physical
/// definition of the trailer at all.
///
/// Returns an empty string when the name does not belong to a known DLC.
inline std::string standin_definition_name_of(const std::string& block_name) {
    if (block_name.empty()) return std::string();

    const char* prefixes[] = { "trailer_def.", "truck_def." };
    for (const char* prefix : prefixes) {
        const size_t len = std::string(prefix).size();
        if (block_name.compare(0, len, prefix) != 0) continue;

        // The family is the segment behind the prefix.
        const std::string rest = block_name.substr(len);
        const size_t dot = rest.find('.');
        const std::string family = (dot == std::string::npos) ? rest : rest.substr(0, dot);
        if (family.empty()) return std::string();

        // Only a family that really is a DLC counts - the name of a base game
        // vehicle has to stay untouched.
        if (dlc_family_of("/def/vehicle/trailer/" + family + "/x.sii").empty()) {
            return std::string();
        }
        return std::string("trailer_def.trump_standin.") + family;
    }
    return std::string();
}

/// True when the path points at a stand-in of the mod.
inline bool is_standin_path(const std::string& path) {
    return path.find("/trump_standin_") != std::string::npos;
}

/// The brands and models that are only coaches.
///
/// The coach brands do not make trucks in ETS2 / ATS, so they are safe. The
/// brands that DO make trucks (MAN, Mercedes, Iveco, Volvo) are only used
/// together with a model word, otherwise a truck would be drawn as a bus.
inline VehicleKind classify_vehicle_kind(const std::string& model) {
    const std::string name = to_lower_ascii(model);

    // The definition path says it directly: "/def/vehicle/bus/...".
    if (contains(name, "/def/vehicle/bus/") || contains(name, "/bus/")) {
        return VehicleKind::Bus;
    }
    if (contains(name, "coach")) return VehicleKind::Bus;

    // The coach only brands.
    static const char* const kBusBrands[] = {
        "setra", "neoplan", "vdl", "solaris", "irisbus", "karosa", "a.y.s",
    };
    for (const char* brand : kBusBrands) {
        if (contains(name, brand)) return VehicleKind::Bus;
    }

    // The coach model words (the brands that also make trucks).
    static const char* const kBusModels[] = {
        "tourismo", "citaro", "lions_city", "lions city", "lion's_city",
        "cityliner", "omnicity", "omni_city", "citybus", "intercity",
    };
    for (const char* word : kBusModels) {
        if (contains(name, word)) return VehicleKind::Bus;
    }

    return VehicleKind::Truck;
}

/// The trailer family of a path segment ("curtain_sider", "dump", "flatbed").
inline TrailerBody trailer_family_from_word(const std::string& word) {
    if (word.empty()) return TrailerBody::Unknown;
    const std::string w = to_lower_ascii(word);
    if (contains(w, "curtain")) return TrailerBody::CurtainSider;
    if (contains(w, "tipper") || contains(w, "dump")) return TrailerBody::Tipper;
    if (contains(w, "flat") || contains(w, "platform")) return TrailerBody::Flatbed;
    if (contains(w, "tank")) return TrailerBody::Tank;
    if (contains(w, "container")) return TrailerBody::Container;
    if (contains(w, "car")) return TrailerBody::CarCarrier;
    if (contains(w, "low")) return TrailerBody::Lowboy;
    if (contains(w, "bus") || contains(w, "coach")) return TrailerBody::Bus;
    if (contains(w, "box") || contains(w, "van") || contains(w, "dry")) return TrailerBody::Box;
    return TrailerBody::Unknown;
}

inline void classify_configuration_path(const std::string& definition_path, Appearance& out) {
    if (definition_path.empty()) return;
    const std::string path = to_lower_ascii(definition_path);
    const DefinitionPathInfo info = parse_definition_path(definition_path);

    // ── The chassis comes from the path ("/def/vehicle/truck/6x4/...") ────
    if (info.family == "4x2") out.chassis_type = 0;
    else if (info.family == "6x2") out.chassis_type = 1;
    else if (info.family == "6x4") out.chassis_type = 2;
    else if (info.family == "8x4") out.chassis_type = 3;

    // ── The paint job and its style ──────────────────────────────────────
    if (!info.paint_job.empty()) {
        out.paint_job = info.paint_job;
        const PaintStyle style = classify_paint_job(info.paint_job);
        out.paint_style = style;
        if (style == PaintStyle::TwoTone) out.paint_type = 1;
        else if (style == PaintStyle::Metallic) out.paint_type = 2;
    }

    // ── The cabin variant of the truck ────────────────────────────────────
    if (contains(path, "topline")) {
        out.cabin_type = 2;
    } else if (contains(path, "highline")) {
        if (out.cabin_type < 1) out.cabin_type = 1;
    }

    // ── The rim ───────────────────────────────────────────────────────────
    if (contains(path, "wheel") || contains(path, "rim")) {
        if (contains(path, "chrome")) out.wheel_type = 2;
        else if (contains(path, "alloy") || contains(path, "aluminium")) out.wheel_type = 1;
    }
}

inline Appearance build_appearance(uint8_t cabin_type, uint8_t chassis_type, uint8_t wheel_type,
                            uint8_t paint_type, const std::string& truck_model,
                            const std::string& trailer_model, const std::string& trailer_body_type,
                            const std::vector<std::string>& parts,
                            const std::string& trailer_definition) {
    Appearance app;

    // The definition paths are ALWAYS transmitted - they carry the cabin
    // variant, the chassis, the wheel type and the paint of the remote truck.
    for (const std::string& part : parts) {
        classify_configuration_path(part, app);
    }

    // The trailer: the definition path names the body family right behind
    // "/def/vehicle/trailer/" - that works for EVERY trailer DLC without a
    // table (Krone, Schwarzmuller, Kassbohrer, Koegel, Schmitz, Wielton,
    // TIRSAN, Feldbinder, HS-Schoch, ...).
    for (const std::string& part : parts) {
        const DefinitionPathInfo info = parse_definition_path(part);
        if (!info.valid || info.kind != "trailer") continue;
        if (!info.family.empty()) {
            const TrailerBody family = trailer_family_from_word(info.family);
            if (family != TrailerBody::Unknown) {
                app.trailer_body = family;
                app.has_trailer = true;
            }
        }
        if (!info.brand.empty()) app.trailer_brand = info.brand;
        if (!info.model.empty()) app.trailer_model_id = info.model;
    }

    // The numeric values of the exported .sii are more precise, but they only
    // exist when the export worked (the retail game does not register the
    // export command). A value of zero therefore means "unknown" here and the
    // path keeps its meaning.
    if (cabin_type > 0) app.cabin_type = (cabin_type > 2) ? 2 : cabin_type;
    if (chassis_type > 0) app.chassis_type = (chassis_type > 3) ? 3 : chassis_type;
    if (wheel_type > 0) app.wheel_type = (wheel_type > 3) ? 3 : wheel_type;
    if (paint_type > 0) app.paint_type = (paint_type > 2) ? 2 : paint_type;

    // The kind of the vehicle: a coach is a complete vehicle.
    app.vehicle_kind = classify_vehicle_kind(truck_model);

    // The details of the trailer model (the Krone Profiliner has the ribbed
    // side, the EBI the big rear doors, ...).
    if (!trailer_model.empty()) app.trailer_look = classify_trailer_look(trailer_model);
    if (!trailer_definition.empty()) {
        app.trailer_look |= classify_trailer_look(trailer_definition);
    }

    // The model id of the trailer (the game reports "krone.profiliner").
    if (app.trailer_body == TrailerBody::Unknown) {
        app.trailer_body = classify_trailer_body(trailer_model, trailer_body_type,
                                                 trailer_definition);
    }
    app.has_trailer = app.trailer_body != TrailerBody::Unknown ||
                      !trailer_model.empty() || !trailer_definition.empty();

    // The trailer's own definition path ("/def/vehicle/trailer/curtain_sider/
    // krone/krone.profiliner.sii") names its family as well.
    if (app.trailer_body == TrailerBody::Unknown) {
        for (const std::string& part : parts) {
            const std::string lower = to_lower_ascii(part);
            if (!contains(lower, "/def/vehicle/trailer/")) continue;
            const TrailerBody body = classify_trailer_body(part, std::string());
            if (body != TrailerBody::Unknown) {
                app.trailer_body = body;
                break;
            }
        }
    }
    if (app.trailer_body != TrailerBody::Unknown) app.has_trailer = true;

    for (const std::string& part : parts) {
        classify_accessory(part, app);
    }

    // A few accessories belong to the truck model itself and are therefore not
    // part of the "parts" list: the fifth wheel plate is standard on every
    // tractor unit, and the roof deflector comes with a highline cab.
    const std::string model = to_lower_ascii(truck_model);
    if (contains(model, "highline") || contains(model, "topline")) {
        app.roof_deflector = true;
    }
    if (app.cabin_type >= 2) {
        app.side_fairing = true;
    }
    if (app.chassis_type >= 1) {
        // Every tractor unit above the 4x2 has a coupling plate.
        app.fifth_wheel = true;
    }

    return app;
}

inline int driven_axles(uint8_t chassis_type) {
    switch (chassis_type) {
        case 2:  // 6x4
        case 3:  // 8x4
            return 2;
        case 1:  // 6x2
        case 0:  // 4x2
        default:
            return 1;
    }
}

inline int tag_axles(uint8_t chassis_type) {
    switch (chassis_type) {
        case 1:  // 6x2 - one tag axle
            return 1;
        case 3:  // 8x4 - two tag axles
            return 2;
        default:
            return 0;
    }
}

inline float cab_roof_height(uint8_t cabin_type) {
    switch (cabin_type) {
        case 2:  return 3.95f;   // topline
        case 1:  return 3.70f;   // highline
        default: return 3.42f;   // normal
    }
}

inline float trailer_body_length(TrailerBody body) {
    switch (body) {
        case TrailerBody::CurtainSider: return 13.6f;
        case TrailerBody::Box:          return 13.6f;
        case TrailerBody::Container:    return 13.6f;
        case TrailerBody::CarCarrier:   return 14.5f;
        case TrailerBody::Tipper:       return 12.0f;
        case TrailerBody::Flatbed:      return 13.0f;
        case TrailerBody::Tank:         return 12.5f;
        case TrailerBody::Lowboy:       return 11.5f;
        case TrailerBody::Bus:          return 12.0f;
        default:                        return 13.6f;
    }
}

} // namespace vrm
} // namespace TruckRoad

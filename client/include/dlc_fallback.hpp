#pragma once

/// ─────────────────────────────────────────────────────────────────────────────
///  4-Tier DLC Fallback Resolver for multi-block ETS2/ATS SII exports.
///
///  Guarantees that ANY remote truck, trailer (including multi-trailer
///  `slave_trailer` chains), or 1.54+ decoupled cargo loads cleanly without
///  crashing on clients that do not own the sender's DLCs:
///
///    Tier 1 (Safety-Critical): chassis, cabin, headlights, rear bumper/lights,
///      wheels/tires/rims, paint_job, interior, engine, transmission.
///      NEVER deleted — always substituted with a verified vanilla `def.scs`
///      default (or installed stand-in pack entry).
///
///    Tier 2 (Trailers & Multi-Trailer Chains): owned/freight trailer defs,
///      chassis, bodies, and `slave_trailer` chains. Matched by
///      `(chain_type, body_type, axles, length)` to vanilla `trailer_def.scs.*`
///      or installed stand-in pack; `slave_trailer` links are preserved intact.
///
///    Tier 3 (1.54+ Decoupled Cargo DLC): missing `vehicle_cargo_accessory` /
///      `/def/vehicle/cargo/...` models are substituted with a verified vanilla
///      `def.scs` cargo proxy of matching loading class & bounding volume so
///      trailers never render empty or create ghost collisions.
///
///    Tier 4 (Cosmetics): cabin ornaments, flags, lightbars, bullbars, badges,
///      and DLC hookups. Stripped cleanly with parent `accessories[]`
///      re-indexing and equal-length `slot_name[]` / `slot_hookup[]` pair
///      compaction.
///
///  Header-only and platform-independent so unit tests exercise the exact same
///  pipeline as `VehicleCustomizationSync::stage_definition_file()`.
/// ─────────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <string>
#include <unordered_set>
#include <vector>

#include "sii_sanitize.hpp"
#include "vehicle_appearance.hpp"

namespace TruckRoad {

struct FourTierStats {
    size_t tier1_substituted = 0;
    size_t tier2_substituted = 0;
    size_t tier3_substituted = 0;
    size_t tier4_blocks_stripped = 0;
    size_t tier4_hookups_pruned = 0;
    size_t slave_trailers_preserved = 0;
    bool used_standin_pack = false;
};

struct FourTierResolveResult {
    bool ok = false;
    SiiDefinition definition;
    FourTierStats stats;
    std::string error;
};

namespace detail {

inline bool contains_slave_hint(const std::string& unit_name, const std::string& body) {
    const std::string u = vrm::to_lower_ascii(unit_name);
    const std::string b = vrm::to_lower_ascii(body);
    return u.find("slave") != std::string::npos || b.find("chassis_ca") != std::string::npos;
}

inline std::string infer_truck_make_hint(const std::vector<SiiBlock>& blocks) {
    for (const SiiBlock& b : blocks) {
        const std::string dp = extract_sii_data_path(b.body);
        const std::string lower = vrm::to_lower_ascii(dp);
        if (lower.find("/def/vehicle/truck/") != std::string::npos) {
            return dp;
        }
        if (vrm::to_lower_ascii(b.name).find("/def/vehicle/truck/") != std::string::npos) {
            return b.name;
        }
    }
    return std::string();
}

} // namespace detail

/// Runs the full 4-tier DLC fallback pipeline over a raw untrusted `.sii`
/// string.
///
///  * `is_path_available(const std::string& def_path)` -> true iff installed.
///  * `is_hookup_available(const std::string& hookup_token)` -> true iff safe
///    to keep in `slot_hookup[]`.
///  * `standin_pack_installed`: true when the launcher-generated stand-in mod
///    is present in the game's mod directory.
template <typename PathAvailFn, typename HookupAvailFn>
inline FourTierResolveResult resolve_sii_4tier(
    const std::string& raw_definition,
    const std::string& fallback_block_name,
    PathAvailFn is_path_available,
    HookupAvailFn is_hookup_available,
    bool standin_pack_installed) {

    FourTierResolveResult result;

    // Step 0: Sanitise & parse multi-block SiiNunit structure.
    SiiDefinition clean = sanitize_sii_definition(raw_definition, fallback_block_name);
    if (!clean.ok) {
        result.error = clean.reason;
        return result;
    }

    std::vector<SiiBlock> blocks = clean.blocks;
    const std::string truck_make_hint = detail::infer_truck_make_hint(blocks);

    // Track which unit names belong to slave_trailer blocks (for accurate Tier 2 chassis).
    std::unordered_set<std::string> slave_unit_names;
    for (size_t i = 1; i < blocks.size(); ++i) {
        if (blocks[i].type == "trailer") {
            ++result.stats.slave_trailers_preserved;
            slave_unit_names.insert(blocks[i].name);
        }
    }
    for (const SiiBlock& b : blocks) {
        std::istringstream iss(b.body);
        std::string line;
        while (std::getline(iss, line)) {
            const std::string t = sii::trim_ascii(line);
            if (t.compare(0, 14, "slave_trailer:") == 0) {
                std::string ref = sii::trim_ascii(t.substr(14));
                const size_t sp = ref.find_first_of(" \t#");
                if (sp != std::string::npos) ref.resize(sp);
                if (!ref.empty() && ref != "null") {
                    slave_unit_names.insert(ref);
                }
            }
        }
    }

    // Helper: pick best replacement path for a missing `/def/...` path.
    auto resolve_missing_path = [&](const std::string& path,
                                    const std::string& block_type,
                                    bool is_slave_ctx,
                                    vrm::PartFallbackTier tier) -> std::string {
        // Prefer installed stand-in pack for DLC trailer/truck core parts when available.
        if (standin_pack_installed &&
            (tier == vrm::PartFallbackTier::Tier1SafetyCritical ||
             tier == vrm::PartFallbackTier::Tier2Trailer)) {
            const std::string si = vrm::standin_path_of(path);
            if (!si.empty()) {
                result.stats.used_standin_pack = true;
                return si;
            }
        }
        switch (tier) {
            case vrm::PartFallbackTier::Tier1SafetyCritical:
                return vrm::tier1_vanilla_fallback(path, truck_make_hint);
            case vrm::PartFallbackTier::Tier2Trailer:
                return vrm::tier2_vanilla_trailer_part_fallback(path, is_slave_ctx);
            case vrm::PartFallbackTier::Tier3Cargo:
                return vrm::tier3_vanilla_cargo_proxy(path);
            case vrm::PartFallbackTier::Tier4Cosmetic:
                break;
        }
        (void)block_type;
        return std::string();
    };

    // Pass 1 & Pass 2 (Root block names & `trailer_definition:` tokens).
    for (size_t i = 0; i < blocks.size(); ++i) {
        SiiBlock& b = blocks[i];
        const bool is_slave = (i > 0 && b.type == "trailer") ||
                              slave_unit_names.count(b.name) > 0 ||
                              detail::contains_slave_hint(b.name, b.body);

        // If the block's own name is a `/def/vehicle/...` path and unavailable locally,
        // substitute it without dropping the block.
        if (b.name.compare(0, 13, "/def/vehicle/") == 0 && !is_path_available(b.name)) {
            const vrm::PartFallbackTier tier = vrm::classify_part_tier(b.name, b.type);
            const std::string rep = resolve_missing_path(b.name, b.type, is_slave, tier);
            if (!rep.empty()) {
                b.name = rep;
                if (tier == vrm::PartFallbackTier::Tier2Trailer) ++result.stats.tier2_substituted;
                else ++result.stats.tier1_substituted;
            }
        }

        // Resolve `trailer_definition: trailer_def.<dlc>.*` on trailer blocks.
        const std::string tdef = extract_sii_trailer_definition(b.body);
        if (!tdef.empty()) {
            const std::string standin_def = vrm::standin_definition_name_of(tdef);
            if (!standin_def.empty()) {
                // Verify whether the DLC archive behind this trailer_def is owned.
                // Check via a probe path in that DLC family; if unavailable, replace.
                const std::string lower_tdef = vrm::to_lower_ascii(tdef);
                const std::string dlc_probe =
                    (lower_tdef.compare(0, 12, "trailer_def.") == 0)
                        ? ("/def/vehicle/trailer_defs/" + lower_tdef.substr(12) + ".sii")
                        : std::string();
                if (!dlc_probe.empty() && !is_path_available(dlc_probe)) {
                    // Prefer typed vanilla `trailer_def.scs.*` matching (chain, body, axles, length)
                    // which ALWAYS exists in base `def.scs` (even if stand-in pack is absent).
                    const std::string vanilla_def =
                        vrm::tier2_vanilla_trailer_def_match(tdef, b.body);
                    const std::string replacement =
                        !vanilla_def.empty() ? vanilla_def : standin_def;
                    replace_all_occurrences(b.body, tdef, replacement);
                    ++result.stats.tier2_substituted;
                }
            }
        }
    }

    // Pass 1–4 across every block's `data_path` and quoted `/def/...` references.
    std::unordered_set<std::string> blocks_to_strip;

    for (size_t i = 0; i < blocks.size(); ++i) {
        SiiBlock& b = blocks[i];
        const bool is_slave = slave_unit_names.count(b.name) > 0 ||
                              detail::contains_slave_hint(b.name, b.body);

        // First check whether this entire non-root addon block is a missing Tier 4 cosmetic.
        const std::string dp = extract_sii_data_path(b.body);
        if (i > 0 && !dp.empty() && !is_path_available(dp)) {
            const vrm::PartFallbackTier tier = vrm::classify_part_tier(dp, b.type);
            if (tier == vrm::PartFallbackTier::Tier4Cosmetic) {
                blocks_to_strip.insert(b.name);
                continue;
            }
        }

        // Substitute ALL missing `/def/...` paths inside the block across ALL occurrences.
        const std::vector<std::string> paths = collect_definition_paths(b.body);
        for (const std::string& path : paths) {
            if (is_path_available(path)) continue;
            const vrm::PartFallbackTier tier = vrm::classify_part_tier(path, b.type);
            if (tier == vrm::PartFallbackTier::Tier4Cosmetic) {
                // Single-block legacy definition with inline Tier 4 path or cosmetic reference:
                // if this is an accessory block, mark for stripping; otherwise ignore cosmetic.
                if (i > 0 && b.type != "vehicle" && b.type != "trailer") {
                    blocks_to_strip.insert(b.name);
                }
                continue;
            }
            const std::string replacement = resolve_missing_path(path, b.type, is_slave, tier);
            if (!replacement.empty()) {
                const size_t n = replace_all_occurrences(b.body, "\"" + path + "\"", "\"" + replacement + "\"");
                if (n > 0) {
                    if (tier == vrm::PartFallbackTier::Tier1SafetyCritical) result.stats.tier1_substituted += n;
                    else if (tier == vrm::PartFallbackTier::Tier2Trailer)   result.stats.tier2_substituted += n;
                    else if (tier == vrm::PartFallbackTier::Tier3Cargo)     result.stats.tier3_substituted += n;
                }
            }
        }

        // Tier 4b: Compact paired `slot_name[]` / `slot_hookup[]` on surviving addon blocks.
        if (b.type == "vehicle_addon_accessory" && blocks_to_strip.count(b.name) == 0) {
            result.stats.tier4_hookups_pruned +=
                prune_slot_hookup_pairs(b, is_hookup_available);
        }
    }

    // Remove stripped Tier 4 blocks and contiguously re-index parent `accessories[]`.
    if (!blocks_to_strip.empty()) {
        result.stats.tier4_blocks_stripped =
            remove_accessory_blocks_and_reindex(blocks, blocks_to_strip);
    }

    // Re-serialise and re-validate through the sanitiser to guarantee canonical output.
    const std::string rebuilt = serialize_sii_blocks(blocks);
    SiiDefinition final_def = sanitize_sii_definition(rebuilt, fallback_block_name);
    if (!final_def.ok) {
        result.error = final_def.reason;
        return result;
    }

    result.ok = true;
    result.definition = std::move(final_def);
    return result;
}

} // namespace TruckRoad

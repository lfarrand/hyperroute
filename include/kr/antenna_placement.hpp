// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"
#include "kr/zone_refill_preview.hpp"

#include <optional>

namespace kr {

// All lengths and coordinates in nm. The board is rectangular, in KiCad
// coordinates. Front Z = 0, back Z = -thickness, positive Z towards the lid.
struct AntennaRect {
    std::int64_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

struct AntennaSite {
    exact::Point origin;
    int turns = 0;  // KiCad quarter turns. Reflect local X first on the back.
    bool back = false;
    friend auto operator<=>(const AntennaSite&, const AntennaSite&) = default;
};

enum class AntennaPolicy {
    AllLayerCopperVoid,
    SingleLayerClearance,
    PatchSolidGroundRequired,
    SlotGroundAperture
};
enum class AntennaMount { Anywhere, Edge, CentreEdge, Corner };
enum class AntennaPart { Printed, Ceramic, StampedPifa, Fpc, Lds, CoaxLaunch };

struct PlacementAntennaVolume {
    std::string object;  // component, wall, battery, contact, cable or other solid
    AntennaRect xy;
    std::int64_t bottom = 0, top = 0;
};

struct AntennaSpring {
    std::string contact, required_finish, actual_finish;
    std::int64_t free_height = 0, installed_height = 0, tolerance = 0;
    std::int64_t min_compression = 0, max_compression = 0;
};

struct AntennaLayerArea {
    std::string layer;  // front-view copper name, reversed on the back
    AntennaRect area;
    bool ground = false;
};

struct AntennaContact {
    std::string uuid, net, layer;  // specific feed, radiator or short, never a net-wide waiver
};

struct AntennaConstraint {
    std::string reference;
    std::optional<AntennaPart> part;
    std::optional<AntennaPolicy> policy;
    std::optional<AntennaMount> mount;
    AntennaRect element;  // local -Y faces the edge, +Y points into the board
    int turns_mask = 0;   // bit n permits n quarter turns
    bool allow_back = false;
    std::int64_t max_overhang = -1, max_setback = -1, lateral_tolerance = -1;
    std::int64_t height = -1, side_gap = -1, vertical_gap = -1;

    // Single-layer clearance uses the mounting face. A patch needs ground
    // throughout element + margin. A slot needs a ground frame of width
    // margin around its aperture on the reference layer.
    std::string reference_layer, ground_net;
    std::int64_t margin = -1;
    std::optional<exact::Point> return_point;  // local point in the connected fill
    std::optional<AntennaRect> counterpoise;   // required width X, length Y
    std::vector<AntennaLayerArea> areas;       // additional local rectangular tiles
    std::vector<AntennaContact> contacts;
    std::optional<AntennaSpring> spring;
};

struct AntennaScene {
    AntennaRect board;
    std::int64_t thickness = 0;
    std::vector<PlacementAntennaVolume> obstacles;  // world-space envelopes, excluding this part
};

struct AntennaViolation {
    std::string rule, object, layer;
    // Intrusion and ground gaps measure the deepest penetration from the
    // nearest boundary of the specified rectangle, rounded up to 1 nm.
    // Discrete constraints (e.g. wrong finish) have no distance.
    std::optional<std::int64_t> deficit_nm;
    friend auto operator<=>(const AntennaViolation&, const AntennaViolation&) = default;
};

struct AntennaPlacementReport {
    std::string reference;
    std::vector<AntennaViolation> violations;
    std::string rule_areas;  // KiCad 10 board-level (zone ... (keepout ...)) blocks
    bool passed() const { return violations.empty(); }
    std::string json() const;
};

// Strict schema_version 1. Invalid or incomplete inputs throw invalid_argument.
// These checks assess geometry only. No RF performance or compliance verdict.
AntennaConstraint parse_antenna_constraint(std::string_view json);

class AntennaPlacementChecker {
public:
    explicit AntennaPlacementChecker(AntennaConstraint constraint);
    AntennaPlacementReport check(const KiCadPcb&, const AntennaScene&, AntennaSite) const;
    // Exhaust both faces and all four rotations at each supplied origin.
    std::vector<AntennaSite> legal_sites(const KiCadPcb&, const AntennaScene&,
                                         const std::vector<exact::Point>& origins) const;
    // Reserve on a copy. Return after two refills (if pours exist), a geometric
    // audit, and comparison of KiCad DRC and opens with the original.
    std::string reserve(ZoneRefillInput, const AntennaScene&, AntennaSite,
                        const ZoneRefillRunner& = kicad_zone_runner()) const;

private:
    AntennaConstraint rule_;
};

}  // namespace kr

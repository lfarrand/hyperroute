// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "kr/em3d_contract.hpp"

namespace kr {

namespace detail {
struct DiscreteAntennaPoint {
    std::int64_t x = 0, y = 0, z = 0;
    bool operator==(const DiscreteAntennaPoint&) const = default;
};
struct DiscreteAntennaVolume {
    DiscreteAntennaPoint low, high;
};
struct DiscreteAntennaChip {
    enum class Site { Unknown, Corner, Edge } site = Site::Unknown;
    std::int64_t reference_x_nm = 0, reference_y_nm = 0;
    std::int64_t ground_x_nm = 0, ground_y_nm = 0;  // Along the same axes as the reference.
    DiscreteAntennaVolume keepout_nm;
};
}  // namespace detail

// Installed drawing coordinates in nm. X right, Y down, Z above the board.
// Supply drawing and measured land centres in this same frame, after placement.
struct DiscreteAntenna {
    using Nm = std::int64_t;
    using Point = detail::DiscreteAntennaPoint;
    using Volume = detail::DiscreteAntennaVolume;
    struct Spring {
        Nm min_compressed_nm = 0, nominal_gap_nm = 0, max_working_nm = 0;
        Nm gap_tolerance_nm = 0;  // Entire stack-up interval must be usable.
        enum class Finish { Unknown, Gold, Enig, Other } finish = Finish::Unknown;
    };
    enum class Role { Anchor, Feed, Return, Short, Tuning, Ground };
    struct Land {
        std::string reference, number, layer, net;
        Role role = Role::Anchor;  // An anchor is floating. A Short is the PIFA return.
        Point drawing_nm, installed_nm;
        std::optional<Spring> spring;
    };

    using Chip = detail::DiscreteAntennaChip;
    struct StampedPifa {};
    struct Cable {
        // The feed and return lands are the coax centre and shield at the board.
        std::string variant, required_mate, installed_mate;
        Nm min_bend_nm = 0, installed_bend_nm = 0;
        Volume corridor_nm;  // Reserved from the launch to the radiator.
    };
    struct Flex {
        Cable coax;
        std::string surface, adhesive;
        enum class Substrate { Unknown, Abs, Polycarbonate, Glass } substrate = Substrate::Unknown;
        Nm peel_offset_nm = 0;  // Arc length from the surface datum.
    };
    struct Lds {
        Volume wall_interior_nm;  // Free space bounded by the enclosure walls.
        Nm clearance_nm = 0;
    };
    struct External {
        Cable coax;
        enum class Form { Whip, LeftHelix, RightHelix } form = Form::Whip;
    };

    std::string part_variant, host_drawing, board_sha256, datasheet, return_net;
    std::string orientation;  // Drawing view, rotation and handedness.
    Nm position_tolerance_nm = 0;
    Volume body_nm;  // Collision envelope or LDS carrier shell, never assumed solid.
    std::vector<Land> lands;
    std::vector<Volume> obstacles_nm;  // Foreign components or forbidden routing volumes.
    std::variant<Chip, StampedPifa, Flex, Lds, External> mounting{Chip{}};

    // Optional source of explicit solids. Without it the interior is unknown.
    std::string solid_model;
    struct Evidence {
        std::string source, installation_sha256;
    };
    Evidence one_port, embedded_pattern;  // Independent, host-specific measurement references.
};

struct DiscreteAntennaAssembly {
    enum class Status { Invalid, Unassessed, Assessed };
    Status status = Status::Unassessed;
    std::string installation_sha256;
    std::vector<std::string> errors, missing, warnings;
    bool matching_available = false, pattern_available = false;
    // Only mechanically valid installations produce a scene. Boxes are named
    // constraints, not an assignment of conductor or dielectric material.
    struct SceneBox {
        std::string purpose;
        DiscreteAntenna::Volume bounds_nm;
    };
    std::vector<SceneBox> boxes;
    std::optional<Em3dCutout> cutout;
    std::string json;
};

class DiscreteAntennaAssembler {
public:
    static DiscreteAntennaAssembly assemble(const DiscreteAntenna& antenna);
    // Read the installation and evidence. Reassemble to recompute all derived
    // data. Throws std::invalid_argument on a malformed or unsupported record.
    static DiscreteAntenna from_json(std::string_view json);
};

}  // namespace kr

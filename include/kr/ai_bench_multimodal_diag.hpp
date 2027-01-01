// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_autofix_studio_bridge.hpp"
#include "kr/board.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::bench_diag {

struct Fiducial {
    Vec2 pixel, mm;
};
enum class RegistrationStatus { Misaligned, Aligned };

struct Registration {
    RegistrationStatus status = RegistrationStatus::Misaligned;
    // Infinite when no unique, finite fit exists. A rejected fit never projects.
    double rms_residual_mm = std::numeric_limits<double>::infinity();
    double max_residual_mm = std::numeric_limits<double>::infinity();
    std::vector<double> residuals_mm;
    std::optional<Vec2> project(Vec2 pixel) const;

  private:
    friend Registration register_image(std::span<const Fiducial>, double);
    std::array<double, 9> h_{};
};

Registration register_image(std::span<const Fiducial>, double max_allowed_residual_mm = 0.5);

enum class Role { Other, Ldo, Inductor, Shunt, Passive, Polarized };

struct Part {
    std::string ref, symbol, sheet;
    Role role = Role::Other;
    std::optional<double> rating_c;
    // Optional physical package outline in placed Board units (um).
    std::optional<Shape> body_um;
    int layer = 0;
};

// Immutable design revision. fixed_wires contains the traced paths, ordered
// from the probe launch. Each Part must also exist on the board by pad ref.
struct Design {
    const Board& board;
    std::span<const Part> parts;
    std::string sha256; // GhostDesign::sha256() when preparing a GhostEdit
};

enum class Kind {
    HotLdo,
    HotInductor,
    HotShunt,
    HotCopper,
    HotPart,
    Bridge,
    Tombstone,
    Reversed,
    Missing,
    Ringing,
    Overshoot,
    Impedance,
    ReturnGap,
    Field
};

struct Defect {
    Kind kind;
    Box pixels;
};

enum class Format { Thermal, Optical, Scope, TdrTime, TdrDistance, NearField };

// Scope/TDR: time_s (round trip for TDR) or distance_mm, voltage_v or z_ohm.
// NearField: x_mm, y_mm, field_dbuv_m, freq_mhz.
struct Sample {
    double x, y, field_dbuv_m = 0, freq_mhz = 0;
};

// Strict numeric CSV with a header. Throws invalid_argument on malformed input.
std::vector<Sample> parse_csv(Format, std::string_view);

struct Capture {
    Format format = Format::Thermal;
    int layer = 0;
    double tolerance_mm = 0.1;
    std::span<const Fiducial> fiducials{};
    double max_allowed_residual_mm = 0.5;
    std::size_t width = 0, height = 0;
    std::span<const std::uint8_t> rgba{}; // optional original image for the local worker
    std::span<const double> thermal{};    // row-major radiometry or linear colorbar indices
    double c_per_unit = 1, offset_c = 0, ambient_c = 25, min_delta_c = 25;
    std::span<const Defect> defects{};
    double max_bridge_gap_mm = 0.5;
    std::span<const Sample> samples{};
    std::size_t wire = 0;         // Board::fixed_wires index for scope or TDR
    double probe_distance_mm = 0; // scope probe along path
    double low_v = 0, high_v = 3.3, min_overshoot_percent = 5;
    double eps_eff = 4, nominal_ohm = 50, min_deviation_ohm = 5;
    std::optional<std::size_t> reference_plane; // Board::planes index for TDR
    double min_field_dbuv_m = 40;
    Vec2 probe_offset_mm{};
    double probe_angle_deg = 0, tdr_rise_ps = 20;
};

enum class Feature { Pad, Package, Wire, Pour };

struct Target {
    Feature feature;
    std::size_t index; // Board pad, Design part, fixed wire or plane
    int layer;
    std::string ref, pin, symbol, sheet, net;
};

struct Finding {
    Kind kind;
    Vec2 mm;
    Target target;
    std::optional<Target> other; // second end of a bridge
    std::optional<double> peak_c, delta_T_c, margin_c;
    std::size_t region_pixels = 0;
    std::optional<double> overshoot_percent, rise_time_s, frequency_hz;
    std::optional<double> distance_mm, z_ohm, field_dbuv_m;
    bool corroborated = false;
    std::optional<Vec2> pixel{};
};

// No model-generated prose, edits or object identifiers reach the preview.
// nullopt indicates an unavailable sandbox, model or vision projector.
struct Claim {
    Kind kind;
    Vec2 mm;
    std::string ref, net;
    int layer;
};

using LocalCritique = std::function<std::optional<std::vector<Claim>>(const Capture&, const Registration&,
                                                                      std::span<const Finding>)>;
enum class FallbackMode { DeterministicGeometryPhysics, CorroboratedByLocalVision };

struct Eco {
    ai_autofix_studio::Request request;
    ai_autofix_studio::Patch patch;
    // Item 815 takes a complete replacement document, never JSON instructions.
    // Instantiate with kr::GhostEdit when the editor has prepared that copy.
    bool schematic = false;

    template <class Edit> Edit ghost_edit(std::string replacement) const {
        using Domain = decltype(Edit::domain);
        return {schematic ? Domain::Schematic : Domain::Copper, patch.base_sha256, std::move(replacement)};
    }

    // The trusted host applies operations only to a private copy and reports
    // the original target in its baseline verification. No implicit approval.
    std::unique_ptr<ai_autofix_studio::AutoFix> preview(ai_autofix_studio::Callbacks host) const;
};

struct Diagnosis {
    std::optional<Registration> registration;
    std::vector<Finding> findings;
    std::vector<Eco> proposals; // one unapproved Rev B proposal per finding
    FallbackMode fallback_mode = FallbackMode::DeterministicGeometryPhysics;
    std::size_t rejected_ungrounded_vlm_claims = 0;
};

// Invalid capture metadata throws invalid_argument. Misalignment returns the
// rejected registration with no findings and never invokes the worker.
Diagnosis diagnose(const Design&, const Capture&, const LocalCritique& local = {});

} // namespace kr::bench_diag

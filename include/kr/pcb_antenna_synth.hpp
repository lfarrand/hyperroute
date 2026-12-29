// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "kr/em3d_contract.hpp"

namespace kr {

enum class PcbAntennaKind {
    Ifa, Mifa, Pifa, Monopole, MeanderedMonopole, Dipole, Slot, DifferentialLoop,
    BranchedIfa, CoupledMonopole, Disc, Bowtie, Vivaldi
};
enum class AntennaMatchLayout { Pi0402, Pi0201, T0402, T0201 };

struct PcbAntennaBand {
    std::int64_t low_hz, high_hz;
    bool operator==(const PcbAntennaBand&) const = default;
};

// Homogeneous laminate, equal copper foils and equal dielectric plies.
// All dimensions are integer nm. Zero mask thickness means bare copper.
struct PcbAntennaSpec {
    PcbAntennaKind kind = PcbAntennaKind::Ifa;
    std::vector<PcbAntennaBand> bands{{2400000000, 2483500000}};
    int layers = 2;
    std::int64_t board_nm = 0, copper_nm = 35000;
    double dk = 0, loss_tangent = 0;
    std::int64_t mask_nm = 0;
    double mask_dk = 0;
    bool open_mask = false;
    AntennaMatchLayout match = AntennaMatchLayout::Pi0402;
    std::int64_t trace_nm = 500000, spacing_nm = 250000;
    std::int64_t feed_short_pitch_nm = 2500000;
    std::int64_t ground_width_nm = 31000000, ground_depth_nm = 45000000;
    // Optional extension of the last open arm, e.g. a trim coupon.
    std::int64_t tab_nm = 0;
    // Requested *whole antenna*, including counterpoise. Both zero uses the
    // generated envelope. A smaller request screens feasibility without scaling.
    std::int64_t box_width_nm = 0, box_depth_nm = 0;
    bool operator==(const PcbAntennaSpec&) const = default;
};

struct AntennaScreen {
    std::int64_t quarter_wave_nm;
    double ka, chu_q_min, fractional_bandwidth;
    bool bandwidth_warning;
};

struct PcbAntenna {
    static constexpr std::string_view verification =
        "initial_analytical_geometry_requires_full_wave_verification";
    double effective_dk = 0;
    std::int64_t input_width_nm = 0;  // 50-ohm line seed, zero for balanced ports.
    std::vector<AntennaScreen> screens;
    std::vector<std::string> warnings;
    std::string kicad_mod;  // Library footprint, origin at the feed.
    std::string coupon;     // Standalone .kicad_pcb with net assignments and finite ground.
    Em3dCutout cutout;      // For export_em3d_cutout(coupon, cutout).
};

class PcbAntennaSynthesizer {
public:
    // Throws std::invalid_argument for unsupported stacks, bands or geometry.
    static PcbAntenna synthesize(const PcbAntennaSpec&);
    // Read the editable property for regeneration.
    static PcbAntennaSpec parameters(std::string_view kicad_mod);
    // Check copper, voids, ties and terminals against the metadata after
    // saving the library footprint or refilling the standalone coupon.
    static void verify(std::string_view footprint_or_coupon);
};

}  // namespace kr

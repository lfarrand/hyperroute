// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_multiport_tdr.hpp"

namespace kr {

// Coordinates are in micrometres, on the native KiCad axes. A strip is a
// transverse coordinate, not an index. Both terminals must touch every strip.
struct FdtdLaunch {
    std::string signal_net, signal_layer, return_net, return_layer;
    FdtdDirection direction;
    double plane_um;
    std::vector<double> strips_um;
    double z0 = 50;
};

struct FdtdRegion {
    FieldMeshRequest mesh; // Set crop, feed pad and refill source. Launches supply the return nets.
    double top_um = 0, bottom_um = 0; // Full board thickness, before the air margin.
    bool stackup_confirmed = false;
    std::vector<FdtdLaunch> launches;
};

struct FdtdSweep {
    FdtdBand band{};
    std::vector<double> hz;
    double pulse_sigma_hz = 0, isolation_floor = 0;
    std::size_t steps = 0, cpml = 0, workers = 1;
    FdtdOptions options;
    bool disable_gpu = true;
};

struct FdtdExtraction {
    FdtdNetwork network;
    std::string provenance;
    // Supply an independently solved straight line with the same reference impedances and sweep.
    void write_snp(const std::filesystem::path&, const FdtdExtraction& straight) const;
};

FdtdExtraction extract_fdtd_discontinuity(std::string_view board, const FdtdRegion&, const FdtdSweep&);

// Offline CLI entry. The JSON specification identifies the straight control board.
void fdtd_extract_files(const std::string& board, const std::string& spec, const std::filesystem::path& output);

}  // namespace kr

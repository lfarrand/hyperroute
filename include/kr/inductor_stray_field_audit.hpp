// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/board.hpp"
#include "kr/inductor_stray_nearfield.hpp"

namespace kr {

struct InductorPickup {
    double signed_mutual_h, voltage_v;
    bool from_cutout;
};

// Supply L_H[victim][source] for the nominal port order if a 3D solve is available.
// Otherwise use the reference loop 1 mm from the part. Reverse the loop only once.
std::optional<InductorPickup> screen_inductor_pickup(InductorConstruction build, double slew_a_per_s,
                                                    bool reverse_loop,
                                                    std::optional<double> cutout_mutual_h = {});

// Select one ground or supply plane below the spiral. Use the same board frame
// for both inputs. A partial overlap gives no estimate.
std::optional<SpiralAudit> audit_spiral_plane(Box footprint_um, const Plane& plane);

struct RegisteredProbeScan {
    ProbeRegistration registration;
    ScanComparison comparison;

    std::string_view scope() const {
        return comparison.absolute ? "absolute Bz magnitude" : "relative localization only";
    }
};

// Read the registration record and CSV rows from one local buffer.
// A calibrated I/Q scan permits a magnitude residual in microteslas.
std::optional<RegisteredProbeScan> import_nearfield_scan(std::string_view table, const EmFieldBundle& bundle,
                                                        std::string_view plane_id, const EmFieldKey& key);

}  // namespace kr

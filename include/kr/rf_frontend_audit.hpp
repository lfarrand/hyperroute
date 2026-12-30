// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <optional>
#include <string>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr {

// Each directed edge is characterised for its selected states and frequency.
// Ports are board pad UUIDs. A paired port has a differential impedance.
struct RfTerminal {
    std::string pad, mate;
    auto operator<=>(const RfTerminal&) const = default;
};

enum class RfStageKind {
    Microstrip, Cpwg, Series, Balun, Switch, Diplexer, Triplexer, Saw, Baw, LowPass, Pa, Lna
};

struct RfStage {
    std::string id;
    RfStageKind kind = RfStageKind::Microstrip;
    RfTerminal in, out;
    std::vector<std::string> states;  // Empty means shared by all branches.
    std::optional<double> input_ohm, output_ohm;
    // Matched power gain (20 log10 |S21|), noise figure and input intercept.
    // Include shunts in the characterised feed. Supply passive NF explicitly.
    std::optional<double> gain_db, nf_db, iip3_dbm;
    std::optional<double> isolation_db;  // Worst case to any other throw or band.
    std::optional<double> blocker_gain_db;  // Transfer at the specified blocker frequency.
    std::string ground_pad;                 // Exposed pad or nearest return pad.
    std::vector<std::string> tracks, mate_tracks;  // Segment UUIDs in signal order.
    struct Shunt {
        std::string signal_pad, ground_pad;
        bool mate = false;
    };
    std::vector<Shunt> shunts;
};

struct RfBranch {
    std::string state;
    RfTerminal source, sink;
    double frequency_hz = 0;
    bool transmit = false;
    struct Blocker { double frequency_hz, input_dbm; };
    std::optional<Blocker> blocker = std::nullopt;
};

struct RfGround {
    std::string net, surface, plane;
    double effective_er = 0;
    bool high_isolation = false;
};

struct RfFrontend {
    RfGround ground;
    std::vector<RfStage> stages;
    std::vector<RfBranch> branches;
    double max_step_ohm = 5, min_isolation_db = 25;
    double max_stub_um = 0, max_ground_via_um = 500, min_filter_separation_um = 500;
    double max_skew_um = 200, max_phase_deg = 5, fence_reach_um = 1000;
};

struct RfFinding {
    std::string code, object;
    bool unassessed = false;
    std::optional<double> measured, limit;
};

struct RfBranchBudget {
    std::string state;
    double frequency_hz = 0;
    bool transmit = false;
    std::vector<std::string> path;
    std::optional<double> blocker_hz, first_lna_blocker_dbm;
    std::optional<double> gain_db, nf_total_db, iip3_dbm;
    std::optional<double> tx_loss_db;  // Sum of passive insertion losses, excluding PA/LNA.
    std::vector<RfFinding> findings;
};

struct RfFrontendReport {
    std::vector<RfBranchBudget> branches;
    bool passed() const;
    std::string json() const;
};

class RfFrontendAuditor {
public:
    static RfFrontendReport audit(const KiCadPcb&, const RfFrontend&);
};

struct ShieldCan {
    RfGround ground;
    Box frame_um;  // Axis-aligned mounting centreline, board X/Y.
    double via_reach_um = 0, height_um = 0, cavity_er = 1;
    std::optional<bool> mask_open;  // Evidence for the complete solder frame.
    struct Band { std::string id; double low_hz, high_hz; };
    std::vector<Band> bands;
    unsigned harmonics = 3;  // Include orders 1 through this value.
    struct Notch {
        std::string id;
        double width_um, height_um;
        double feed_width_um, feed_height_um;  // Include coplanar gaps and mask.
        double side_clearance_um, ceiling_clearance_um;
        bool shielded = false;
    };
    std::vector<Notch> notches;
};

enum class CavityFamily { TE, TM };

struct CavityHit {
    CavityFamily family;
    unsigned m, n, p;  // X, Y, height. TE/TM relative to X.
    double frequency_hz;
    std::string band;
    unsigned harmonic;
};

struct ShieldCanReport {
    double pitch_limit_um = 0, max_pitch_um = 0, aperture_limit_um = 0;
    std::vector<CavityHit> hits;
    std::vector<RfFinding> findings;
    bool passed() const { return findings.empty(); }
    std::string json() const;
};

class ShieldCanAuditor {
public:
    static ShieldCanReport audit(const KiCadPcb&, const ShieldCan&);
};

}  // namespace kr

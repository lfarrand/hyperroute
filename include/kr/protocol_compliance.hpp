// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// Item 652. Offline engineering screens only. All delays are ps and all
// thresholds are mV. Zero is measured zero. An empty optional is unknown.
struct ProtocolSource {
    std::string revision, table;
};

struct ProtocolPath {
    std::string name;  // Pin-to-pin path or xSignal id.
    std::optional<double> pcb_ps, package_ps, via_ps;  // Include both packages.
};

// One row per minimum slew. Select the last applicable row, without
// extrapolating below the lowest characterised data OR reference slew.
struct SlewDerating {
    std::optional<double> min_mv_per_ps, setup_ps, hold_ps;  // Signed additions to the base requirements.
};

struct ReceiverTiming {
    ProtocolSource source;  // Receiver timing and slew table, including speed bin.
    std::optional<double> setup_ps, hold_ps, min_eye_mv;
    std::vector<SlewDerating> derating;
};

// Extracted launch-relative crossings at the characterised threshold, before
// adding the path delays. Supply a separate capture for each ODT/PVT state.
struct ProtocolEye {
    ProtocolPath data;
    std::optional<double> open_ps, close_ps, slew_mv_per_ps;
    std::optional<double> low_mv, high_mv, threshold_mv;
};

struct ProtocolCapture {
    ReceiverTiming receiver;
    ProtocolPath reference;  // DQS on read/write, CK on CA.
    std::optional<double> sample_ps, reference_slew_mv_per_ps;
    std::vector<ProtocolEye> eyes;  // DQ0..7 in bit order, or one or more CA signals.
};

struct DdrState {
    std::string id, odt;
    std::optional<double> vref_dq_mv;
};

// Each row is one rank and PVT corner at one declared sweep state. Bind the
// captured termination explicitly so a swapped or missing model cannot pass.
struct DdrObservation {
    std::string rank, corner, state, measured_odt;
    ProtocolCapture read, write, ca;  // Controller receives reads. Memory receives writes and CA.
    ProtocolSource leveling_source;
    std::optional<double> min_dqs_ck_ps, max_dqs_ck_ps;
    std::optional<double> switching_outputs, ssn_ps_per_output, ssn_mv_per_output;
};

struct DdrLane {
    std::string name;
    std::vector<std::string> ranks, corners;
    std::vector<DdrState> states;
    // Explicit legal sampling offsets. A fixed, untrained interface declares {0}.
    // A write tap also shifts DQS against CK at each fly-by destination.
    std::vector<double> read_taps_ps, write_taps_ps;
    std::vector<DdrObservation> observations;
};

struct ChannelPoint {
    double ghz = 0;
    // Positive loss magnitudes (-20 log10 |Sdd21| and -20 log10 |Sdd11|).
    std::optional<double> insertion_db, return_db;
};

struct ChannelMask {
    ProtocolSource source;
    // Required measurement frequencies. Linear in dB except where the
    // named receiver mask supplies its own return-loss equation.
    std::vector<ChannelPoint> knots;
    std::optional<double> skew_ps, impedance_ohm, tolerance_ohm, stub_mm;
    std::optional<double> crosstalk_db, min_com_db;
    std::string return_model = "linear";
    ProtocolSource return_source = {};  // Required for a named receiver mask.
};

// Use the same A, B, C order for the wires and both axes of each matrix.
// Supply a field extraction that includes the common return.
using TrioMatrix = std::array<std::array<double, 3>, 3>;
struct TrioWire {
    std::string name;
    double length_mm = 0, package_ps = 0;
};
struct CphyTrio {
    // Table PC1. A channel mask can set tighter limits.
    static constexpr double max_skew_ps = 2, target_ohm = 100, tolerance_ohm = 10;
    static constexpr double min_intra_gap_w = 2.5, min_inter_gap_w = 5;

    std::array<TrioWire, 3> wires{};
    TrioMatrix l_ph_mm{}, c_pf_mm{};
    double intra_gap_w = -1, inter_gap_w = -1;  // Minimum edge gaps in trace widths. A negative value is unknown.
    std::optional<bool> continuous_return;
};

struct ChannelMeasurement {
    std::string name;
    std::vector<ChannelPoint> samples;
    std::optional<double> signed_skew_ps, impedance_ohm, stub_mm;
    std::optional<double> crosstalk_db, com_db;  // Signed coupling dB and measured COM.
    std::string return_plane = {};  // USB4 Gen3 requires TP3' at 42.5 ohm single ended.
    std::optional<CphyTrio> trio = {};  // Required for C-PHY. Replaces scalar skew and impedance.
};

struct XSignalSpec;
struct XSignalMeasurement;
struct DiffPairInspectReport;

// The xSignal specification supplies explicit package delays. An audit can
// otherwise encode an unknown pin delay as zero. Unresolved paths stay empty.
ProtocolPath protocol_path(const XSignalSpec& spec, const XSignalMeasurement& measurement);
// Import signed skew and the impedance extreme furthest from the target.
// Supply loss, stub, coupling and any required COM measurements separately.
ChannelMeasurement protocol_channel(const ChannelMask& mask, const DiffPairInspectReport& pair);

struct ProtocolComplianceKit {
    int schema_version = 1;
    std::string protocol, standard_revision, kit_revision;
    std::vector<DdrLane> lanes;
    ChannelMask mask;
    std::vector<ChannelMeasurement> channels;
};

// DDR templates deliberately contain no invented controller or DRAM timings.
// Board allocations in the serial catalogue are documented in Table PC1.
std::vector<ProtocolComplianceKit> protocol_compliance_kits();
std::string format_protocol_kit_json(const ProtocolComplianceKit& kit);
ProtocolComplianceKit parse_protocol_kit_json(std::string_view json);  // Throws invalid_argument on bad schema.

struct ProtocolCheck {
    std::string rank, corner, signal, constraint, unit;
    ProtocolSource source;
    std::optional<double> actual, limit, margin;  // Nonnegative margin is in bounds.
    std::string status, reason;
    std::optional<double> ghz = {};
    std::string comparison = {};
};

struct ProtocolWindow {
    std::string lane, direction, state, status;
    std::string odt;
    std::optional<double> vref_dq_mv;
    std::optional<double> min_ps, max_ps, selected_ps;
    std::vector<double> passing_taps_ps;
    std::vector<ProtocolCheck> checks;
    // Index into checks. Never compare margins of different dimensions.
    std::optional<std::size_t> worst_timing, worst_bit, worst_voltage;
};

struct ProtocolComplianceReport {
    std::string protocol, standard_revision, kit_revision, status;
    std::vector<ProtocolWindow> windows;
    std::vector<ProtocolCheck> channel_checks;
    std::vector<std::string> issues;
    int schema_version = 1;
    std::string assessment = "engineering_screen";
};

ProtocolComplianceReport check_protocol_kit(const ProtocolComplianceKit& kit);
std::string format_protocol_report_json(const ProtocolComplianceReport& report);
std::string format_protocol_report_html(const ProtocolComplianceReport& report);

}  // namespace kr

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <array>
#include <complex>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct KiCadPcb;
struct StackupEstimate;
struct XSignalMeasurement;
struct TdrPoint {
    double x_mm, y_mm;
    std::string layer, object_uuid;
};
struct TdrEdge {
    enum class Shape { Gaussian, RaisedCosine } shape;
    enum class Levels { TenNinety, TwentyEighty } levels;
    double rise_ps;
};
struct TdrNetworkPoint {
    double ghz;
    std::complex<double> s11, s21, s12, s22;
};
struct TdrSection {
    // Local discontinuity at start, followed by an optional uniform line.
    TdrPoint start;
    double length_mm, ps_mm, z_ohm;
    double shunt_pf = 0, series_nh = 0, open_stub_ps = 0, attenuation_db = 0;
    // Absent means no fixture. A declared but empty or malformed one fails closed.
    std::optional<std::vector<TdrNetworkPoint>> fixture{};
    double component_ps = 0;  // Matched transit time with no additional board length.
    std::optional<TdrPoint> trace_end{};  // Actual copper endpoint, independent of pad center.
};
TdrSection tdr_trace(TdrPoint start, double length_mm, const StackupEstimate& estimate);
// Full Touchstone 1.x RI, GHz, reference per physical port. s4p order
// input +/-, output +/- with matched common mode. Returns empty on error.
std::vector<TdrNetworkPoint> tdr_fixture(std::string_view bytes, bool differential, double modal_ohm);
struct TdrRoute {
    std::vector<TdrSection> sections;
    TdrPoint end;
    double reference_ohm, load_ohm;
    std::optional<double> velocity_uncertainty_fraction;
};
struct TdrCapture {
    // Calibrated local CSV, reference plane offset subtracted from capture time.
    // Headers: time_ps,z_ohm or ghz,s11_re,s11_im (must include DC).
    std::string_view csv;
    double plane_offset_ps;
};
struct TdrLocation {
    TdrPoint point;
    double distance_mm, resolution_mm, velocity_error_mm;
};
struct TdrSample {
    double time_ps, synthetic_ohm;
    std::optional<double> measured_ohm;
    std::optional<TdrLocation> location;
};
struct TdrProfile {
    std::string status = "unassessed";
    TdrEdge edge{};
    double rise_10_90_ps = 0;
    std::vector<TdrSample> samples;
};
TdrProfile profile_tdr(const TdrRoute&, TdrEdge, std::optional<TdrCapture> capture = {});
TdrProfile profile_tdr(const XSignalMeasurement&, const TdrRoute&, TdrEdge,
                       std::optional<TdrCapture> capture = {});
std::optional<TdrLocation> locate_echo(const TdrRoute&, double echo_ps, double rise_ps);
// The CLI and the native inspector use the same read-only snapshot.
// Keep the unsplit copper and the electrical time axis for in-memory probes.
// A slot is a fractional interval along this directed trace.
struct TdrTrace {
    TdrPoint from, to;
    double width_um, pair_gap_um, begin_ps, end_ps;
    std::optional<std::array<double, 2>> slot{};
};
struct TdrInspector {
    std::string name;
    bool differential;
    double reference_ohm, velocity_uncertainty_fraction, plane_offset_ps;
    TdrProfile profile;
    std::vector<TdrTrace> traces{};
    std::vector<std::string> signal_nets{};
};
TdrInspector inspect_tdr(const KiCadPcb&, const std::filesystem::path& request,
                         const std::filesystem::path& xsignals = {});
std::string tdr_json(const TdrInspector&);
} // namespace kr

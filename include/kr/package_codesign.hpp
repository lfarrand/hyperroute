// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::package {

// All positions are assembly mm, right handed, +Z towards the mold cap.
// Resolve translations and mirrored die placements before supplying the table.
struct Point {
    double x = 0, y = 0, z = 0;
};

enum class Kind { pad, finger, c4, microbump, tsv, rdl, ball, pcb, receiver };
enum class Role { signal, positive, negative, power, ground, nc };

struct Terminal {
    std::string id, net, next;  // Globally qualified pin IDs. Empty next means open or endpoint.
    Kind kind = Kind::pad;
    Role role = Role::signal;
    Point position;
    std::string reference, interface_name, buffer;  // Return net, e.g. UCIe/BoW/HBM/SerDes, I/O model ID.
};

// Strict whitespace table, one row per terminal. First line: "assembly_mm_z_up".
// id kind role net next x y z reference interface buffer (- for absent strings).
// Kind and role are the lower-case enum spellings. Invalid tables throw invalid_argument.
std::vector<Terminal> read_terminals(std::string_view table);

enum class Metal { gold, copper, aluminum };
struct Bond {
    std::string pad;  // Must link directly to a finger.
    Metal metal = Metal::gold;
    int points = 4;
    double diameter_mm = 0.025, peak_mm = 0.2, sweep_mm = 0;
};

struct Bump {
    std::string id, array;
    double diameter_mm = 0, current_a = 0, temperature_c = 25;
};

struct Trace {
    std::string from, layer;  // Straight from this node to its next. Use RDL nodes for bends.
    double width_mm = 0;
};

struct Rules {
    std::string foundry, osat;  // Rule set IDs. An empty ID is reported as a limitation.
    double mold_top_mm = 1, mold_gap_mm = 0.05, wire_gap_mm = 0.025;
    double max_span_mm = 4, min_bend_deg = 60;
    double pitch_mm = 0.1, width_mm = 0.01, space_mm = 0.01;
    // Black equal-lifetime density at 25 C, Blech j*length and effective solder height.
    double density_a_mm2 = 50, activation_ev = 0.7, exponent = 2;
    double blech_a_mm = 5, height_mm = 0.08;
};

struct Bundle {
    std::vector<std::string> pads;
    double max_skew_mm = 0;
};

using Complex = std::complex<double>;
using Matrix = std::vector<std::vector<Complex>>;
struct Section {
    double r_ohm = 0, l_h = 0, c_f = 0;  // Series RL, shunt C, then lossless line.
    double line_ohm = 50, delay_s = 0;
};

struct Stage {
    std::string id;
    std::vector<Section> lanes;           // One per lane OR a complete coupled 2N-port block.
    std::string touchstone;               // Touchstone 1, # Hz S RI R <z0>, exact frequency grid.
    std::vector<std::string> port_order;  // Sidecar lane IDs in order on each face.
    bool from_bonds = false;  // In place of either input above, use the computed R, L and signed mutual L.
};

struct Channel {
    std::vector<std::string> pads;  // N signal IDs. Both faces use this order and the mapped returns.
    std::vector<Stage> stages;      // In physical order from transmitter die to receiver die.
    double z0_ohm = 50;
};

struct Branch {
    double r_ohm = 0, l_h = 0, c_f = 0;  // Series RLC. Zero C omits the capacitor.
};

struct Pdn {
    std::string pad;
    Branch vrm, ball, bump;
    std::vector<Branch> board_caps, package_caps;
    unsigned parallel_bumps = 1;
    double die_f = 0;
};

struct Design {
    std::vector<Terminal> terminals;
    // Independent approved sequence after each die pad, including the final PCB pad
    // or chiplet receiver. Shared power and ground tails are allowed.
    std::map<std::string, std::vector<std::string>> expected;
    std::vector<Bond> bonds;
    std::vector<Bump> bumps;
    std::vector<Trace> traces;
    std::map<std::string, Bundle> bundles;
    Rules rules;
    std::vector<double> hz;
    std::optional<Channel> channel;
    std::optional<Pdn> pdn;
};

struct Wire {
    std::string pad;
    std::vector<Point> profile;
    double length_mm, resistance_ohm, inductance_nh, bend_deg;
};
struct Pair {
    std::string a, b;
    double gap_mm, mutual_nh;
};
struct Bin {
    double hz = 0;
    Matrix s;  // Receive row, drive column. S11 and S21 of lane i are [i][i] and [N+i][i].
    std::vector<std::optional<double>> flight_s;  // Adjacent-bin group delay. Requires unaliased phase.
    // Positive loss in dB. A coefficient of zero (infinite loss) has no finite value.
    std::vector<std::optional<double>> insertion_loss_db, return_loss_db;
    Complex die_ohm{};  // Only populated when Report::pdn_pad is present.
};

struct Report {
    std::vector<std::string> errors, limitations;
    std::map<std::string, std::vector<std::string>> paths;
    std::vector<Wire> wires;
    std::vector<Pair> pairs;
    std::map<std::string, double> max_current_a, skew_mm;
    std::string provenance, pdn_pad;  // Provenance of channel if present. PDN is always analytical.
    std::vector<std::string> channel_pads;
    std::vector<Bin> bins;
    std::vector<double> antiresonance_hz;  // Local maxima of |Z_die| on the supplied grid.
    std::string json() const;
};

}  // namespace kr::package

namespace kr {

class PackageCodesignEngine {
  public:
    // Offline screening only. Invalid inputs are reported in errors. Never use
    // electrical results for a refused mapping or an invalid frequency sweep.
    static package::Report verify(const package::Design&);
};

}  // namespace kr

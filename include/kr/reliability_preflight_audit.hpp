// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/surface_flux_leakage_2d.hpp"

#include <chrono>
#include <functional>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::reliability_preflight {

enum class Verdict { Pass, Warn, Fail, Unassessed, Unavailable, FirmwareWorkaroundRequired };

// Each finding is one report row. Measurement keys carry their units.
// Unavailable counts as unassessed and required firmware counts as a failure.
struct Finding {
    std::string audit, subject;
    Verdict verdict = Verdict::Unassessed;
    std::string reason;
    std::map<std::string, double> measurements;
    std::map<std::string, std::string> details;
};

using Findings = std::vector<Finding>;
using Parameter = std::optional<double>;

struct Crystal {
    std::string reference;
    Parameter f0_hz, esr_ohm, c0_pf, cl_target_pf, c1_pf, c2_pf, c_stray_pf;
    Parameter gm_ms, r_neg_ohm;  // gm takes precedence. Supply signed resistance or magnitude.
    Parameter drive_level_max_uw, v_osc_rms, i_drive_rms_a;
    double min_safety_factor = 5, cl_tolerance_pct = 5;
};
Finding audit_crystal(const Crystal& crystal);

enum class Rail { Supply, Return };
struct Instance {
    std::string instance_id, board_ref;
    double local_a = 0, downstream_a = 0;  // Additional demand beyond the modelled boards.
};
struct DeratingPoint {
    double temperature_c, factor;
};
struct Contact {
    std::string pin;
    Rail rail, mate_rail;
    Parameter r_contact_mohm, i_rated_a;
    double r_wire_mohm = 0;  // Series harness/trace resistance of this branch.
    std::vector<DeratingPoint> derating = {};  // Increasing temperature, factors in [0,1].
};
struct Connector {
    std::string from, to, reference;  // Endpoints are instance IDs.
    std::vector<Contact> contacts;
};
struct Network {
    std::string source_id;
    std::vector<Instance> instances;
    std::vector<Connector> connectors;
    double ambient_c = 25;
};
// Currents and drops are magnitudes. Each rail has its own rows and path witnesses.
// Instance power and utilization cover incoming branches (outgoing at the
// ideal source). Power includes the series wire. Individual contact rows also
// give the contact-only loss. The dense solver accepts 2 to 2048 instances.
Findings audit_network(const Network& network);

struct HotplugCorner {
    std::string name;
    Parameter v_bus_v, v_abs_max_v, l_cable_nh, r_cable_mohm, c_mlcc_uf, esr_mlcc_mohm;
    Parameter c_bulk_uf, esr_bulk_ohm, v_clamp_v, r_clamp_ohm, t_plug_ns;
    double dc_bias_factor = 1;
};
struct Simulator {
    std::filesystem::path binary;  // Empty selects ngspice on PATH.
    std::chrono::milliseconds timeout{10000};  // Per corner.
};
// Returns an empty deck for an invalid corner. The analytical witness is for
// an instantaneous step into the series RLC without the bulk or clamp.
std::string build_hotplug_netlist(const HotplugCorner& corner);
Finding audit_hotplug(const HotplugCorner& corner, const Simulator& simulator = {});

struct Device {
    std::string refdes, mpn, silicon_revision, package, stepping;
    // Exact strings for binding/sequence, numeric minima in the fact's units,
    // and explicit true/false declarations for firmware workarounds.
    std::map<std::string, std::string> bindings;
    std::map<std::string, double> values;
    std::map<std::string, bool> firmware;
};
// Local JSON: {"schema_version":1,"rules":[{"id":"E1","mpn":"X",
// "silicon_revision":"A","fact":"RESET.pull","equals":"up","mitigation":"Fit R1"}]}.
// Use exactly one of equals (string), minimum (number), firmware (true).
// Optional strings: package, stepping, pin, net, severity ("warn" or "fail").
Findings audit_errata(std::string_view rules_json, const std::vector<Device>& devices);

// Keep the board alive until the audit ends.
struct SurfaceCheck {
    std::reference_wrapper<const KiCadPcb> board;
    SurfaceRegion region;
    SurfaceCircuit circuit;
    FilmCorner film;
};
Findings audit_surface_leakage(const SurfaceCheck& check);

struct Input {
    std::vector<Crystal> crystals;
    std::vector<Network> networks;
    std::vector<HotplugCorner> corners;
    std::string rules_json;
    std::vector<Device> devices;
    std::vector<SurfaceCheck> surfaces = {};
};
struct Report {
    static constexpr int schema_version = 1;
    Findings findings;
};
Report audit(const Input& input, const Simulator& simulator = {});
std::string to_json(const Report& report);
std::string to_html(const Report& report);

}  // namespace kr::reliability_preflight

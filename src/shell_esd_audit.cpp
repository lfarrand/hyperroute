// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "shell_esd_audit.hpp"

#include "kr/part_data.hpp"
#include "kr/placement_io.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kr::detail {
namespace {
bool positive(double n) { return std::isfinite(n) && n > 0; }

const std::string& identifier(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::String || v.str_val.empty())
        throw std::invalid_argument("Supply a nonempty shell_esd identifier.");
    return v.str_val;
}

double magnitude(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Number || !positive(v.num_val))
        throw std::invalid_argument("Supply a positive shell_esd value.");
    return v.num_val;
}

const auto& fields(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object || v.obj_val.contains(""))
        throw std::invalid_argument("Supply a shell_esd object with nonempty keys.");
    return v.obj_val;
}

// An isolated shell net can have a name. Do not treat SHIELD as board ground.
std::optional<Vec2> trace_shell(const KiCadPcb& pcb, const ShellEsdOptions& opt, ShellEsdResult& out) {
    const auto* fp = pcb.find_footprint(out.reference);
    if (!fp || fp->dnp) return {};
    const auto ids = opt.shell_pads.find(out.reference);
    std::set<std::string> found;
    std::vector<const KiCadPad*> tabs;
    for (const auto& p : fp->pads) {
        if (ids != opt.shell_pads.end() ? ids->second.contains(p.pad_number)
                                         : p.pin_function == "SHIELD" || p.pin_function == "SHELL") {
            found.insert(p.pad_number);
            tabs.push_back(&p);
        }
    }
    if (tabs.empty() || (ids != opt.shell_pads.end() && found != ids->second)) return {};
    const auto& net = tabs.front()->net_name;
    std::set<std::pair<double, double>> sites;
    for (const auto* p : tabs) {
        if (p->net_name != net) return {};
        sites.emplace(p->position_um.x, p->position_um.y);
    }

    auto& s = out.connection;
    s.tabs = static_cast<unsigned>(sites.size());
    if (net.empty()) {
        s.traced = true;
        return {};
    }
    if (net == opt.ground_net) {
        s.traced = s.direct = true;
        s.tab_h = opt.tab_nh * 1e-9;
        s.via_h = opt.via_nh * 1e-9;
        std::set<std::pair<double, double>> vias;
        for (const auto& via : pcb.vias) {
            if (via.net_name != net || !via.spans_layer(opt.layer) || !via.spans_layer(fp->layer)) continue;
            for (const auto* p : tabs) {
                if (norm(via.position_um - p->position_um) <= opt.stitch_radius_mm * 1000) {
                    vias.emplace(via.position_um.x, via.position_um.y);
                    break;
                }
            }
        }
        s.stitching_vias = static_cast<unsigned>(vias.size());
        Vec2 center;
        for (const auto& [x, y] : sites) center = center + Vec2{x, y};
        return center * (1.0 / s.tabs);
    }

    // Accept one fitted resistor and one fitted capacitor in parallel.
    // An extra branch makes the discharge path uncertain.
    std::optional<double> resistance, capacitance;
    std::string capacitor;
    Vec2 source;
    for (const auto& part : pcb.footprints) {
        if (part.dnp || &part == fp) continue;
        for (const auto& pad : part.pads) {
            if (pad.net_name != net) continue;
            if (part.pads.size() != 2) return {};
            const auto& other = &pad == &part.pads.front() ? part.pads.back() : part.pads.front();
            if (other.net_name != opt.ground_net) return {};
            const auto value = parse_passive_value(part.value, part.reference);
            if (!value) return {};
            if (value->resistance_ohm && !resistance) {
                resistance = value->resistance_ohm;
            } else if (value->capacitance_f && !capacitance) {
                capacitance = value->capacitance_f;
                capacitor = part.reference;
                source = other.position_um;
            } else {
                return {};
            }
        }
    }
    s.traced = true;
    s.bleed_ohm = resistance;
    s.capacitance_f = capacitance;
    out.capacitor = capacitor;
    const auto rating = opt.capacitor_ratings_v.find(capacitor);
    if (rating != opt.capacitor_ratings_v.end()) s.rating_v = rating->second;
    return source;
}

struct Plane {
    EsdSheet sheet{};
    Box bounds;
    double pitch;

    EsdCell cell(Vec2 p) const {
        if (!bounds.contains(p)) return {-1, -1};
        return {std::min(sheet.width - 1, static_cast<int>((p.x - bounds.x0) / pitch)),
                std::min(sheet.height - 1, static_cast<int>((p.y - bounds.y0) / pitch))};
    }
};

std::optional<Plane> make_plane(const KiCadPcb& pcb, const ShellEsdOptions& opt) {
    if (opt.exit_pads.empty() || opt.ground_net.empty() || !positive(opt.cell_mm)) return {};
    const auto fills = pcb.filled_polygons_on_layer(opt.layer, opt.ground_net);
    if (fills.empty()) return {};
    const auto board = extract_placement_board(pcb);
    Plane plane{{}, board.outline_bbox(), opt.cell_mm * 1000};
    const auto& b = plane.bounds;
    const double w = std::ceil((b.x1 - b.x0) / plane.pitch);
    const double h = std::ceil((b.y1 - b.y0) / plane.pitch);
    if (!positive(w) || !positive(h) || w > 512 || h > 512) return {};
    auto& sheet = plane.sheet;
    sheet.width = static_cast<int>(w);
    sheet.height = static_cast<int>(h);
    std::set<std::string> labels;
    for (const auto& [ref, number] : opt.exit_pads) {
        const auto* fp = pcb.find_footprint(ref);
        if (!fp || fp->dnp || !labels.insert(ref + "." + number).second) return {};
        const KiCadPad* exit = nullptr;
        for (const auto& pad : fp->pads) {
            if (pad.pad_number != number) continue;
            if (exit || pad.net_name != opt.ground_net) return {};
            exit = &pad;
        }
        if (!exit) return {};
        sheet.exits.push_back(plane.cell(exit->position_um));
    }
    for (const auto& [ref, limit] : opt.sensitive_ic_a) {
        const auto* part = board.find_part(ref);
        if (!part || part->active_courtyard().empty()) return {};
        const auto& box = part->active_courtyard().bbox_um;
        sheet.sensitive.push_back({plane.cell({box.x0, box.y0}), plane.cell({box.x1, box.y1}), limit});
    }
    // Sample the filled copper at cell centers. Keep gaps in the fill.
    for (int y = 0; y < sheet.height; ++y) {
        for (int x = 0; x < sheet.width; ++x) {
            const Vec2 p{b.x0 + (x + 0.5) * plane.pitch, b.y0 + (y + 0.5) * plane.pitch};
            sheet.copper.push_back(std::any_of(fills.begin(), fills.end(), [&](const auto* fill) {
                return fill->bbox_um.contains(p) && point_in_polygon(p, fill->pts_um);
            }));
        }
    }
    return plane;
}

EmcFinding& finding(EmcAuditReport& report, const ShellEsdResult& shell, EmcRuleKind kind,
                    std::string message, std::string action) {
    auto& f = report.findings.emplace_back();
    f.kind = kind;
    f.source_item = "item_795";
    f.category = "shell_esd";
    f.reference = shell.reference;
    f.message = std::move(message);
    f.remediation = std::move(action);
    f.uncertainty_note = "This screen uses nominal components and a uniform resistive sheet.";
    if (kind == EmcRuleKind::Unassessed) {
        f.missing_inputs.push_back(f.remediation);
    } else {
        f.severity = EmcSeverity::High;
        f.risk_score = 80;
    }
    return f;
}

void check_stress(EmcAuditReport& report, const ShellEsdResult& shell, double limit) {
    const auto& s = shell.connection;
    const auto& peak = shell.contact_8kv;
    if (peak.bond == ShellBond::Unknown) {
        finding(report, shell, EmcRuleKind::Unassessed, "The shell connection is unknown.",
                "Check the shell pad numbers and the fitted resistor and capacitor.");
    } else if (peak.bond == ShellBond::Floating) {
        finding(report, shell, EmcRuleKind::ShellFloating, "The shell has no ground bond.",
                "Check the shell connection to ground.");
    } else if (peak.bond == ShellBond::DirectGround) {
        if (s.tabs == 1 || (peak.assessed && peak.spike_v > limit)) {
            auto& f = finding(report, shell, s.tabs == 1 ? EmcRuleKind::ShellSingleTab : EmcRuleKind::GroundJoinRisk,
                              s.tabs == 1 ? "Only one tab connects the shell to ground."
                                          : "The shell voltage spike exceeds the limit at 8 kV.",
                              "Add ground tabs and local stitching vias.");
            if (peak.assessed) {
                f.measured_value = peak.spike_v;
                f.threshold_value = limit;
                f.units = "V";
            }
        }
        if (!peak.assessed)
            finding(report, shell, EmcRuleKind::Unassessed, "The shell voltage spike is unknown.",
                    "Check the local stitching vias and the inductance values.");
    } else if (!positive(s.rating_v.value_or(0))) {
        finding(report, shell, EmcRuleKind::Unassessed, "The voltage rating of " + shell.capacitor +
                " is missing or invalid.", "Supply a positive capacitor voltage rating.");
    } else if (!peak.assessed || !shell.contact_4kv.assessed) {
        finding(report, shell, EmcRuleKind::Unassessed, "The capacitor stress check is incomplete for " +
                shell.capacitor + ".", "Supply a valid voltage rating and RC values.");
    } else {
        for (int kv : {4, 8}) {
            const auto& stress = kv == 4 ? shell.contact_4kv : peak;
            if (stress.findings.empty()) continue;
            auto& f = finding(report, shell, EmcRuleKind::ShellCapOvervoltage,
                              "The residual voltage exceeds the rating of " + shell.capacitor +
                              " at " + std::to_string(kv) + " kV.", "Use a capacitor with a higher voltage rating.");
            f.measured_value = stress.residual_v;
            f.threshold_value = s.rating_v;
            f.units = "V";
        }
    }
}
}  // namespace

const char* shell_bond_name(ShellBond bond) {
    switch (bond) {
        case ShellBond::DirectGround: return "DirectGround";
        case ShellBond::HybridRC: return "HybridRC";
        case ShellBond::Floating: return "Floating";
        default: return "Unknown";
    }
}

ShellEsdOptions parse_shell_esd(const JsonValue& value) {
    ShellEsdOptions opt;
    for (const auto& [key, v] : fields(value)) {
        if (key == "ground_net") opt.ground_net = identifier(v);
        else if (key == "layer") opt.layer = identifier(v);
        else if (key == "cell_mm") opt.cell_mm = magnitude(v);
        else if (key == "stitch_radius_mm") opt.stitch_radius_mm = magnitude(v);
        else if (key == "tab_nh") opt.tab_nh = magnitude(v);
        else if (key == "via_nh") opt.via_nh = magnitude(v);
        else if (key == "spike_limit_v") opt.spike_limit_v = magnitude(v);
        else if (key == "shell_pads") {
            for (const auto& [ref, pads] : fields(v)) {
                if (pads.arr_val.empty()) throw std::invalid_argument("Supply shell pad numbers.");
                for (const auto& pad : pads.arr_val) opt.shell_pads[ref].insert(identifier(pad));
            }
        } else if (key == "exit_pads") {
            for (const auto& [ref, pad] : fields(v)) opt.exit_pads.emplace(ref, identifier(pad));
        } else if (key == "sensitive_ic_a" || key == "capacitor_ratings_v") {
            auto& values = key == "sensitive_ic_a" ? opt.sensitive_ic_a : opt.capacitor_ratings_v;
            for (const auto& [ref, n] : fields(v)) values.emplace(ref, magnitude(n));
        } else {
            throw std::invalid_argument("Unknown shell_esd field '" + key + "'.");
        }
    }
    return opt;
}

void audit_shell_esd(const KiCadPcb& pcb, const ShellEsdOptions& opt,
                     const std::vector<EmcIoConnectorSpec>& connectors, EmcAuditReport& report) {
    std::set<std::string> refs;
    for (const auto& conn : connectors) refs.insert(conn.ref);
    for (const auto& entry : opt.shell_pads) refs.insert(entry.first);
    const auto plane = make_plane(pcb, opt);
    for (const auto& ref : refs) {
        auto& shell = report.shells.emplace_back();
        shell.reference = ref;
        const auto source = trace_shell(pcb, opt, shell);
        shell.contact_4kv = audit_shell(shell.connection, 4);
        shell.contact_8kv = audit_shell(shell.connection, 8);
        check_stress(report, shell, opt.spike_limit_v);

        // A missing component rating does not change the 8 kV contact pulse.
        const auto bond = shell.contact_8kv.bond;
        if (bond != ShellBond::DirectGround && bond != ShellBond::HybridRC) continue;
        const auto result = plane && source ? esd_partition(plane->sheet, plane->cell(*source), 30) : std::nullopt;
        if (!result) {
            finding(report, shell, EmcRuleKind::Unassessed, "The ESD return current is unknown.",
                    "Check the plane fill, cell size, exit pads and IC courtyards.");
            continue;
        }
        shell.relative_error = result->relative_error;
        std::size_t i = 0;
        for (const auto& [exit, pad] : opt.exit_pads) shell.exit_a[exit + "." + pad] = result->exit_a[i++];
        i = 0;
        for (const auto& [ic, limit] : opt.sensitive_ic_a) {
            const double amps = result->courtyard_inflow_a[i++];
            shell.courtyard_inflow_a[ic] = amps;
            if (amps <= limit) continue;
            auto& f = finding(report, shell, EmcRuleKind::EsdReturnCrossing,
                              "The return current under " + ic + " exceeds the limit at 8 kV.",
                              "Move the ground exit closer to the connector.");
            f.layer = opt.layer;
            f.measured_value = amps;
            f.threshold_value = limit;
            f.units = "A";
        }
    }
}
}  // namespace kr::detail

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pin_voltage_limits.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

#include "boot_strap.hpp"
#include "copper_graph.hpp"
#include "kr/assembly_variant.hpp"
#include "kr/current_infer.hpp"

namespace kr {
namespace {

std::string pad_name(const PadRef& pad) { return pad.ref + "-" + pad.pin; }

bool same_pad(const PadRef& a, const PadRef& b) { return a.ref == b.ref && a.pin == b.pin; }

// Write volts from integer microvolts. Do not round.
std::string volts(std::int64_t uv) {
    const std::int64_t magnitude = uv < 0 ? -uv : uv;
    const std::string fraction = std::to_string(magnitude % 1'000'000);
    return (uv < 0 ? "-" : "") + std::to_string(magnitude / 1'000'000) + "." +
           std::string(6 - fraction.size(), '0') + fraction;
}

std::string json_text(std::string_view s) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const char ch : s) {
        const auto byte = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\') {
            out += '\\';
            out += ch;
        } else if (byte < 0x20) {
            out += "\\u00";
            out += hex[byte >> 4];
            out += hex[byte & 0xF];
        } else {
            out += ch;
        }
    }
    return out + '"';
}

std::string html_text(std::string_view s) {
    std::string out;
    for (const char ch : s) {
        if (ch == '&') out += "&amp;";
        else if (ch == '<') out += "&lt;";
        else if (ch == '>') out += "&gt;";
        else if (ch == '"') out += "&quot;";
        else out += ch;
    }
    return out;
}

std::string json_uv(const std::optional<std::int64_t>& uv) {
    return uv ? std::to_string(*uv) : "null";
}

// Return the net of a pad. A part can repeat a pad number, but only on one net.
const std::string& bind_pad(const ThermalDcBoard& board, const PadRef& pad) {
    const std::string* net = nullptr;
    for (const auto& p : board.pads) {
        if (p.ref != pad.ref || p.pin != pad.pin) continue;
        if (net != nullptr && *net != p.net)
            throw std::invalid_argument("ambiguous pad " + pad_name(pad));
        net = &p.net;
    }
    if (net == nullptr || net->empty())
        throw std::invalid_argument("missing or unconnected pad " + pad_name(pad));
    return *net;
}

void check_voltage(const std::optional<std::int64_t>& uv, const std::string& what) {
    if (uv && (*uv < -kMaxPinMicrovolts || *uv > kMaxPinMicrovolts))
        throw std::invalid_argument(what + " is out of range");
}

void check_bounds(const MicrovoltBounds& bounds, const std::string& what) {
    check_voltage(bounds.min_uv, what + " minimum");
    check_voltage(bounds.max_uv, what + " maximum");
    if (bounds.min_uv && bounds.max_uv && *bounds.min_uv > *bounds.max_uv)
        throw std::invalid_argument(what + " minimum exceeds its maximum");
}

bool complete(const MicrovoltBounds& bounds) { return bounds.min_uv && bounds.max_uv; }

bool drive_complete(const std::optional<PinDriveSpec>& drive) {
    return drive && drive->path && drive->source &&
           (*drive->path == DrivePath::DirectStrap || !drive->resistor.empty());
}

// Use only copper on the declared net. A short to a different net or an internal
// component path cannot establish a strap. Pad nodes come first, in board order.
detail::CopperGraph drive_copper(const ThermalDcBoard& board, const std::string& net) {
    using Mask = detail::CopperLayerMask;
    using Type = detail::CopperObjectType;
    const auto span = [](int first, int last) {
        Mask mask = 0;
        for (int i = first; i >= 0 && i <= last && i < 64; ++i) mask |= Mask{1} << i;
        return mask;
    };
    detail::CopperGraph graph;
    for (const auto& p : board.pads) {
        if (p.net != net) continue;
        auto& node = graph.nodes.emplace_back();
        node.type = Type::Pad;
        node.ref = p.ref;
        node.pad = p.pin;
        const bool single = p.top_layer < 0 || p.bot_layer < p.top_layer;
        node.add(p.shape_um, single ? span(p.layer, p.layer) : span(p.top_layer, p.bot_layer), true);
    }
    for (const auto& t : board.tracks) {
        if (t.net != net || t.width_um <= 0) continue;
        auto& node = graph.nodes.emplace_back();
        node.type = Type::Track;
        node.add(Shape::capsule(t.start_um, t.end_um, t.width_um / 2), span(t.layer, t.layer), true);
    }
    for (const auto& v : board.vias) {
        if (v.net != net || v.diameter_um <= 0) continue;
        auto& node = graph.nodes.emplace_back();
        node.type = Type::Via;
        node.add(Shape::circle(v.pos_um, v.diameter_um / 2), span(v.top_layer, v.bot_layer), true);
    }
    for (const auto& z : board.pours) {
        if (z.net != net || z.outline_um.size() < 3) continue;
        auto shape = Shape::polygon(z.outline_um, z.holes_um);
        shape.holes.insert(shape.holes.end(), z.exclusions.begin(), z.exclusions.end());
        auto& node = graph.nodes.emplace_back();
        node.type = Type::Zone;
        node.add(std::move(shape), span(z.layer, z.layer), true);
    }
    detail::find_copper_contacts(graph);
    return graph;
}

using DriveGraphs = std::map<std::string, detail::CopperGraph>;

void require_path(const ThermalDcBoard& board, DriveGraphs& graphs, const std::string& net,
                  const PadRef& from, const PadRef& to) {
    auto [it, inserted] = graphs.try_emplace(net);
    if (inserted) it->second = drive_copper(board, net);
    const auto& graph = it->second;
    std::vector<int> starts;
    std::vector<std::size_t> ends;
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
        const auto& node = graph.nodes[i];
        if (node.type != detail::CopperObjectType::Pad) break;
        if (node.ref == from.ref && node.pad == from.pin) starts.push_back(static_cast<int>(i));
        if (node.ref == to.ref && node.pad == to.pin) ends.push_back(i);
    }
    const auto reach = detail::search_copper_graph(graph, {}, starts);
    for (const auto end : ends)
        if (reach[end].possible == 0) return;
    throw std::invalid_argument("no copper path from " + pad_name(from) + " to " + pad_name(to) + " on " + net);
}

void bind_drive(const ThermalDcBoard& board, DriveGraphs& graphs, PinVoltageCheckResult& r) {
    if (!r.spec.drive) return;
    const auto& drive = *r.spec.drive;
    if (drive.source) r.source_net = bind_pad(board, *drive.source);
    if (!drive.path) return;
    const std::string input = pad_name(r.spec.input);
    if (*drive.path == DrivePath::DirectStrap) {
        if (!drive.resistor.empty() || drive.load_included)
            throw std::invalid_argument("resistor and load apply only to a pull-up on " + input);
        if (!drive.source) return;
        if (same_pad(*drive.source, r.spec.input))
            throw std::invalid_argument("the strap source is the input pin " + input);
        if (r.source_net != r.input_net)
            throw std::invalid_argument("no direct strap from " + pad_name(*drive.source) + " on " +
                                        r.source_net + " to " + input + " on " + r.input_net);
        require_path(board, graphs, r.input_net, *drive.source, r.spec.input);
        return;
    }
    if (!drive_complete(r.spec.drive)) return;
    const CopperPad* at_input = nullptr;
    const CopperPad* at_source = nullptr;
    int pads = 0;
    for (const auto& p : board.pads) {
        if (p.ref != drive.resistor) continue;
        ++pads;
        if (p.net == r.input_net) at_input = &p;
        if (p.net == r.source_net) at_source = &p;
    }
    // The DC model carries references, not component values. Use the resistor
    // designators from current inference, but never accept a multi-pad network.
    const std::string_view ref = drive.resistor;
    const auto prefix = ref.substr(0, ref.find_first_of("0123456789_-"));
    const bool resistor = prefix == "R" || prefix == "r" || prefix == "RN" || prefix == "rn" ||
                          prefix == "Rn" || prefix == "rN";
    if (!resistor || pads != 2 || !at_input || !at_source || at_input->pin.empty() || at_source->pin.empty() ||
        at_input->pin == at_source->pin || r.input_net == r.source_net ||
        drive.resistor == r.spec.input.ref || drive.resistor == drive.source->ref)
        throw std::invalid_argument("resistor " + drive.resistor + " does not connect " +
                                    r.source_net + " to " + input + " on " + r.input_net);
    if (!at_source->fitted || !at_input->fitted) return;  // Report PartNotFitted below.
    require_path(board, graphs, r.source_net, *drive.source, {drive.resistor, at_source->pin});
    require_path(board, graphs, r.input_net, {drive.resistor, at_input->pin}, r.spec.input);
}

std::vector<PinVoltageGap> find_gaps(const ThermalDcBoard& board, const PinVoltageCheckSpec& s) {
    std::vector<PinVoltageGap> gaps;
    if (!drive_complete(s.drive)) gaps.push_back(PinVoltageGap::DrivePathIncomplete);
    if (!s.drive || s.drive->state == DriveState::Unknown)
        gaps.push_back(PinVoltageGap::DriveStateUnknown);
    if (s.drive && s.drive->path == DrivePath::PullUp && !s.drive->load_included)
        gaps.push_back(PinVoltageGap::PullUpLoadUnknown);
    if (!complete(s.input_bounds)) gaps.push_back(PinVoltageGap::InputBoundsMissing);
    if (!s.above_supply.not_applicable) {
        if (!s.supply) gaps.push_back(PinVoltageGap::SupplyPinMissing);
        else if (!complete(s.supply_bounds)) gaps.push_back(PinVoltageGap::SupplyBoundsMissing);
    }
    if (!s.reference) gaps.push_back(PinVoltageGap::ReferenceMissing);
    const auto specified = [](const PinVoltageLimit& limit) { return limit.uv || limit.not_applicable; };
    if (!specified(s.maximum) || !specified(s.above_supply) || (!s.maximum.uv && !s.above_supply.uv))
        gaps.push_back(PinVoltageGap::LimitMissing);
    const auto missing_source = [&](const PinVoltageLimit& limit) {
        return specified(limit) && limit.source.find_first_not_of(" \t\r\n") == std::string::npos;
    };
    if (missing_source(s.maximum) || missing_source(s.above_supply))
        gaps.push_back(PinVoltageGap::LimitSourceMissing);

    const auto unfitted = [&](const std::string& ref) {
        const auto it = board.load_inputs.find(ref);
        if (it != board.load_inputs.end() && it->second.footprint.dnp) return true;
        return std::any_of(board.pads.begin(), board.pads.end(),
                           [&](const CopperPad& p) { return p.ref == ref && !p.fitted; });
    };
    if (unfitted(s.input.ref) || (s.supply && unfitted(s.supply->ref)) ||
        (s.drive && ((s.drive->source && unfitted(s.drive->source->ref)) ||
                     (!s.drive->resistor.empty() && unfitted(s.drive->resistor)))))
        gaps.push_back(PinVoltageGap::PartNotFitted);
    return gaps;
}

PinVoltageCheckResult check_one(const ThermalDcBoard& board, DriveGraphs& graphs,
                                const PinVoltageCheckSpec& spec) {
    PinVoltageCheckResult r;
    r.spec = spec;
    const std::string input = pad_name(spec.input);
    check_bounds(spec.input_bounds, "input voltage of " + input);
    check_bounds(spec.supply_bounds, "supply voltage for " + input);
    if ((spec.maximum.not_applicable && spec.maximum.uv) ||
        (spec.above_supply.not_applicable && spec.above_supply.uv))
        throw std::invalid_argument("a limit cannot have both uv and not_applicable on " + input);
    check_voltage(spec.maximum.uv, "maximum of " + input);
    check_voltage(spec.above_supply.uv, "offset above the supply of " + input);
    if (spec.above_supply.uv && *spec.above_supply.uv < 0)
        throw std::invalid_argument("negative offset above the supply of " + input);

    r.input_net = bind_pad(board, spec.input);
    if (spec.supply) {
        if (same_pad(*spec.supply, spec.input))
            throw std::invalid_argument("the supply pin is the input pin " + input);
        r.supply_net = bind_pad(board, *spec.supply);
    }
    if (spec.reference) r.reference_net = bind_pad(board, *spec.reference);
    if (spec.supply && spec.reference && r.supply_net == r.reference_net)
        throw std::invalid_argument("the supply and reference pins for " + input + " share net " +
                                    r.supply_net);
    bind_drive(board, graphs, r);

    r.gaps = find_gaps(board, spec);
    if (!r.gaps.empty()) return r;

    const auto limit_at = [&](const std::optional<std::int64_t>& supply) {
        if (!spec.above_supply.uv) return *spec.maximum.uv;
        const auto relative = *supply + *spec.above_supply.uv;
        return spec.maximum.uv ? std::min(*spec.maximum.uv, relative) : relative;
    };
    r.limit_at_min_supply_uv = limit_at(spec.supply_bounds.min_uv);
    r.limit_at_max_supply_uv = limit_at(spec.supply_bounds.max_uv);
    r.maximum_governs = spec.maximum.uv == r.limit_at_min_supply_uv;
    r.worst_margin_uv = r.limit_at_min_supply_uv - *spec.input_bounds.max_uv;
    r.best_margin_uv = r.limit_at_max_supply_uv - *spec.input_bounds.min_uv;
    if (r.worst_margin_uv >= 0) r.verdict = PinVoltageVerdict::Pass;
    else if (r.best_margin_uv < 0) r.verdict = PinVoltageVerdict::DefiniteExcess;
    else r.verdict = PinVoltageVerdict::PossibleExcess;
    return r;
}

std::string pad_json(const std::optional<PadRef>& pad, const std::string& net) {
    if (!pad) return "null";
    return "{\"ref\":" + json_text(pad->ref) + ",\"pin\":" + json_text(pad->pin) +
           ",\"net\":" + json_text(net) + "}";
}

std::string limit_json(const PinVoltageLimit& limit) {
    return "{\"uv\":" + json_uv(limit.uv) +
           (limit.not_applicable ? ",\"not_applicable\":true" : "") +
           ",\"source\":" + (limit.source.empty() ? "null" : json_text(limit.source)) + "}";
}

std::string pad_html(const std::optional<PadRef>& pad, const std::string& net) {
    if (!pad) return "not specified";
    return "<code>" + html_text(pad_name(*pad)) + "</code> (" + html_text(net) + ")";
}

std::string bounds_html(const MicrovoltBounds& bounds) {
    return (bounds.min_uv ? volts(*bounds.min_uv) : "unknown") + " to " +
           (bounds.max_uv ? volts(*bounds.max_uv) : "unknown");
}

std::string limit_html(const PinVoltageLimit& limit) {
    const std::string value = limit.uv ? volts(*limit.uv) : limit.not_applicable ? "not applicable" : "unknown";
    return value + " (" +
           (limit.source.empty() ? "no source" : html_text(limit.source)) + ")";
}

}  // namespace

const char* power_state_name(PowerState state) {
    switch (state) {
        case PowerState::Startup: return "startup";
        case PowerState::Normal: return "normal";
        case PowerState::Shutdown: break;
    }
    return "shutdown";
}

const char* drive_path_name(DrivePath path) {
    return path == DrivePath::DirectStrap ? "direct_strap" : "pull_up";
}

const char* drive_state_name(DriveState state) {
    switch (state) {
        case DriveState::Active: return "active";
        case DriveState::Inactive: return "inactive";
        case DriveState::Unknown: break;
    }
    return "unknown";
}

const char* pin_voltage_verdict_name(PinVoltageVerdict verdict) {
    switch (verdict) {
        case PinVoltageVerdict::Pass: return "pass";
        case PinVoltageVerdict::PossibleExcess: return "possible_excess";
        case PinVoltageVerdict::DefiniteExcess: return "definite_excess";
        case PinVoltageVerdict::Unassessed: break;
    }
    return "unassessed";
}

const char* pin_voltage_gap_reason_name(PinVoltageGap gap) {
    switch (gap) {
        case PinVoltageGap::DrivePathIncomplete: return "pin_voltage.drive_path_incomplete";
        case PinVoltageGap::DriveStateUnknown: return "pin_voltage.drive_state_unknown";
        case PinVoltageGap::PullUpLoadUnknown: return "pin_voltage.pull_up_load_unknown";
        case PinVoltageGap::InputBoundsMissing: return "pin_voltage.input_bounds_missing";
        case PinVoltageGap::SupplyPinMissing: return "pin_voltage.supply_pin_missing";
        case PinVoltageGap::SupplyBoundsMissing: return "pin_voltage.supply_bounds_missing";
        case PinVoltageGap::ReferenceMissing: return "pin_voltage.reference_missing";
        case PinVoltageGap::LimitMissing: return "pin_voltage.limit_missing";
        case PinVoltageGap::LimitSourceMissing: return "pin_voltage.limit_source_missing";
        case PinVoltageGap::PartNotFitted: break;
    }
    return "pin_voltage.part_not_fitted";
}

std::vector<PinVoltageCheckResult> check_pin_voltages(
    const ThermalDcBoard& board, const std::vector<PinVoltageCheckSpec>& specs) {
    std::vector<PinVoltageCheckResult> results;
    results.reserve(specs.size());
    DriveGraphs graphs;
    for (const auto& spec : specs) results.push_back(check_one(board, graphs, spec));
    const auto key = [](const PinVoltageCheckResult& r) {
        return std::tie(r.spec.state, r.spec.input.ref, r.spec.input.pin);
    };
    std::sort(results.begin(), results.end(),
              [&](const auto& a, const auto& b) { return key(a) < key(b); });
    const auto twin = std::adjacent_find(results.begin(), results.end(),
                                         [&](const auto& a, const auto& b) { return key(a) == key(b); });
    if (twin != results.end())
        throw std::invalid_argument("repeated check of " + pad_name(twin->spec.input) + " in " +
                                    power_state_name(twin->spec.state));
    return results;
}

bool pin_voltages_passed(const std::vector<PinVoltageCheckResult>& checks) {
    return std::all_of(checks.begin(), checks.end(),
                       [](const auto& c) { return c.verdict == PinVoltageVerdict::Pass; });
}

std::string pin_voltage_message(const PinVoltageCheckResult& check) {
    const std::string start =
        "Input " + pad_name(check.spec.input) + " in " + power_state_name(check.spec.state) + ": ";
    switch (check.verdict) {
        case PinVoltageVerdict::Pass:
            return start + "the declared range is within the limit. The margin is " +
                   volts(check.worst_margin_uv) + " V.";
        case PinVoltageVerdict::PossibleExcess:
            return start + "part of the declared range exceeds the limit. The worst margin is " +
                   volts(check.worst_margin_uv) + " V.";
        case PinVoltageVerdict::DefiniteExcess:
            return start + "all of the declared range exceeds the limit. The best margin is " +
                   volts(check.best_margin_uv) + " V.";
        case PinVoltageVerdict::Unassessed: break;
    }
    std::string text = start + "not assessed (";
    for (std::size_t i = 0; i < check.gaps.size(); ++i)
        text += (i ? ", " : "") + std::string(pin_voltage_gap_reason_name(check.gaps[i]));
    return text + ").";
}

std::string format_pin_voltage_json(const std::vector<PinVoltageCheckResult>& checks) {
    std::string out = "{\"assumptions\":" + json_text(kPinVoltageAssumptions) +
                      ",\"passed\":" + (pin_voltages_passed(checks) ? "true" : "false") +
                      ",\"checks\":[";
    for (std::size_t i = 0; i < checks.size(); ++i) {
        const auto& c = checks[i];
        const auto& s = c.spec;
        if (i) out += ',';
        out += "{\"state\":" + json_text(power_state_name(s.state)) +
               ",\"input\":" + pad_json(s.input, c.input_net) +
               ",\"input_min_uv\":" + json_uv(s.input_bounds.min_uv) +
               ",\"input_max_uv\":" + json_uv(s.input_bounds.max_uv) +
               ",\"supply\":" + pad_json(s.supply, c.supply_net) +
               ",\"supply_min_uv\":" + json_uv(s.supply_bounds.min_uv) +
               ",\"supply_max_uv\":" + json_uv(s.supply_bounds.max_uv) +
               ",\"reference\":" + pad_json(s.reference, c.reference_net) + ",\"drive\":";
        if (s.drive) {
            const auto& d = *s.drive;
            const bool pull_up = d.path == DrivePath::PullUp;
            out += "{\"path\":" + (d.path ? json_text(drive_path_name(*d.path)) : "null") +
                   ",\"source\":" + pad_json(d.source, c.source_net) +
                   ",\"resistor\":" + (d.resistor.empty() ? "null" : json_text(d.resistor)) +
                   ",\"state\":" + json_text(drive_state_name(d.state)) + ",\"load\":" +
                   (pull_up ? (d.load_included ? "\"included\"" : "\"unknown\"") : "null") + "}";
        } else {
            out += "null";
        }
        out += ",\"maximum\":" + limit_json(s.maximum) +
               ",\"above_supply\":" + limit_json(s.above_supply);
        if (c.verdict == PinVoltageVerdict::Unassessed) {
            out += ",\"limit_at_min_supply_uv\":null,\"limit_at_max_supply_uv\":null"
                   ",\"governing_limit\":null,\"limit_source\":null"
                   ",\"worst_margin_uv\":null,\"best_margin_uv\":null";
        } else {
            const auto& governing = c.maximum_governs ? s.maximum : s.above_supply;
            out += ",\"limit_at_min_supply_uv\":" + std::to_string(c.limit_at_min_supply_uv) +
                   ",\"limit_at_max_supply_uv\":" + std::to_string(c.limit_at_max_supply_uv) +
                   ",\"governing_limit\":" +
                   (c.maximum_governs ? "\"maximum\"" : "\"above_supply\"") +
                   ",\"limit_source\":" + json_text(governing.source) +
                   ",\"worst_margin_uv\":" + std::to_string(c.worst_margin_uv) +
                   ",\"best_margin_uv\":" + std::to_string(c.best_margin_uv);
        }
        out += ",\"verdict\":" + json_text(pin_voltage_verdict_name(c.verdict)) +
               ",\"unassessed_reasons\":[";
        for (std::size_t g = 0; g < c.gaps.size(); ++g)
            out += (g ? "," : "") + json_text(pin_voltage_gap_reason_name(c.gaps[g]));
        out += "]}";
    }
    return out + "]}";
}

std::string render_pin_voltage_html(const std::vector<PinVoltageCheckResult>& checks) {
    std::string out = "<h4>Input pin voltage limits &mdash; ";
    out += pin_voltages_passed(checks) ? "PASS" : "FAIL";
    out += "</h4><p>" + html_text(kPinVoltageAssumptions) +
           "</p><table><thead><tr><th>State</th><th>Input pin</th><th>Supply pin</th>"
           "<th>Reference</th><th>Drive path</th><th>Input (V)</th><th>Supply (V)</th>"
           "<th>Maximum (V)</th><th>Above supply (V)</th><th>Limit (V)</th>"
           "<th>Worst margin (V)</th><th>Verdict</th></tr></thead><tbody>";
    for (const auto& c : checks) {
        const auto& s = c.spec;
        out += std::string("<tr><td>") + power_state_name(s.state) + "</td><td>" +
               pad_html(s.input, c.input_net) + "</td><td>" + pad_html(s.supply, c.supply_net) +
               "</td><td>" + pad_html(s.reference, c.reference_net) + "</td><td>";
        if (s.drive) {
            const auto& d = *s.drive;
            out += std::string(d.path ? drive_path_name(*d.path) : "unknown") + ", " +
                   drive_state_name(d.state) + ", from " + pad_html(d.source, c.source_net);
            if (!d.resistor.empty()) out += " through " + html_text(d.resistor);
            if (d.path == DrivePath::PullUp)
                out += d.load_included ? ", load included" : ", load unknown";
        } else {
            out += "not specified";
        }
        out += "</td><td>" + bounds_html(s.input_bounds) + "</td><td>" +
               bounds_html(s.supply_bounds) + "</td><td>" + limit_html(s.maximum) + "</td><td>" +
               limit_html(s.above_supply) + "</td><td>";
        if (c.verdict == PinVoltageVerdict::Unassessed)
            out += "n/a</td><td>n/a";
        else
            out += volts(c.limit_at_min_supply_uv) + " to " + volts(c.limit_at_max_supply_uv) +
                   "</td><td>" + volts(c.worst_margin_uv);
        out += std::string("</td><td>") + pin_voltage_verdict_name(c.verdict) + "</td></tr>";
    }
    return out + "</tbody></table>";
}

namespace {

struct StrapBranch {
    StrapRange uv, ohm;
};

// Current into the pin decreases with pin voltage. For each trial voltage,
// select the resistance endpoint from the sign of the voltage difference.
// Round each current outwards to whole fA, then bracket the zero to whole uV.
// 32 branches * 200 V / 1 ohm plus 1 A of leakage fits in signed 64 bits.
std::optional<StrapRange> strap_voltage(const std::vector<StrapBranch>& branches, StrapRange leakage_na) {
    constexpr std::int64_t limit = 100'000'000;
    const auto bound = [&](bool lower) -> std::optional<std::int64_t> {
        const auto outside = [&](std::int64_t uv) {
            auto current = -(lower ? leakage_na.high : leakage_na.low) * 1'000'000;
            for (const auto& branch : branches) {
                const auto delta = (lower ? branch.uv.low : branch.uv.high) - uv;
                const auto r = (lower == (delta > 0)) ? branch.ohm.high : branch.ohm.low;
                const auto numerator = delta * 1'000'000'000;
                current += numerator / r;
                if (numerator % r != 0 && lower == (delta < 0)) current += lower ? -1 : 1;
            }
            return lower ? current >= 0 : current <= 0;
        };
        auto good = lower ? -limit : limit;
        auto bad = -good;
        if (!outside(good)) return std::nullopt;
        if (outside(bad)) return bad;
        while (std::abs(good - bad) > 1) {
            const auto mid = std::midpoint(good, bad);
            if (outside(mid)) good = mid;
            else bad = mid;
        }
        return good;
    };
    const auto low = bound(true), high = bound(false);
    if (!low || !high) return std::nullopt;
    return StrapRange{*low, *high};
}

std::string range_text(const std::optional<StrapRange>& range) {
    return range ? "[" + std::to_string(range->low) + "," + std::to_string(range->high) + "]" : "null";
}

struct StrapNetwork {
    std::vector<StrapBranch> branches;
    std::vector<std::string> evidence;
    std::string gap;

    void unknown(const std::string& reason) {
        if (gap.empty()) gap = reason;
    }

    void drive(const StrapDriver& d, StrapRange sample) {
        const auto name = pad_name(d.pad);
        const StrapOutput* output = &d.initial;
        if (!d.event.empty()) {
            const auto change = name + " " + d.event + " " + range_text(d.change_us) + " us";
            if (!d.change_us) return unknown(change + " has no time bounds.");
            if (d.change_us->high < sample.low) {
                output = &d.after;
                evidence.push_back(change + " before the sample.");
            } else if (d.change_us->low > sample.high) {
                evidence.push_back(change + " after the sample.");
            } else {
                return unknown(change + " overlaps the sample.");
            }
        }
        if (output->high_z) evidence.push_back(name + " has high impedance.");
        else if (!output->uv || !output->ohm) unknown("Unknown drive at " + name + ".");
        else {
            branches.push_back({*output->uv, *output->ohm});
            evidence.push_back(name + " " + range_text(output->uv) + " uV through " + range_text(output->ohm) + " ohm.");
        }
    }
};

// Bind the selected assembly references to the original footprint pads by index.
// Every fitted terminal on the input net must have exactly one role.
StrapNetwork strap_network(const KiCadPcb& pcb, const AssemblyVariantReport& assembly, const BootStrap& s) {
    StrapNetwork network;
    if (s.event.empty() || !s.sample_us) network.unknown("Missing reset event or sample interval.");
    if (s.required.empty()) network.unknown("Missing required logic state.");
    if (!s.vil_uv || !s.vih_uv || s.source.empty()) network.unknown("Missing device thresholds or source.");
    if (!s.leakage_na) network.unknown("Missing leakage bounds.");
    if (!s.internal_declared) network.unknown("Unknown internal pulls.");
    if (!s.supply_uv || !s.operating_uv || !s.valid_from_us) network.unknown("Missing supply bounds or time.");
    if (!network.gap.empty()) return network;
    if (*s.valid_from_us >= s.sample_us->low) network.unknown("The supply is late at the start of the sample.");
    if (s.supply_uv->low < s.operating_uv->low || s.supply_uv->high > s.operating_uv->high)
        network.unknown("The supply can be outside the device limits.");

    // KiCad can discard stale pin numbers and nets on nonconductive pads at import.
    // Group copper pads by pin, but retain conflicting nets for the ambiguity check.
    using Pins = std::map<std::string, std::set<std::string>>;
    std::map<std::size_t, Pins> footprints;
    for (const auto& fp : pcb.footprints) {
        auto& pins = footprints[fp.top_level_index];
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole" || pad.copper_layers.empty()) continue;
            pins[pad.pad_number].insert(pad.net_name);
        }
    }
    std::map<std::string, const AssemblyPart*> parts;
    for (const auto& part : assembly.parts) {
        if (!parts.emplace(part.reference, &part).second) network.unknown("Duplicate reference " + part.reference);
    }
    const auto net = [&](const PadRef& pad) {
        std::string name;
        if (parts.contains(pad.ref) && !parts.at(pad.ref)->dnp) {
            const auto& pins = footprints.at(parts.at(pad.ref)->top_level_index);
            if (const auto it = pins.find(pad.pin); it != pins.end()) {
                if (it->second.size() != 1) network.unknown("Ambiguous pad " + pad_name(pad));
                else name = *it->second.begin();
            }
        }
        if (name.empty()) network.unknown("Missing fitted pad " + pad_name(pad));
        return name;
    };
    if (s.input.ref != s.supply.ref || s.input.ref != s.reference.ref)
        network.unknown("Specify the local supply and reference pins of the device.");
    const auto input = net(s.input), supply = net(s.supply), reference = net(s.reference);
    if (input == supply || input == reference || supply == reference)
        network.unknown("The input, supply and reference need separate nets.");
    if (!network.gap.empty()) return network;

    const auto add_pull = [&](const StrapPull& pull, bool up) {
        if (!pull.ohm) return network.unknown("Missing resistance for " + pull.ref);
        network.branches.push_back({up ? *s.supply_uv : StrapRange{0, 0}, *pull.ohm});
        network.evidence.push_back(pull.ref + (up ? " pull-up " : " pull-down ") + range_text(pull.ohm) + " ohm.");
    };
    for (const auto& pull : s.internal) add_pull(pull, pull.ref == "supply");
    using Terminal = std::pair<std::string, std::string>;
    std::set<Terminal> remaining;
    for (const auto& part : assembly.parts) {
        if (part.dnp) continue;
        for (const auto& [pin, nets] : footprints.at(part.top_level_index))
            if (nets.contains(input)) remaining.emplace(part.reference, pin);
    }
    remaining.erase({s.input.ref, s.input.pin});
    for (const auto& pull : s.pulls) {
        if (!parts.contains(pull.ref)) {
            network.unknown("Missing pull " + pull.ref);
            continue;
        }
        const auto& part = *parts.at(pull.ref);
        if (part.dnp) {
            network.evidence.push_back(pull.ref + " is not fitted.");
            continue;
        }
        const auto& pins = footprints.at(part.top_level_index);
        if (pins.size() != 2 || pins.contains("")) {
            network.unknown("Expected two terminals on " + pull.ref);
            continue;
        }
        const auto& first = pins.begin()->first;
        const auto& last = pins.rbegin()->first;
        const auto a = net({pull.ref, first});
        const auto b = net({pull.ref, last});
        const auto& rail = a == input ? b : a;
        if (!remaining.erase({pull.ref, a == input ? first : last}) || (rail != supply && rail != reference)) {
            network.unknown("Invalid or repeated pull path at " + pull.ref);
            continue;
        }
        const auto nominal = parse_resistance_ohm(part.value);
        if (!nominal || !std::isfinite(*nominal) || !pull.ohm ||
            *nominal < static_cast<double>(pull.ohm->low) || *nominal > static_cast<double>(pull.ohm->high)) {
            network.unknown("Unknown or inconsistent resistance at " + pull.ref);
            continue;
        }
        add_pull(pull, rail == supply);
    }
    for (const auto& d : s.drivers) {
        if (parts.contains(d.pad.ref) && parts.at(d.pad.ref)->dnp) {
            network.evidence.push_back(pad_name(d.pad) + " is not fitted.");
            continue;
        }
        if (net(d.pad) != input || !remaining.erase({d.pad.ref, d.pad.pin}))
            network.unknown("Invalid or repeated driver at " + pad_name(d.pad));
        else network.drive(d, *s.sample_us);
    }
    if (!remaining.empty())
        network.unknown("Unknown connection at " + remaining.begin()->first + "-" + remaining.begin()->second);
    if (network.branches.empty()) network.unknown("No fitted pull or active drive. The input floats.");
    if (network.branches.size() > 32) network.unknown("More than 32 active paths.");
    return network;
}

}  // namespace

BootReport check_boot_strap(const KiCadPcb& pcb, const AssemblyVariantReport& assembly, const BootStrap& s) {
    auto network = strap_network(pcb, assembly, s);
    std::optional<StrapRange> uv;
    std::string level = "indeterminate";
    if (network.gap.empty()) {
        uv = strap_voltage(network.branches, *s.leakage_na);
        if (!uv) network.unknown("The input exceeds the calculation range.");
        else if (uv->high <= *s.vil_uv) level = "low";
        else if (uv->low >= *s.vih_uv) level = "high";
        else network.unknown("The voltage interval does not guarantee either logic state.");
    }
    BootReport report;
    report.passed = network.gap.empty() && level == s.required;
    const auto pin = pad_name(s.input);
    report.json = "{\"input\":" + json_text(pin) + ",\"variant\":" + json_text(s.variant) +
        ",\"event\":" + json_text(s.event) + ",\"sample_us\":" + range_text(s.sample_us) +
        ",\"valid_from_us\":" + (s.valid_from_us ? std::to_string(*s.valid_from_us) : "null") +
        ",\"supply_uv\":" + range_text(s.supply_uv) +
        ",\"operating_uv\":" + range_text(s.operating_uv) + ",\"source\":" + json_text(s.source) +
        ",\"vil_uv\":" + json_uv(s.vil_uv) + ",\"vih_uv\":" + json_uv(s.vih_uv) +
        ",\"leakage_na\":" + range_text(s.leakage_na) + ",\"input_uv\":" + range_text(uv) +
        ",\"required\":" + json_text(s.required) + ",\"level\":" + json_text(level) +
        ",\"passed\":" + (report.passed ? "true" : "false");
    report.html = "<h3>Boot strap " + html_text(pin) + " (" + html_text(s.variant.empty() ? "base" : s.variant) +
        ")</h3><p>" + html_text(s.event) + " " + range_text(s.sample_us) + " us. Supply " +
        range_text(s.supply_uv) + " uV from " + (s.valid_from_us ? std::to_string(*s.valid_from_us) : "unknown") +
        " us. Device range " + range_text(s.operating_uv) + " uV. Input " + range_text(uv) +
        " uV. VIL " + json_uv(s.vil_uv) + " uV. VIH " + json_uv(s.vih_uv) + " uV. " + html_text(s.source) +
        "</p><p>Required " + s.required + ". Level " + level + (report.passed ? ". PASS" : ". FAIL");
    if (!report.passed) {
        const char* code = network.gap.empty() ? "boot.wrong_level" : "boot.indeterminate";
        const auto reason = network.gap.empty() ? "The pin selects the opposite state." : network.gap;
        report.json += ",\"code\":" + json_text(code) + ",\"reason\":" + json_text(reason);
        report.html += " " + html_text(code) + " " + html_text(reason);
    }
    report.json += ",\"evidence\":[";
    report.html += "</p><ul>";
    for (std::size_t i = 0; i < network.evidence.size(); ++i) {
        if (i) report.json += ',';
        report.json += json_text(network.evidence[i]);
        report.html += "<li>" + html_text(network.evidence[i]) + "</li>";
    }
    report.json += "]}";
    report.html += "</ul>";
    return report;
}

}  // namespace kr

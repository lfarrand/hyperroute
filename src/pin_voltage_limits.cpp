// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pin_voltage_limits.hpp"

#include <algorithm>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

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

// Compare the declared path with the nets of the saved board.
void bind_drive(const ThermalDcBoard& board, PinVoltageCheckResult& r) {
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
        return;
    }
    if (!drive_complete(r.spec.drive)) return;
    bool at_input = false;
    bool at_source = false;
    for (const auto& p : board.pads) {
        if (p.ref != drive.resistor) continue;
        at_input = at_input || p.net == r.input_net;
        at_source = at_source || p.net == r.source_net;
    }
    if (r.input_net == r.source_net || drive.resistor == r.spec.input.ref || !at_input || !at_source)
        throw std::invalid_argument("resistor " + drive.resistor + " does not connect " +
                                    r.source_net + " to " + input + " on " + r.input_net);
}

std::vector<PinVoltageGap> find_gaps(const ThermalDcBoard& board, const PinVoltageCheckSpec& s) {
    std::vector<PinVoltageGap> gaps;
    if (!drive_complete(s.drive)) gaps.push_back(PinVoltageGap::DrivePathIncomplete);
    if (!s.drive || s.drive->state == DriveState::Unknown)
        gaps.push_back(PinVoltageGap::DriveStateUnknown);
    if (s.drive && s.drive->path == DrivePath::PullUp && !s.drive->load_included)
        gaps.push_back(PinVoltageGap::PullUpLoadUnknown);
    if (!complete(s.input_bounds)) gaps.push_back(PinVoltageGap::InputBoundsMissing);
    if (!s.supply) gaps.push_back(PinVoltageGap::SupplyPinMissing);
    else if (!complete(s.supply_bounds)) gaps.push_back(PinVoltageGap::SupplyBoundsMissing);
    if (!s.reference) gaps.push_back(PinVoltageGap::ReferenceMissing);
    if (!s.maximum.uv || !s.above_supply.uv) gaps.push_back(PinVoltageGap::LimitMissing);
    if ((s.maximum.uv && s.maximum.source.empty()) ||
        (s.above_supply.uv && s.above_supply.source.empty()))
        gaps.push_back(PinVoltageGap::LimitSourceMissing);

    const auto unfitted = [&](const std::string& ref) {
        const auto it = board.load_inputs.find(ref);
        return it != board.load_inputs.end() && it->second.footprint.dnp;
    };
    if (unfitted(s.input.ref) || (s.supply && unfitted(s.supply->ref)) ||
        (s.drive && ((s.drive->source && unfitted(s.drive->source->ref)) ||
                     unfitted(s.drive->resistor))))
        gaps.push_back(PinVoltageGap::PartNotFitted);
    return gaps;
}

PinVoltageCheckResult check_one(const ThermalDcBoard& board, const PinVoltageCheckSpec& spec) {
    PinVoltageCheckResult r;
    r.spec = spec;
    const std::string input = pad_name(spec.input);
    check_bounds(spec.input_bounds, "input voltage of " + input);
    check_bounds(spec.supply_bounds, "supply voltage for " + input);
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
    bind_drive(board, r);

    r.gaps = find_gaps(board, spec);
    if (!r.gaps.empty()) return r;

    const std::int64_t fixed = *spec.maximum.uv;
    const std::int64_t offset = *spec.above_supply.uv;
    const std::int64_t low = *spec.supply_bounds.min_uv + offset;
    r.maximum_governs = fixed <= low;
    r.limit_at_min_supply_uv = std::min(fixed, low);
    r.limit_at_max_supply_uv = std::min(fixed, *spec.supply_bounds.max_uv + offset);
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
    return (limit.uv ? volts(*limit.uv) : "unknown") + " (" +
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
    for (const auto& spec : specs) results.push_back(check_one(board, spec));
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

}  // namespace kr

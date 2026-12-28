// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/strobe_offset_match.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <utility>

#include "kr/board.hpp"

namespace kr {
namespace {

// Report mm and ps. Only the length matcher uses um.
constexpr double epsilon = 1e-9;

void set_window(LengthMatchGroupSpec& spec, bool time, double center, double tolerance) {
    if (time) {
        spec.target_delay_ps = center;
        spec.tolerance_ps = tolerance;
    } else {
        spec.target_length_um = center * 1000;
        spec.tolerance_um = tolerance * 1000;
    }
}

std::string prepare(const KiCadPcb& pcb, const StrobeOffsetGroup& group,
                    LengthMatchOptions& options, StrobeOffsetResult& result) {
    const bool time = group.offset_ps.has_value();
    const auto& data = group.data;
    result.name = data.name;
    result.unit = time ? "ps" : "mm";
    if (time == group.offset_mm.has_value() ||
        (time ? (!data.tolerance_ps || data.tolerance_um || data.target_length_um || group.max_skew_mm)
              : (!data.tolerance_um || data.tolerance_ps || data.target_delay_ps || group.max_skew_ps)) ||
        data.max_diff_um || data.max_diff_ps)
        return "Specify one offset and one tolerance in the same units. Do not combine them with a spread limit.";

    const double offset = time ? *group.offset_ps : *group.offset_mm;
    const double tolerance = time ? *data.tolerance_ps : *data.tolerance_um / 1000;
    const double skew = (time ? group.max_skew_ps : group.max_skew_mm).value_or(tolerance);
    if (!std::isfinite(offset) || std::abs(offset) > std::numeric_limits<double>::max() / 1000 ||
        !std::isfinite(tolerance) || tolerance < 0 ||
        !std::isfinite(skew) || skew < 0)
        return "Use finite values and nonnegative limits.";
    result.offset = offset;
    result.tolerance = tolerance;
    result.max_skew = skew;

    if ((!data.driver_pin.empty() && !data.diff_pair_names.empty()) ||
        (data.driver_pin.empty() && !data.receiver_pins.empty()))
        return "Specify a driver for receiver paths and keep explicit pairs in a separate group.";
    if (group.reference_net.empty() == group.reference_pair.empty())
        return "Specify exactly one reference net or pair.";
    LengthMatchGroupSpec ref;
    ref.name = data.name + ".strobe";
    ref.trace_series_components = data.trace_series_components;
    if (!group.reference_net.empty()) {
        if (std::count_if(pcb.nets.begin(), pcb.nets.end(), [&](const auto& n) {
                return !n.name.empty() && glob_match(group.reference_net, n.name);
            }) != 1) return "The reference net is missing or ambiguous.";
        ref.net_patterns = {group.reference_net};
        ref.include_diff_pairs = false;
    } else {
        // The native matcher indexes pairs by base name. Detect collisions
        // (for example DQS_P/N and DQS+/-) before that map loses a pair.
        std::set<std::pair<std::string, std::string>> legs;
        auto collect = [&](const auto& pairs) {
            for (const auto& pair : pairs)
                if (glob_match(group.reference_pair, pair.name)) legs.emplace(pair.net_p, pair.net_n);
        };
        collect(read_pair_intents_from_pcb(pcb));
        collect(discover_diff_pairs_by_name(pcb));
        if (legs.size() > 1) return "The reference pair is ambiguous.";
        ref.diff_pair_names = {group.reference_pair};
    }
    for (const auto& pattern : data.net_patterns) {
        if (std::none_of(pcb.nets.begin(), pcb.nets.end(), [&](const auto& n) {
                return !n.name.empty() && glob_match(pattern, n.name);
            })) return "No data net matches " + pattern;
    }
    options.mode = time ? LengthMatchMode::Time : LengthMatchMode::Length;
    options.groups = {ref, data};
    // Measure through the same native graph as the edit pass. An unbounded
    // window leaves every routed path untouched, even a pair with skew.
    // Check that skew independently below.
    for (auto& spec : options.groups) {
        spec.source = LengthGroupSource::Explicit;
        if (time) spec.tolerance_ps = std::numeric_limits<double>::max();
        else spec.tolerance_um = std::numeric_limits<double>::max();
        spec.target_delay_ps.reset();
        spec.target_length_um.reset();
    }
    return {};
}

StrobePathMeasurement measure(const LengthMatchMemberReport& m, bool time) {
    StrobePathMeasurement path;
    path.name = m.name;
    path.value = time ? m.initial_delay_ps : m.initial_length_um / 1000;
    if (m.leg_p && m.leg_n) {
        path.skew = time ? std::abs(m.leg_p->total_delay_ps - m.leg_n->total_delay_ps)
                         : std::abs(m.leg_p->total_length_um - m.leg_n->total_length_um) / 1000;
    }
    return path;
}

std::set<std::string> nets(const LengthMatchMemberReport& member) {
    std::set<std::string> names(member.chain.net_names.begin(), member.chain.net_names.end());
    for (const auto* leg : {&member.leg_p, &member.leg_n})
        if (*leg) names.insert((*leg)->net_names.begin(), (*leg)->net_names.end());
    return names;
}

std::string read_paths(const LengthMatchResult& probe, double offset, StrobeMeasurements& paths) {
    if (!probe.ok || probe.modified || probe.groups.size() != 2)
        return "The native matcher could not measure the group.";
    const auto& ref = probe.groups.front();
    const auto& data = probe.groups.back();
    if (ref.members.size() != 1) return "The reference is missing or ambiguous.";
    if (data.members.empty()) return "No data paths match the group.";
    if (!data.notes.empty()) return data.notes.front();
    for (const auto& spec : probe.groups)
        for (const auto& m : spec.members)
            if (m.status == "unrouted" || m.status == "shortfall" ||
                !std::isfinite(m.initial_length_um) || !std::isfinite(m.initial_delay_ps))
                return "No unique connected path for " + m.name;

    const bool time = probe.mode == LengthMatchMode::Time;
    const auto reference_nets = nets(ref.members.front());
    paths.reference = measure(ref.members.front(), time);
    for (const auto& m : data.members) {
        for (const auto& net : nets(m))
            if (reference_nets.contains(net)) return "The reference and data share net " + net;
        auto& path = paths.data.emplace_back(measure(m, time));
        path.error = path.value - paths.reference.value - offset;
    }
    return {};
}

std::string check_pairs(const KiCadPcb& pcb, const StrobeMeasurements& paths, double limit,
                        const KiCadDesignRules* rules) {
    auto check = [&](const StrobePathMeasurement& path) -> std::string {
        if (!path.skew) return {};
        if (*path.skew > limit + epsilon) return path.name + " exceeds the pair skew limit.";
        if (rules) {
            DiffPairIntent pair;
            if (!resolve_declared_diff_pair(pcb, path.name, pair))
                return "Cannot check the pair rules for " + path.name;
            const auto report = inspect_diff_pair(pcb, pair, rules);
            for (const auto& total : report.uncoupled_totals)
                if (total.severity == "error" && total.check.status != CheckStatus::Pass)
                    return path.name + " diff_pair_uncoupled: " + total.check.summary;
        }
        return {};
    };
    if (auto why = check(paths.reference); !why.empty()) return why;
    for (const auto& path : paths.data)
        if (auto why = check(path); !why.empty()) return why;
    return {};
}

std::string apply_group(const KiCadPcb& pcb, const StrobeOffsetGroup& group,
                        const KiCadDesignRules* rules, LengthMatchOptions& probe,
                        StrobeOffsetResult& result) {
    if (auto why = prepare(pcb, group, probe, result); !why.empty()) return why;
    const bool time = probe.mode == LengthMatchMode::Time;
    const auto before = match_board_lengths(pcb, rules, probe);
    result.delay_model_status = before.delay_model_status;
    StrobeMeasurements initial;
    if (auto why = read_paths(before, result.offset, initial); !why.empty()) return why;
    result.initial = initial;
    result.final = initial;
    if (auto why = check_pairs(pcb, initial, result.max_skew, rules); !why.empty()) return why;

    const auto& longest = *std::max_element(initial.data.begin(), initial.data.end(),
        [](const auto& a, const auto& b) { return a.value < b.value; });
    const double increase = std::max(0.0, longest.error - result.tolerance);
    const bool move = group.allow_reference_increase && increase > epsilon;
    const double reference = initial.reference.value + (move ? increase : 0.0);
    const double center = reference + result.offset;
    result.reference_target = reference;
    result.data_target = center;
    if (!move && increase > epsilon) return longest.name + " exceeds the upper limit with the fixed reference.";
    const double fixed = time ? group.data.target_delay_ps.value_or(center)
                              : group.data.target_length_um.value_or(center * 1000) / 1000;
    if (!std::isfinite(fixed) || std::abs(fixed - center) > epsilon)
        return "The fixed data target conflicts with the strobe offset.";

    const auto needs_length = [&](const auto& p) {
        return p.value < center - result.tolerance - epsilon;
    };
    const bool short_data = std::any_of(initial.data.begin(), initial.data.end(), needs_length);
    if (!move && !short_data) return {};

    auto edit = probe;
    if (move) {
        // The native tuner snaps to 0.1 um. Aim one grid step inside the
        // window so that rounding cannot leave the longest path over its
        // upper limit. Keep the calculated targets fixed for the audit.
        double rate = 1;
        if (time) {
            rate = 0;
            for (const auto& layer : before.layer_models) rate = std::max(rate, layer.ps_per_mm);
        }
        const double guard = std::min(0.0001 * rate, result.tolerance);
        set_window(edit.groups.front(), time, reference + guard, 0);
    }
    if (short_data) {
        auto& data = edit.groups.back();
        // The native pair tuner also uses its window as a skew limit. Do
        // not offer it an in-window pair that passed our separate limit.
        // Keep every receiver in a driver group to preserve shared trunks.
        if (data.driver_pin.empty()) {
            data.net_patterns.clear();
            data.diff_pair_names.clear();
            data.include_diff_pairs = false;
            for (std::size_t i = 0; i < initial.data.size(); ++i) {
                if (!needs_length(initial.data[i])) continue;
                const auto& m = before.groups.back().members[i];
                if (m.leg_p) data.diff_pair_names.push_back(m.name);
                else data.net_patterns.push_back(m.chain.net_names.front());
            }
        }
        set_window(data, time, center, result.tolerance);
    }
    auto candidate = match_board_lengths(pcb, rules, edit);
    if (!candidate.ok) return candidate.warnings.empty() ? "The native edit failed." : candidate.warnings.front();

    // The native tuner can retain partial edits. Only commit after a new
    // traversal of the serialized copper, including both legs of each pair.
    const auto imported = read_kicad_pcb(candidate.tuned_pcb_text);
    StrobeMeasurements after;
    if (auto why = read_paths(match_board_lengths(imported, rules, probe), result.offset, after);
        !why.empty()) return why;
    if (auto why = check_pairs(imported, after, result.max_skew, rules); !why.empty()) return why;
    if (after.reference.value < reference - epsilon ||
        (!move && std::abs(after.reference.value - reference) > epsilon)) {
        std::string why = "Check available space and pair limits.";
        for (const auto& ref : candidate.groups.front().members)
            if (!ref.notes.empty()) why = ref.notes.front();
        return initial.reference.name + " cannot meet the reference target. " + why;
    }
    for (const auto& path : after.data)
        if (std::abs(path.error) > result.tolerance + epsilon)
            return path.name + " is outside the strobe window after import.";
    result.final = std::move(after);
    result.modified = candidate.modified;
    result.tuned_pcb_text = std::move(candidate.tuned_pcb_text);
    return {};
}

void quote(std::ostream& out, std::string_view text) {
    out << '"';
    for (unsigned char ch : text) {
        if (ch < 32) {
            constexpr char hex[] = "0123456789abcdef";
            out << "\\u00" << hex[ch >> 4] << hex[ch & 15];
        } else {
            if (ch == '"' || ch == '\\') out << '\\';
            out << ch;
        }
    }
    out << '"';
}

}  // namespace

StrobeOffsetResult match_strobe_offset(const KiCadPcb& pcb, const StrobeOffsetGroup& group,
                                       const KiCadDesignRules* rules, LengthMatchOptions options) {
    StrobeOffsetResult result;
    result.tuned_pcb_text = pcb.serialize();
    result.reason = apply_group(pcb, group, rules, options, result);
    result.accepted = result.reason.empty();
    return result;
}

std::string format_strobe_offset_report_json(const StrobeOffsetResult& r) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << std::setprecision(std::numeric_limits<double>::max_digits10);
    auto number = [&](std::optional<double> value) {
        if (value && std::isfinite(*value)) out << (*value == 0.0 ? 0.0 : *value);
        else out << "null";
    };
    auto path = [&](const StrobePathMeasurement& p) {
        out << "{\"name\":";
        quote(out, p.name);
        out << ",\"value\":";
        number(p.value);
        out << ",\"skew\":";
        number(p.skew);
        out << ",\"error\":";
        number(p.error);
        out << '}';
    };
    auto measurements = [&](const std::optional<StrobeMeasurements>& m) {
        if (!m) {
            out << "null";
            return;
        }
        out << "{\"reference\":";
        path(m->reference);
        out << ",\"data\":[";
        for (const auto& p : m->data) {
            if (&p != &m->data.front()) out << ',';
            path(p);
        }
        out << "]}";
    };
    out << "{\"schema_version\":1,\"name\":";
    quote(out, r.name);
    out << ",\"unit\":";
    quote(out, r.unit);
    out << ",\"delay_model_status\":";
    quote(out, r.delay_model_status);
    out << ",\"accepted\":" << r.accepted << ",\"modified\":" << r.modified << ",\"reason\":";
    quote(out, r.reason);
    out << ",\"offset\":";
    number(r.offset);
    out << ",\"tolerance\":";
    number(r.tolerance);
    out << ",\"max_skew\":";
    number(r.max_skew);
    out << ",\"reference_target\":";
    number(r.reference_target);
    out << ",\"data_target\":";
    number(r.data_target);
    out << ",\"initial\":";
    measurements(r.initial);
    out << ",\"final\":";
    measurements(r.final);
    return out.str() + "}\n";
}

}  // namespace kr

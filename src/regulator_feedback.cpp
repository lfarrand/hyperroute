// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/regulator_feedback.hpp"

#include "kr/current_infer.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Json = detail::JsonValue;
using Interval = FeedbackInterval;

void fields(const Json& obj, std::initializer_list<std::string_view> allowed) {
    if (obj.kind != Json::Kind::Object) throw std::invalid_argument("Expected a regulator feedback object");
    for (const auto& [name, value] : obj.obj_val)
        if (std::find(allowed.begin(), allowed.end(), name) == allowed.end())
            throw std::invalid_argument("Unknown regulator feedback field " + name);
}

struct Missing {
    std::string reason;
};

const Json& get(const Json& obj, const char* name) {
    const auto it = obj.obj_val.find(name);
    if (it == obj.obj_val.end()) throw Missing{std::string("Missing ") + name};
    return it->second;
}

std::string text(const Json& obj, const char* name) {
    const auto& s = get(obj, name).str_val;
    if (s.find_first_not_of(" \r\n\t") == std::string::npos) throw Missing{std::string("Missing ") + name};
    return s;
}

struct Part {
    const AssemblyPart* fitted;
    // Several copper pads can implement one pin. Preserve conflicting assignments.
    std::map<std::string, std::set<std::string>> pins;
};

struct Terminal {
    std::string name, net;
};

struct Circuit {
    std::map<std::string, Part> parts;
    std::map<std::string, std::vector<std::string>> nets;

    Circuit(const KiCadPcb& pcb, const AssemblyVariantReport& assembly) {
        std::map<std::size_t, const KiCadFootprint*> footprints;
        for (const auto& fp : pcb.footprints) footprints.emplace(fp.top_level_index, &fp);
        for (const auto& p : assembly.parts) {
            if (p.dnp) continue;
            const auto* fp = footprints.at(p.top_level_index);
            const auto [it, inserted] = parts.emplace(p.reference, Part{&p, {}});
            if (!inserted) it->second.fitted = nullptr;  // A reference cannot select one of two fitted parts.
            for (const auto& pad : fp->pads) {
                if (pad.pad_type == "np_thru_hole" || pad.copper_layers.empty()) continue;
                it->second.pins[pad.pad_number].insert(pad.net_name);
                if (!pad.net_name.empty())
                    nets[pad.net_name].push_back(p.reference + "." + pad.pad_number);
            }
        }
    }

    const Part& part(const std::string& ref) const {
        const auto it = parts.find(ref);
        if (it == parts.end()) throw Missing{"No fitted part " + ref};
        if (!it->second.fitted) throw Missing{"Ambiguous reference " + ref};
        return it->second;
    }
};

// Positive bias flows into FB. The input caps keep the numerator at or below
// 1.2e18 in magnitude. Round outwards only after the complete sum.
Interval divider(Interval v, Interval bias, Interval top, Interval bottom) {
    Interval result{0, 0};
    bool first = true;
    for (auto ref : {v.min, v.max})
        for (auto i : {bias.min, bias.max})
            for (auto a : {top.min, top.max})
                for (auto b : {bottom.min, bottom.max}) {
                    const auto n = 1000 * ref * (a + b) + i * a * b;
                    const auto d = 1000 * b;
                    const auto low = n / d - (n % d < 0);
                    const auto high = n / d + (n % d > 0);
                    if (first || low < result.min) result.min = low;
                    if (first || high > result.max) result.max = high;
                    first = false;
                }
    return result;
}

struct Check {
    const Circuit& board;
    RegulatorFeedback& result;

    Interval bounds(const Json& spec, const std::string& name, long long low, long long high) {
        const auto& range = get(spec, name.c_str());
        fields(range, {"min", "max", "source"});
        const auto& a = get(range, "min");
        const auto& b = get(range, "max");
        if (!a.is_int || !b.is_int || a.int_val < low || b.int_val > high || a.int_val > b.int_val)
            throw Missing{"Invalid limits for " + name};
        result.evidence.push_back(name + " [" + std::to_string(a.int_val) + ", " + std::to_string(b.int_val) +
                                  "] from " + text(range, "source"));
        return {a.int_val, b.int_val};
    }

    Terminal pin(const Part& p, const std::string& number) {
        Terminal t{p.fitted->reference + "." + number, {}};
        if (const auto it = p.pins.find(number); it != p.pins.end()) {
            if (it->second.size() != 1) throw Missing{"Conflicting nets on " + t.name};
            t.net = *it->second.begin();
        }
        result.evidence.push_back(t.name + " on " + (t.net.empty() ? "no net" : t.net));
        return t;
    }

    void link(const Terminal& a, const Terminal& b) {
        if (a.net.empty() || a.net != b.net)
            result.findings.push_back("Open or incorrect link between " + a.name + " and " + b.name);
    }

    // A resistor has no polarity. Find its orientation from the actual pad nets.
    std::optional<Interval> leg(const Json& spec, const std::string& name, const Terminal& fb,
                                const Terminal& end, std::set<std::string>& allowed) {
        const auto& data = get(spec, name.c_str());
        fields(data, {"ref", "mpn", "source", "ohm"});
        const auto ref = text(data, "ref");
        const auto mpn = text(data, "mpn");
        result.evidence.push_back(name + " " + ref + " " + mpn + " from " + text(data, "source"));
        if (ref == result.ref) throw Missing{"Invalid feedback part " + ref};
        if (!board.parts.contains(ref)) {
            result.findings.push_back("Missing " + ref + " between " + fb.name + " and " + end.name);
            return std::nullopt;
        }
        const auto& p = board.part(ref);
        if (p.fitted->mpn != mpn) throw Missing{"Check the part number on " + ref + " (" + p.fitted->mpn + ")"};
        if (p.pins.size() != 2 || p.pins.contains(""))
            throw Missing{"Expected two pins on " + ref};
        auto a = pin(p, p.pins.begin()->first);
        auto b = pin(p, p.pins.rbegin()->first);
        if (b.net == fb.net || a.net == end.net) std::swap(a, b);
        link(fb, a);
        link(b, end);
        if (!allowed.insert(a.name).second) throw Missing{"Repeated feedback pin " + a.name};
        const auto& value = p.fitted->value;
        result.evidence.push_back(ref + " " + value + " from " + p.fitted->value_source);
        if (name == "link") {
            if (data.obj_val.contains("ohm") || (value != "0" && value != "0R" && value != "0Ω"))
                throw Missing{"Expected a zero-ohm link on " + ref};
            return Interval{0, 0};
        }
        const auto range = bounds(data, "ohm", 1, 1000000);
        const auto r = parse_resistance_ohm(value);
        if (!r || *r < range.min || *r > range.max)
            throw Missing{"Check the resistance of " + ref + " between " + a.name + " and " + b.name};
        return range;
    }

    void run(const Json& spec) {
        const auto& device = get(spec, "device");
        fields(device, {"mpn", "out", "fb", "gnd", "equation", "source"});
        const auto& regulator = board.part(result.ref);
        result.mpn = regulator.fitted->mpn;
        result.equation = text(device, "equation");
        const auto mpn = text(device, "mpn");
        const auto out = pin(regulator, text(device, "out"));
        const auto fb = pin(regulator, text(device, "fb"));
        const auto gnd = pin(regulator, text(device, "gnd"));
        result.evidence.push_back(mpn + " " + result.equation + " OUT " + out.name + " FB " + fb.name +
                                  " GND " + gnd.name + " from " + text(device, "source"));
        if (mpn != result.mpn) throw Missing{"Expected " + mpn + " on " + result.ref};
        if (out.name == fb.name || out.name == gnd.name || fb.name == gnd.name)
            throw Missing{"Conflicting pin roles on " + result.ref};
        const bool fixed = result.equation == "fixed";
        if (!fixed && result.equation != "divider") throw Missing{"Unsupported equation " + result.equation};
        if (fixed) fields(spec, {"device", "point", "required_uv", "fixed_uv", "link"});
        else fields(spec, {"device", "point", "required_uv", "reference_uv", "bias_na", "upper", "lower"});

        const auto& point = get(spec, "point");
        fields(point, {"ref", "pin", "source"});
        const auto target = pin(board.part(text(point, "ref")), text(point, "pin"));
        result.evidence.push_back("Sense point " + target.name + " from " + text(point, "source"));
        if (target.name == fb.name) throw Missing{"The sense point must differ from " + fb.name};
        link(out, target);
        if (gnd.net.empty()) result.findings.push_back("Open ground pin " + gnd.name);
        if (!gnd.net.empty() && (gnd.net == out.net || gnd.net == fb.net))
            result.findings.push_back("Short between " + gnd.name + " and " + (gnd.net == out.net ? out.name : fb.name));

        Interval output{};
        if (fixed && !spec.obj_val.contains("link")) {
            link(fb, target);
        } else {
            if (!fb.net.empty() && fb.net == out.net)
                result.findings.push_back("Short between " + fb.name + " and " + out.name);
            std::set<std::string> allowed{fb.name};
            if (fixed) {
                leg(spec, "link", fb, target, allowed);
            } else {
                const auto a = leg(spec, "upper", fb, target, allowed);
                const auto b = leg(spec, "lower", fb, gnd, allowed);
                const auto v = bounds(spec, "reference_uv", 1, 100000000);
                const auto i = bounds(spec, "bias_na", -1000000, 1000000);
                if (a && b) output = divider(v, i, *a, *b);
            }
            if (!fb.net.empty())
                for (const auto& t : board.nets.at(fb.net))
                    if (!allowed.contains(t))
                        result.findings.push_back("Unexpected branch between " + fb.name + " and " + t);
        }
        if (fixed) output = bounds(spec, "fixed_uv", 1, 100000000);
        const auto required = bounds(spec, "required_uv", 1, 100000000);
        if (result.findings.empty()) {
            result.output_uv = output;
            if (output.min < required.min || output.max > required.max)
                result.findings.push_back("The output at " + target.name + " is outside the permitted range");
        }
        result.status = result.findings.empty() ? "pass" : "fail";
    }
};

}  // namespace

FeedbackReport audit_regulator_feedback(const KiCadPcb& pcb, const AssemblyVariantReport& assembly,
                                        std::string_view config_json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(config_json).parse(root, error))
        throw std::invalid_argument("Invalid regulator feedback JSON. " + error);
    if (root.kind != Json::Kind::Object || root.obj_val.empty())
        throw std::invalid_argument("Specify at least one regulator reference");
    const Circuit board(pcb, assembly);
    FeedbackReport report;
    for (const auto& [ref, spec] : root.obj_val) {
        auto& r = report.emplace_back();
        r.ref = ref;
        try {
            Check{board, r}.run(spec);
        } catch (const Missing& missing) {
            if (!r.findings.empty()) r.status = "fail";
            r.findings.push_back(missing.reason);
        }
    }
    return report;
}

}  // namespace kr

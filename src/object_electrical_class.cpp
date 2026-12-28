// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/object_electrical_class.hpp"

#include "file_set.hpp"
#include "kr/net_bounds.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace kr::electrical {
namespace {

std::string number(double x) {
    if (!std::isfinite(x)) throw std::invalid_argument("Non-finite electrical value");
    char buffer[64];
    const auto end = std::to_chars(buffer, buffer + sizeof buffer, x == 0 ? 0 : x);
    return {buffer, end.ptr};
}

bool valid(const Object& o) {
    const auto prefix = o.key.starts_with("pin:") ? 4U : o.key.starts_with("trace:") ? 6U : 0U;
    return prefix && detail::valid_name(o.key.substr(prefix)) && detail::valid_name(o.net) &&
           detail::valid_name(o.layer) && detail::valid_name(o.binding);
}

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool nonnegative(double x) { return std::isfinite(x) && x >= 0; }

double convert(const Quantity& q, std::initializer_list<std::pair<std::string_view, double>> units) {
    for (auto [name, scale] : units)
        if (q.unit == name) return q.value * scale;
    return 0;
}

struct Values {
    double amps = 0;
    double thickness = 0;
    double hz = 0;
    double ps = 0;
};

std::optional<Issue> validate(const Setting& s, Values& v) {
    if (s.datasheet) {
        const auto& d = *s.datasheet;
        if (d.rating == Rating::AbsoluteMaximum) return Issue::AbsoluteMaximum;
        if (d.rating != Rating::Operating || !detail::valid_name(d.source) ||
            !detail::valid_name(d.citation) || !detail::valid_name(d.conditions))
            return Issue::InvalidSource;
    }
    if (!detail::valid_name(s.name)) return Issue::InvalidClass;
    if (s.clearance_um && !nonnegative(*s.clearance_um)) return Issue::InvalidQuantity;
    if (const auto* power = std::get_if<Power>(&s.values)) {
        if (power->copper.unit.empty() || power->copper.value == 0) return Issue::MissingCopper;
        v.amps = convert(power->load, {{"A", 1}, {"mA", 0.001}});
        v.thickness = convert(power->copper, {{"um", 1}, {"oz/ft2", kCopperOzToUm}});
        if (!positive(v.amps) || !positive(v.thickness) || !positive(power->rise_c))
            return Issue::InvalidQuantity;
    } else {
        const auto& signal = std::get<Signal>(s.values);
        v.hz = convert(signal.frequency, {{"Hz", 1}, {"kHz", 1e3}, {"MHz", 1e6}, {"GHz", 1e9}});
        v.ps = convert(signal.edge, {{"ps", 1}, {"ns", 1e3}});
        if (!positive(v.hz) || !positive(v.ps) || !positive(5e11 / v.ps))
            return Issue::InvalidQuantity;
    }
    return {};
}

// Check uniqueness even if only one of two duplicate UUIDs matches the old net.
std::optional<Issue> locate(const KiCadPcb& pcb, const Object& o, std::optional<double>& width) {
    if (!valid(o)) return Issue::MissingOrDuplicate;
    const auto uuid = o.key.substr(o.key.find(':') + 1);
    std::vector<Object> matches;
    if (o.key.starts_with("pin:")) {
        for (const auto& fp : pcb.footprints)
            for (const auto& pin : fp.pads)
                if (pin.uuid == uuid)
                    matches.push_back(identify(pin, pin.on_layer(o.layer) ? o.layer : ""));
    } else {
        for (const auto& trace : pcb.segments) {
            if (trace.uuid != uuid) continue;
            matches.push_back(identify(trace));
            width = trace.width_um;
        }
    }
    if (matches.size() != 1) return Issue::MissingOrDuplicate;
    if (matches.front().net != o.net) return Issue::NetChanged;
    const auto* layer = pcb.find_layer(o.layer);
    if (matches.front() != o || !layer || !layer->is_copper) return Issue::BindingChanged;
    return {};
}

}  // namespace

void Setting::propose(Datasheet evidence) {
    confirmed = false;
    datasheet = std::move(evidence);
}

Object identify(const KiCadPad& pin, std::string layer) {
    return {"pin:" + pin.uuid, pin.net_name, std::move(layer),
            std::to_string(pin.footprint_ref.size()) + ":" + pin.footprint_ref + ":" + pin.pad_number};
}

Object identify(const KiCadSegment& trace) {
    const auto point = [](Vec2 p) { return number(p.x) + "," + number(p.y); };
    auto a = point(trace.start_um), b = point(trace.end_um);
    if (b < a) std::swap(a, b);
    return {"trace:" + trace.uuid, trace.net_name, trace.layer, a + "/" + b};
}

Report evaluate(const KiCadPcb& pcb, const Object& selection, const Tags& tags,
                const Defaults& defaults, const Floors& floors, const SignalHandlers& handlers) {
    Report report;
    const auto reject = [&](Issue issue) {
        report.issues.push_back(issue);
        return report;
    };
    const auto local = tags.find(selection.key);
    const auto fallback = defaults.find(selection.net);
    if (local == tags.end() && fallback == defaults.end()) return report;
    const auto& o = local == tags.end() ? selection : local->second.object;
    std::optional<double> width;
    if (auto error = locate(pcb, o, width)) return reject(*error);
    if (selection != o) return reject(Issue::BindingChanged);

    const Setting* s = nullptr;
    Origin origin = Origin::ObjectTag;
    Values v;
    if (local != tags.end()) {
        s = &local->second.setting;
        if (auto error = validate(*s, v)) return reject(*error);
        if (!s->confirmed) {
            report.issues.push_back(Issue::Unconfirmed);
            s = nullptr;
        }
    }
    if (!s) {
        if (fallback == defaults.end()) return report;
        origin = Origin::NetDefault;
        s = &fallback->second;
        if (auto error = validate(*s, v)) return reject(*error);
        if (!s->confirmed) return reject(Issue::Unconfirmed);
    }

    if (!nonnegative(floors.min_clearance_um) || !nonnegative(floors.min_current_a) ||
        !nonnegative(floors.min_width_um) || !positive(floors.max_rise_c))
        return reject(Issue::InvalidFloors);
    const double clearance = s->clearance_um.value_or(floors.min_clearance_um);
    if (clearance < floors.min_clearance_um) return reject(Issue::ClearanceFloor);
    const auto record = [&](Rule rule, Status status) {
        report.rules.push_back({o, origin, rule, status});
    };
    if (const auto* power = std::get_if<Power>(&s->values)) {
        if (v.amps < floors.min_current_a) return reject(Issue::CurrentFloor);
        if (power->rise_c > floors.max_rise_c) return reject(Issue::ThermalFloor);
        const auto* copper = pcb.stackup.find_copper(o.layer);
        if (copper && copper->thickness_um &&
            (!positive(*copper->thickness_um) || v.thickness > *copper->thickness_um))
            return reject(Issue::CopperConflict);
        CurrentSizingConfig cfg;
        cfg.delta_t_c = power->rise_c;
        const bool outer = pcb.is_outer_copper_layer(o.layer);
        report.sizing = required_width_um(v.amps, v.thickness, outer, cfg);
        if (!report.sizing->resolved) return reject(Issue::SizingUnresolved);
        report.required_width_um = std::max(floors.min_width_um, report.sizing->width_um);
        const bool too_narrow = width && (!positive(*width) || *width < *report.required_width_um);
        record(Rule::DcWidth, too_narrow ? Status::Failed : Status::Applied);
        // A pin requests a width for its branch. Only a real trace has a
        // measured cross section for the inverse current check.
        if (width) {
            const auto capacity = ampacity_a(*width, v.thickness, outer, cfg);
            if (capacity.resolved) report.capacity_a = capacity.current_a;
        }
        if (!report.capacity_a) record(Rule::DcCurrent, Status::Unsupported);
        else record(Rule::DcCurrent, *report.capacity_a >= v.amps ? Status::Applied : Status::Failed);
    } else {
        if (floors.min_current_a > 0) return reject(Issue::CurrentFloor);
        const SignalTarget target{o, s->name, v.hz, v.ps, 5e11 / v.ps};
        for (auto rule : {Rule::Length, Rule::BendAngle, Rule::Impedance, Rule::ReturnPath}) {
            const auto handler = handlers.find(rule);
            record(rule, handler != handlers.end() && handler->second
                             ? handler->second(target) : Status::Unsupported);
        }
    }
    report.clearance_um = clearance;
    return report;
}

namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid object electrical class sidecar");
}

std::string quote(std::string_view value) {
    require(detail::valid_name(value));
    std::string result = "\"";
    for (char c : value) {
        if (c == '"' || c == '\\') result += '\\';
        result += c;
    }
    result += '"';
    return result;
}

std::string quantity(const Quantity& q) {
    return "[" + number(q.value) + "," + quote(q.unit) + "]";
}

std::string encode(const Tag& tag) {
    const auto& o = tag.object;
    const auto& s = tag.setting;
    Values v;
    require(valid(o) && !validate(s, v));
    std::string json = "{\"net\":" + quote(o.net) + ",\"layer\":" + quote(o.layer) +
                       ",\"binding\":" + quote(o.binding) + ",\"class\":" + quote(s.name);
    json += s.confirmed ? ",\"confirmed\":true" : ",\"confirmed\":false";
    json += ",\"clearance_um\":" + (s.clearance_um ? number(*s.clearance_um) : "null");
    json += ",\"datasheet\":";
    if (s.datasheet) {
        const auto& d = *s.datasheet;
        json += "{\"source\":" + quote(d.source) + ",\"citation\":" + quote(d.citation) +
                ",\"conditions\":" + quote(d.conditions) + ",\"rating\":\"operating\"}";
    } else {
        json += "null";
    }
    if (const auto* p = std::get_if<Power>(&s.values)) {
        json += ",\"power\":{\"load\":" + quantity(p->load) + ",\"copper\":" +
                quantity(p->copper) + ",\"rise_c\":" + number(p->rise_c);
    } else {
        const auto& signal = std::get<Signal>(s.values);
        json += ",\"signal\":{\"frequency\":" + quantity(signal.frequency) +
                ",\"edge\":" + quantity(signal.edge);
    }
    return json + "}}";
}

const Json& field(const Json& j, const char* name, Kind kind) {
    auto it = j.obj_val.find(name);
    require(it != j.obj_val.end() && it->second.kind == kind);
    return it->second;
}

std::string string_field(const Json& j, const char* name) {
    return field(j, name, Kind::String).str_val;
}

Quantity read_quantity(const Json& j, const char* name) {
    const auto& a = field(j, name, Kind::Array).arr_val;
    require(a.size() == 2 && a[0].kind == Kind::Number && a[1].kind == Kind::String);
    return {a[0].num_val, a[1].str_val};
}

Tag decode(const std::string& key, const Json& j) {
    require(j.obj_val.size() == 8 && j.obj_val.contains("clearance_um") && j.obj_val.contains("datasheet"));
    Tag tag;
    tag.object = {key, string_field(j, "net"), string_field(j, "layer"), string_field(j, "binding")};
    auto& s = tag.setting;
    s.name = string_field(j, "class");
    s.confirmed = field(j, "confirmed", Kind::Bool).bool_val;
    if (j.obj_val.at("clearance_um").kind != Kind::Null)
        s.clearance_um = field(j, "clearance_um", Kind::Number).num_val;
    const auto& d = j.obj_val.at("datasheet");
    if (d.kind != Kind::Null) {
        require(d.obj_val.size() == 4 && string_field(d, "rating") == "operating");
        s.datasheet = Datasheet{string_field(d, "source"), string_field(d, "citation"),
                                string_field(d, "conditions"), Rating::Operating};
    }
    if (j.obj_val.contains("power")) {
        const auto& p = field(j, "power", Kind::Object);
        require(p.obj_val.size() == 3);
        s.values = Power{read_quantity(p, "load"), read_quantity(p, "copper"),
                         field(p, "rise_c", Kind::Number).num_val};
    } else {
        const auto& signal = field(j, "signal", Kind::Object);
        require(signal.obj_val.size() == 2);
        s.values = Signal{read_quantity(signal, "frequency"), read_quantity(signal, "edge")};
    }
    Values v;
    require(valid(tag.object) && !validate(s, v));
    return tag;
}

}  // namespace

void save(const std::filesystem::path& path, const Tags& tags) {
    detail::FileUpdate file(path);
    std::string json = "{\"version\":1,\"objects\":{";
    for (const auto& [key, tag] : tags) {
        require(key == tag.object.key);
        if (json.back() != '{') json += ',';
        json += "\n" + quote(key) + ":" + encode(tag);
    }
    json += "\n}}\n";
    file.candidate = &json;
    detail::publish_files({&file, 1}, {});
}

Tags load(const std::filesystem::path& path) {
    const detail::FileUpdate file(path);
    if (!file.original) throw std::runtime_error("Missing object electrical class sidecar");
    Json j;
    std::string error;
    if (!detail::StrictJsonParser(*file.original).parse(j, error))
        throw std::invalid_argument(error);
    require(j.obj_val.size() == 2 && field(j, "version", Kind::Number).num_val == 1);
    Tags tags;
    for (const auto& [key, value] : field(j, "objects", Kind::Object).obj_val)
        tags.emplace(key, decode(key, value));
    return tags;
}

}  // namespace kr::electrical

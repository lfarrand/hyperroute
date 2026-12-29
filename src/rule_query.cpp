// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/cli.hpp"
#include "kr/dru_rules.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

namespace kr {
namespace {

using Limits = std::map<std::string, double>;

class ConstraintSets {
public:
    explicit ConstraintSets(const rule_json::Value& sets) : sets_(sets) {}

    const Limits& resolve(const std::string& name) {
        using namespace rule_json;
        if (auto i = done_.find(name); i != done_.end()) return i->second;
        if (!pending_.insert(name).second) throw std::invalid_argument("constraint set cycle at " + name);
        if (pending_.size() > 64) throw std::invalid_argument("constraint set inheritance exceeds 64 levels");
        const auto& set = get(sets_, name, Kind::Object);
        fields(set, {"extends", "clearance_um", "track_width_um"});
        Limits limits;
        auto add = [&](const std::string& key, double value) {
            if (value <= 0) throw std::invalid_argument("non-positive " + key + " in " + name);
            auto [i, fresh] = limits.emplace(key, value);
            if (!fresh && i->second != value)
                throw std::invalid_argument("conflicting " + key + " in " + name);
        };
        if (set.obj_val.contains("extends"))
            for (const auto& parent : get(set, "extends", Kind::Array).arr_val)
                for (const auto& [key, value] : resolve(text(parent))) add(key, value);
        for (const auto& [key, value] : set.obj_val)
            if (key != "extends") add(key, get(set, key, Kind::Number).num_val);
        if (limits.empty()) throw std::invalid_argument("empty constraint set: " + name);
        pending_.erase(name);
        return done_.emplace(name, std::move(limits)).first->second;
    }

private:
    const rule_json::Value& sets_;
    std::set<std::string> pending_;
    std::map<std::string, Limits> done_;
};

struct Object {
    int net = -1;
    DruItemType type = DruItemType::Track;
    std::string pad, reference;
    std::optional<Vec2> point;
    std::optional<std::pair<Vec2, Vec2>> segment;
    std::uint64_t mask = 0;
};

Object locate(const KiCadPcb& pcb, const DruRuleEngine& engine, const std::string& spec, int layer) {
    const auto sep = spec.find(':');
    if (sep == std::string::npos || sep + 1 == spec.size()) throw std::invalid_argument("expected kind:ID");
    const auto kind = spec.substr(0, sep), id = spec.substr(sep + 1);
    Object obj;
    bool found = false;
    auto match = [&](const auto& item, DruItemType type, const std::vector<std::string>& layers) {
        if (found) throw std::invalid_argument("ambiguous object: " + spec);
        found = true;
        obj.net = engine.net_index(item.net_name);
        obj.type = type;
        for (const auto& name : layers) obj.mask |= dru_layer_mask(name, pcb.copper_layer_names());
        if (!layers.empty() && !(obj.mask & (std::uint64_t{1} << layer)))
            throw std::invalid_argument("object is not on the requested layer: " + spec);
    };
    if (kind == "net") {
        obj.net = engine.net_index(id);
        found = obj.net >= 0;
    } else if (kind == "track") {
        for (const auto& t : pcb.segments) if (t.uuid == id) {
            match(t, DruItemType::Track, {t.layer});
            obj.segment = {t.start_um, t.end_um};
        }
    } else if (kind == "pad") {
        for (const auto& fp : pcb.footprints) for (const auto& p : fp.pads) if (p.uuid == id) {
            match(p, DruItemType::Pad, p.copper_layers);
            obj.point = p.position_um;
            obj.pad = id;
            obj.reference = fp.reference;
        }
    } else if (kind == "via") {
        for (const auto& v : pcb.vias) if (v.uuid == id) {
            match(v, DruItemType::Via, v.span_layers);
            obj.point = v.position_um;
        }
    } else if (kind == "region") {
        for (const auto& z : pcb.zones) if (z.uuid == id && !z.outline_um.empty()) {
            match(z, DruItemType::Zone, z.layers);
            obj.point = z.outline_um.front();
        }
    }
    if (!found) throw std::invalid_argument("unknown object: " + spec);
    return obj;
}

}  // namespace

std::string constraint_set_rules(std::string_view json, std::vector<int>* binding_lines) {
    using namespace rule_json;
    const auto root = parse(json, {"schema_version", "sets", "apply"});
    const auto& sets = get(root, "sets", Kind::Object);
    ConstraintSets resolver(sets);
    // Validate even unused sets, in name order. A diamond can repeat an identical value.
    for (const auto& entry : sets.obj_val) resolver.resolve(entry.first);
    std::ostringstream result;
    result.imbue(std::locale::classic());
    result << std::setprecision(std::numeric_limits<double>::max_digits10);
    std::set<std::tuple<std::string, std::string, std::string>> scopes;
    const auto& apply = get(root, "apply", Kind::Array).arr_val;
    if (apply.empty()) throw std::invalid_argument("no constraint set bindings");
    std::size_t offset = 0;
    int line = 1;
    for (const auto& binding : apply) {
        fields(binding, {"set", "layer", "condition"});
        const auto& name = text(binding, "set");
        const auto layer = binding.obj_val.contains("layer") ? text(binding, "layer") : "";
        const auto condition = binding.obj_val.contains("condition") ? text(binding, "condition") : "";
        if (binding_lines) {
            for (; offset < binding.byte_start; ++offset) if (json[offset] == '\n') ++line;
            binding_lines->push_back(line);
        }
        result << "\n(rule " << quote_kicad_string("set:" + name);
        if (!layer.empty())
            result << " (layer " << (layer == "outer" || layer == "inner" ? layer : quote_kicad_string(layer)) << ")";
        if (!condition.empty()) result << " (condition " << quote_kicad_string(condition) << ")";
        for (const auto& [key, value] : resolver.resolve(name)) {
            if (!scopes.emplace(layer, condition, key).second)
                throw std::invalid_argument("conflicting constraint set bindings for " + key);
            result << " (constraint " << key.substr(0, key.size() - 3) << " (min " << value << "um))";
        }
        result << ")";
    }
    return result.str();
}

int explain_rule_cli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    if ((args.size() != 5 && args.size() != 6) ||
        (args[2] != "clearance" && !(args[2] == "track_width" && args.size() == 5))) {
        err << "Usage: hyperroute --explain-rule BOARD clearance|track_width LAYER kind:ID [kind:ID]\n";
        return kExitUsage;
    }
    try {
        const auto pcb = read_kicad_pcb_file(args[1]);
        const auto rules = load_kicad_design_rules(args[1]);
        DruEngineConfig config;
        config.raw_dru_text = load_companion_dru_text(args[1]);
        const auto engine = DruRuleEngine::compile(pcb, rules, config);
        if (!engine.ok()) throw std::invalid_argument(engine.errors().front());
        const int layer = engine.layer_index(args[3]);
        if (layer < 0) throw std::invalid_argument("unknown copper layer: " + args[3]);
        const auto a = locate(pcb, engine, args[4], layer);
        if (args[2] == "track_width") {
            out << engine.explain_rule(WidthQuery{a.net, layer, a.type, a.point, a.segment}).to_json() << '\n';
        } else {
            ClearanceQuery q;
            q.layer_idx = layer;
            q.single_net = args.size() == 5;
            const auto b = q.single_net ? Object{} : locate(pcb, engine, args[5], layer);
            q.net_a = a.net;
            q.net_b = b.net;
            q.type_a = a.type;
            q.type_b = b.type;
            q.point_um = a.point;
            q.point_b_um = b.point;
            q.segment_um = a.segment;
            q.segment_b_um = b.segment;
            q.pad_uuid_a = a.pad;
            q.pad_uuid_b = b.pad;
            q.footprint_ref_a = a.reference;
            q.footprint_ref_b = b.reference;
            q.layer_mask_a = a.mask;
            q.layer_mask_b = b.mask;
            out << engine.explain_rule(q).to_json() << '\n';
        }
        return kExitOk;
    } catch (const std::exception& e) {
        err << "Cannot explain rule: " << e.what() << '\n';
        return kExitError;
    }
}

}  // namespace kr

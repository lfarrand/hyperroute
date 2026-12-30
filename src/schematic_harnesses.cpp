// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_harnesses.hpp"

#include "rule_json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

bool identifier(std::string_view name) {
    return !name.empty() && name.find_first_not_of(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == std::string_view::npos;
}

bool label(std::string_view name) {
    return !name.empty() && std::none_of(name.begin(), name.end(), [](unsigned char c) {
        return c <= 32 || c == 127 || c == '{' || c == '}';
    });
}

std::string indexed(const std::string& id, unsigned bit, unsigned width) {
    return width == 1 ? id : id + "[" + std::to_string(bit) + "]";
}

std::string pin_type(const std::string& direction, bool reverse, const std::string& type) {
    if (direction == "passive") return direction;
    if (direction == "inout") return "bidirectional";
    const bool output = (direction == "out") != reverse;
    if (type == "power") return output ? "power_out" : "power_in";
    return output ? "output" : "input";
}

bool drives(const std::string& type) {
    return type == "output" || type == "power_out";
}

}  // namespace

std::string SchematicParameterScope::expand(std::string_view expression) const {
    std::set<std::string> active;
    HarnessParameters cache;
    const auto substitute = [&](auto& self, std::string_view input) -> std::string {
        std::string result;
        while (!input.empty()) {
            const auto start = input.find("${");
            const auto literal = input.substr(0, start);
            require(literal.size() <= 65536 - result.size(), "Parameter expansion too large");
            result += literal;
            if (start == input.npos) break;
            input.remove_prefix(start + 2);
            const auto end = input.find('}');
            const std::string key(input.substr(0, end));
            require(end != input.npos && identifier(key), "Malformed parameter " + key);
            if (!cache.contains(key)) {
                require(active.insert(key).second, "Cyclic parameter " + key);
                require(active.size() <= 128, "Parameter nesting limit at " + key);
                for (const auto* scope : {&instance, &sheet, &project}) {
                    if (const auto it = scope->find(key); it != scope->end()) {
                        cache.emplace(key, self(self, it->second));
                        break;
                    }
                }
                require(cache.contains(key), "Undefined parameter " + key);
                active.erase(key);
            }
            result += cache.at(key);
            require(result.size() <= 65536, "Parameter expansion too large at " + key);
            input.remove_prefix(end + 1);
        }
        return result;
    };
    return substitute(substitute, expression);
}

SignalHarnessResolver::SignalHarnessResolver(std::string_view json) {
    using namespace rule_json;
    const auto root = parse(json, {"schema_version", "bundles"});
    const auto& bundles = get(root, "bundles", Kind::Object).obj_val;
    require(!bundles.empty(), "Empty harness schema");
    std::set<std::string> active;
    const auto compile = [&](auto& self, const std::string& type) -> const Contract& {
        if (types_.contains(type)) return types_.at(type);
        require(identifier(type) && bundles.contains(type), "Unknown bundle " + type);
        require(active.insert(type).second, "Recursive bundle " + type);
        require(active.size() <= 64, "Bundle nesting limit at " + type);
        const auto& members = bundles.at(type);
        require(members.kind == Kind::Array && !members.arr_val.empty(), "Empty bundle " + type);
        Contract contract;
        std::set<std::string> ids, names;
        std::size_t lanes = 0;
        const auto add = [&](const std::string& key, const Member& member) {
            lanes += member.width;
            require(lanes <= 65536, "Bundle too wide " + type);
            contract.emplace(key, member);
        };
        for (const auto& item : members.arr_val) {
            const auto& id = text(item, "id");
            const auto& name = text(item, "name");
            const auto where = type + "." + id;
            require(identifier(id) && ids.insert(id).second, "Invalid or duplicate ID " + where);
            require(identifier(name) && names.insert(name).second, "Invalid or duplicate name " + where);
            if (item.obj_val.contains("bundle")) {
                fields(item, {"id", "name", "bundle"});
                for (const auto& [child, leaf] : self(self, text(item, "bundle"))) {
                    auto nested = leaf;
                    nested.name = name + "." + leaf.name;
                    if (!leaf.pair.empty()) nested.pair = id + "." + leaf.pair;
                    add(id + "." + child, nested);
                }
                continue;
            }
            fields(item, {"id", "name", "width", "direction", "electrical_type", "pair", "net_class"});
            const auto& width = get(item, "width", Kind::Number);
            require(width.is_int && width.int_val > 0 && width.int_val <= 65536, "Invalid width " + where);
            const auto& dir = text(item, "direction");
            require(dir == "in" || dir == "out" || dir == "inout" || dir == "passive",
                    "Invalid direction " + where);
            const auto& signal = text(item, "electrical_type");
            const bool diff = signal == "diff+" || signal == "diff-";
            require(diff || identifier(signal), "Invalid electrical type " + where);
            const auto pair = item.obj_val.contains("pair") ? text(item, "pair") : "";
            require(diff ? identifier(pair) : pair.empty(), "Invalid pair " + where);
            add(id, {name, dir, signal, pair, item.obj_val.contains("net_class") ? text(item, "net_class") : "",
                     static_cast<unsigned>(width.int_val)});
        }
        for (const auto& [id, member] : contract) {
            if (member.pair.empty()) continue;
            const auto peer = contract.find(member.pair);
            require(peer != contract.end() && peer->second.pair == id &&
                    peer->second.electrical_type != member.electrical_type &&
                    peer->second.width == member.width && peer->second.direction == member.direction,
                    "Invalid differential pair " + type + "." + id);
        }
        active.erase(type);
        return types_.emplace(type, std::move(contract)).first->second;
    };
    for (const auto& [name, unused] : bundles) compile(compile, name);
}

HarnessExpansion SignalHarnessResolver::resolve(const std::vector<HarnessBinding>& bindings) const {
    using Node = std::pair<std::string, std::string>;
    HarnessExpansion result;
    std::map<std::string, std::set<Node>> nodes;
    std::map<Node, ErcPinId> owners;
    std::map<std::pair<std::string, std::string>, const HarnessPort*> ports;
    std::map<std::pair<SchematicRule, std::string>, std::string> rules;
    std::map<std::string, std::string> shared;
    std::set<std::string> instances;
    for (const auto& binding : bindings) {
        const auto expand = [&](const std::string& value, const std::string& where) {
            try {
                return binding.parameters.expand(value);
            } catch (const std::invalid_argument& e) {
                throw std::invalid_argument(where + ": " + e.what());
            }
        };
        const auto instance = expand(binding.instance, binding.instance);
        require(label(instance) && instances.insert(instance).second, "Invalid or repeated instance " + instance);
        const auto& a = binding.first;
        const auto& b = binding.second;
        const auto location = [&](const HarnessPort& port) {
            return instance + " " + port.sheet + "/" + port.port;
        };
        const auto validate = [&](const HarnessPort& port) -> const Contract& {
            const auto where = location(port);
            require(!port.sheet.empty() && !port.port.empty(), "Missing sheet or port " + where);
            require(types_.contains(port.type), "Unknown type " + where + " " + port.type);
            const auto key = std::make_pair(port.sheet, port.port);
            const auto [existing, added] = ports.emplace(key, &port);
            require(added || *existing->second == port, "Conflicting port " + where);
            const auto& contract = types_.at(port.type);
            for (const auto& [id, pins] : port.pins)
                require(contract.contains(id), "Extra member " + where + "." + id);
            for (const auto& [id, leaf] : contract) {
                const auto it = port.pins.find(id);
                require(it != port.pins.end() && it->second.size() == leaf.width,
                        "Missing member or width mismatch " + where + "." + id);
            }
            return contract;
        };
        const auto& left = validate(a);
        const auto& right = validate(b);
        require(a.sheet != b.sheet || a.port != b.port, "Self binding " + location(a));
        for (const auto& [id, leaf] : right)
            require(left.contains(id), "Missing member " + location(a) + "." + id);

        std::map<std::string, std::string> names;
        for (const auto& [id, leaf] : left) {
            const auto where = location(b) + "." + id;
            require(right.contains(id), "Missing member " + where);
            const auto& peer = right.at(id);
            require(leaf.name == peer.name && leaf.width == peer.width &&
                    leaf.electrical_type == peer.electrical_type && leaf.pair == peer.pair,
                    "Harness type mismatch " + where);
            const auto first = pin_type(leaf.direction, a.reverse, leaf.electrical_type);
            const auto second = pin_type(peer.direction, b.reverse, peer.electrical_type);
            require(first == pin_type(peer.direction, !b.reverse, peer.electrical_type),
                    "Incompatible directions " + where);
            for (unsigned i = 0; i < leaf.width; ++i) {
                const auto key = indexed(id, i, leaf.width);
                const auto alias = binding.net_names.find(key);
                const bool explicit_name = alias != binding.net_names.end();
                const auto net = explicit_name ? expand(alias->second, instance + "." + key) :
                    instance + "." + indexed(leaf.name, i, leaf.width);
                require(label(net), "Invalid net " + instance + "." + key);
                names.emplace(key, net);
                const auto attach = [&](const HarnessPort& port, const std::string& direction) {
                    const auto& pin = port.pins.at(id)[i];
                    const auto path = location(port) + "." + key;
                    require(pin.index == i && !pin.reference.empty() && !pin.number.empty(),
                            "Invalid pin or reversed index " + path);
                    ErcPinId endpoint{port.sheet, pin.reference, pin.number};
                    const Node node{pin.reference, pin.number};
                    require(owners.emplace(node, endpoint).first->second == endpoint,
                            "Ambiguous netlist endpoint " + path);
                    const ErcPin data{net, direction, false, key, leaf.electrical_type, leaf.width};
                    const auto [it, inserted] = result.pins.emplace(endpoint, data);
                    require(inserted || it->second == data, "Conflicting pin " + path);
                    return endpoint;
                };
                const auto source = attach(a, first);
                const auto target = attach(b, second);
                auto& group = nodes[net];
                const Node one{source.reference, source.number}, two{target.reference, target.number};
                require(one != two, "Shorted member " + where);
                // Fan-out requires an explicit name and the very same driving pin.
                if (!group.empty()) {
                    require(explicit_name && shared.contains(net) && shared.at(net) == key &&
                            ((drives(first) && group.contains(one) && !group.contains(two)) ||
                             (drives(second) && group.contains(two) && !group.contains(one))),
                            "Ambiguous shared net " + net + " at " + where);
                }
                if (explicit_name) shared.emplace(net, key);
                group.insert(one);
                group.insert(two);
                result.members.push_back({instance, key, net, source, target});
            }
        }
        for (const auto& [key, unused] : binding.net_names)
            require(names.contains(key), "Unknown remap " + instance + "." + key);

        const auto lower = [&](SchematicRule kind, const std::string& id, const std::string& expression) {
            const auto where = instance + "." + id;
            require(left.contains(id), "Unknown directive member " + where);
            const auto& leaf = left.at(id);
            auto value = expand(expression, where);
            if (kind == SchematicRule::DiffPair) {
                require(leaf.electrical_type == "diff+" && leaf.pair == value, "Invalid pair " + where);
            } else if (kind == SchematicRule::NetClass) {
                require(label(value), "Invalid net class " + where);
            } else {
                unsigned n = 0;
                const auto end = value.data() + value.size();
                const auto parsed = std::from_chars(value.data(), end, n);
                require(parsed.ec == std::errc{} && parsed.ptr == end && n > 0, "Invalid limit " + where);
                value = std::to_string(n);
            }
            for (unsigned i = 0; i < leaf.width; ++i) {
                const auto& net = names.at(indexed(id, i, leaf.width));
                const auto& target = kind == SchematicRule::DiffPair ?
                    names.at(indexed(value, i, leaf.width)) : value;
                const auto it = rules.emplace(std::make_pair(kind, net), target).first;
                require(it->second == target, "Conflicting directives " + where + " on " + net);
            }
        };
        for (const auto& [id, leaf] : left) {
            if (leaf.electrical_type == "diff+") lower(SchematicRule::DiffPair, id, leaf.pair);
            for (const auto* member : {&leaf, &right.at(id)})
                if (!member->net_class.empty()) lower(SchematicRule::NetClass, id, member->net_class);
        }
        for (const auto& rule : binding.directives) lower(rule.kind, rule.member, rule.value);
    }
    std::sort(result.members.begin(), result.members.end(), [](const auto& x, const auto& y) {
        return std::tie(x.instance, x.member) < std::tie(y.instance, y.member);
    });
    for (const auto& [net, pins] : nodes) result.nets.push_back({net, {pins.begin(), pins.end()}});
    for (const auto& [key, value] : rules) result.constraints.push_back({key.first, key.second, value});
    return result;
}

namespace {

using Findings = IncrementalLiveErc::Findings;

LiveErcFinding unconnected(const ErcPinId& id, const ErcPin& pin) {
    return {LiveErcIssue::UnconnectedPin, id, {}, pin.member};
}

bool dangling(const ErcPin& pin) {
    return pin.net.empty() && !pin.no_connect && pin.electrical_type != "no_connect";
}

Findings check_net(const ErcPins& group) {
    Findings issues;
    std::size_t drivers = 0;
    bool power = false, bidirectional = false, mismatch = false;
    const ErcPin* contract = nullptr;
    for (const auto& [id, pin] : group) {
        const auto& type = pin.electrical_type;
        if (drives(type)) ++drivers;
        if (type == "power_out") power = true;
        if (type == "bidirectional" || type == "tri_state") bidirectional = true;
        if (pin.member.empty()) continue;
        if (!contract) contract = &pin;
        if (contract->member != pin.member || contract->signal_type != pin.signal_type ||
            contract->width != pin.width) mismatch = true;
    }
    for (const auto& [id, pin] : group) {
        const auto report = [&](LiveErcIssue issue) {
            issues.insert({issue, id, pin.net, pin.member});
        };
        const auto& type = pin.electrical_type;
        if (drivers > 1 && drives(type)) report(LiveErcIssue::OutputConflict);
        if (!drivers && !bidirectional && type == "input") report(LiveErcIssue::UndrivenInput);
        if (!power && type == "power_in") report(LiveErcIssue::FloatingPower);
        if (mismatch && !pin.member.empty()) report(LiveErcIssue::HarnessMismatch);
    }
    return issues;
}

}  // namespace

ErcPins IncrementalLiveErc::from_netlist(const ExtractedSchematicNetlist& netlist,
                                         const std::set<ErcPinId>& no_connects) {
    ErcPins pins;
    for (const auto& component : netlist.components) {
        for (const auto& pin : component.pins) {
            ErcPinId id{component.sheetname, component.reference, pin.number};
            ErcPin data{pin.net_name, pin.electrical_type, no_connects.contains(id)};
            const auto [it, inserted] = pins.emplace(id, data);
            require(inserted || it->second == data,
                    "Conflicting pin " + id.sheet + " " + id.reference + "." + id.number);
        }
    }
    return pins;
}

IncrementalLiveErc::Findings IncrementalLiveErc::batch(const ErcPins& pins) {
    Findings result;
    std::map<std::string, ErcPins> nets;
    for (const auto& [id, pin] : pins) {
        if (dangling(pin)) result.insert(unconnected(id, pin));
        if (!pin.net.empty()) nets[pin.net].emplace(id, pin);
    }
    for (const auto& [net, group] : nets) result.merge(check_net(group));
    return result;
}

IncrementalLiveErc::IncrementalLiveErc(const ErcPins& pins) {
    apply(Delta(pins.begin(), pins.end()));
}

const IncrementalLiveErc::Findings& IncrementalLiveErc::apply(const Delta& changes) {
    checked_nets_.clear();
    checked_sheets_.clear();
    for (const auto& [id, next] : changes) {
        const auto old = pins_.find(id);
        if (old != pins_.end()) {
            const auto& pin = old->second;
            if (next && *next == pin) continue;
            if (dangling(pin)) findings_.erase(unconnected(id, pin));
            if (!pin.net.empty()) {
                checked_nets_.insert(pin.net);
                nets_.at(pin.net).erase(id);
            }
            pins_.erase(old);
        } else if (!next) {
            continue;
        }
        checked_sheets_.insert(id.sheet);
        if (!next) continue;
        pins_.emplace(id, *next);
        if (dangling(*next)) findings_.insert(unconnected(id, *next));
        if (!next->net.empty()) {
            checked_nets_.insert(next->net);
            nets_[next->net].emplace(id, *next);
        }
    }
    for (const auto& net : checked_nets_) {
        auto& cached = by_net_[net];
        for (const auto& finding : cached) findings_.erase(finding);
        const auto& group = nets_.at(net);
        if (group.empty()) {
            by_net_.erase(net);
            nets_.erase(net);
            continue;
        }
        for (const auto& [id, pin] : group) checked_sheets_.insert(id.sheet);
        cached = check_net(group);
        findings_.insert(cached.begin(), cached.end());
    }
    return findings_;
}

namespace {

std::string decimal(double value) {
    char buffer[48];
    const auto r = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::fixed, 6);
    require(std::isfinite(value) && r.ec == std::errc{}, "Invalid overlay coordinate");
    return {buffer, r.ptr};
}

std::string pdf_page(double width, double height, const std::string& stream) {
    const std::string objects[] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        "<< /Type /Page /Parent 2 0 R /Resources << >> /MediaBox [0 0 " +
            decimal(width * 72 / 25.4) + " " + decimal(height * 72 / 25.4) + "] /Contents 4 0 R >>",
        "<< /Length " + std::to_string(stream.size()) + " >>\nstream\n" + stream + "endstream"
    };
    std::string pdf = "%PDF-1.4\n", xref = "xref\n0 5\n0000000000 65535 f \n";
    unsigned id = 0;
    for (const auto& object : objects) {
        const auto offset = std::to_string(pdf.size());
        require(offset.size() <= 10, "Overlay too large");
        xref += std::string(10 - offset.size(), '0') + offset + " 00000 n \n";
        pdf += std::to_string(++id) + " 0 obj\n" + object + "\nendobj\n";
    }
    return pdf + xref + "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n" +
           std::to_string(pdf.size()) + "\n%%EOF\n";
}

void plot(VariantSchematic& view, double width, double height) {
    require(width > 0 && height > 0, "Invalid overlay dimensions");
    std::vector<DrawingBounds> bounds;
    auto strokes = view.overlay.strokes;
    const auto audit = audit_sheet(view.overlay, bounds, &strokes);
    if (!audit.unavailable.empty()) throw std::invalid_argument(audit.unavailable.front());
    const auto w = decimal(width), h = decimal(height);
    view.svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + w + "mm\" height=\"" + h +
               "mm\" viewBox=\"0 0 " + w + " " + h + "\" fill=\"none\" stroke-linecap=\"round\">\n";
    std::string stream = "2.834646 0 0 -2.834646 0 " + decimal(height * 72 / 25.4) + " cm 1 J\n";
    std::string previous;
    for (const auto& stroke : strokes) {
        if (previous != stroke.id) {
            if (!previous.empty()) view.svg += "\"/>\n";
            previous = stroke.id;
            const bool dnp = previous.starts_with("DNP/");
            view.svg += "<path aria-label=\"";
            for (char c : previous) {
                if (c == '&') view.svg += "&amp;";
                else if (c == '<') view.svg += "&lt;";
                else if (c == '"') view.svg += "&quot;";
                else view.svg += c;
            }
            view.svg += dnp ? "\" stroke=\"#ac2519" : "\" stroke=\"#006d70";
            view.svg += "\" stroke-width=\"" + decimal(stroke.width) + "\" d=\"";
            stream += dnp ? "0.67 0.15 0.1 RG " : "0 0.43 0.44 RG ";
            stream += decimal(stroke.width) + " w\n";
        }
        const auto xy = [](schematic::Point p) { return decimal(p.x) + " " + decimal(p.y); };
        const auto a = xy(stroke.points.front()), b = xy(stroke.points.back());
        view.svg += "M" + a + "L" + b;
        stream += a + " m " + b + " l S\n";
    }
    if (!previous.empty()) view.svg += "\"/>\n";
    view.svg += "</svg>\n";
    view.pdf = pdf_page(width, height, stream);
}

}  // namespace

VariantSchematic VariantSchematicRenderer::render(const SchematicSheetSpec& base,
                                                  const AssemblyVariantReport& assembly,
                                                  std::string_view sheet_path,
                                                  double width_mm, double height_mm) {
    VariantSchematic view;
    view.sheet = base;
    view.overlay.path = sheet_path;
    view.overlay.name = assembly.variant;
    std::map<std::string, const AssemblyPart*> paths, refs;
    for (const auto& part : assembly.parts) {
        if (!part.path.empty())
            require(paths.emplace(part.path, &part).second, "Ambiguous assembly path " + part.path);
        if (!refs.emplace(part.reference, &part).second) refs[part.reference] = nullptr;
    }
    for (auto& symbol : view.sheet.symbols) {
        if (!symbol.on_board || symbol.reference.starts_with('#')) continue;
        const auto path = std::string(sheet_path) + "/" + symbol.uuid;
        const AssemblyPart* part = nullptr;
        if (!symbol.uuid.empty() && paths.contains(path)) part = paths.at(path);
        else if (refs.contains(symbol.reference)) {
            part = refs.at(symbol.reference);
            require(part && (symbol.uuid.empty() || part->path.empty()), "Ambiguous symbol " + symbol.reference);
        }
        require(part, "Missing assembly part " + symbol.reference + " " + path);
        bool alternate = symbol.value != part->value;
        symbol.reference = part->reference;
        symbol.value = part->value;
        symbol.dnp = part->dnp;
        symbol.in_bom = part->in_bom;
        bool found = false;
        for (auto& field : symbol.extra_properties) {
            if (field.key != "MPN" && field.key != "Manufacturer Part Number") continue;
            if (field.value != part->mpn) alternate = true;
            field.value = part->mpn;
            found = true;
        }
        const auto x = symbol.x_mm, y = symbol.y_mm;
        if (!found && !part->mpn.empty()) {
            SchematicProperty field;
            field.key = "MPN";
            field.value = part->mpn;
            field.hide = true;
            field.x_mm = x;
            field.y_mm = y;
            symbol.extra_properties.push_back(field);
            alternate = true;
        }
        if (!part->dnp && !alternate) continue;
        const auto id = (part->dnp ? "DNP/" : "fit/") + symbol.reference;
        if (part->dnp) {
            for (double offset : {-3.0, 3.0}) {
                schematic::Stroke cross{schematic::Ink::Note, {{x - 3, y - offset}, {x + 3, y + offset}}, 0.4};
                cross.id = id;
                view.overlay.strokes.push_back(std::move(cross));
            }
        }
        std::string text = part->dnp ? "DNP" : part->value;
        if (!part->dnp && !part->mpn.empty()) text += " " + part->mpn;
        view.overlay.texts.push_back({schematic::Ink::Note, {x, y + 4.5}, text, 1.27, false, 0.5, 0.5,
                                      {id, "", 1.1, 1.27, 0.16}});
    }
    plot(view, width_mm, height_mm);
    return view;
}

}  // namespace kr

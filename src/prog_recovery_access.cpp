// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/prog_recovery_access.hpp"

#include "aperture_check.hpp"
#include "kr/placement_io.hpp"
#include "kr/tool_access_audit.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using detail::plot_json_string;

bool blank(const std::string& s) {
    return s.find_first_not_of(" \t\r\n") == std::string::npos;
}

bool face(const std::string& side) {
    return side == "F.Cu" || side == "B.Cu";
}

bool valid(Vec2 p) {
    // Item 201 uses integral um and limits each coordinate to 100 m.
    return std::abs(p.x) <= 100000000 && std::abs(p.y) <= 100000000;
}

bool valid(Box b) {
    return valid(Vec2{b.x0, b.y0}) && valid(Vec2{b.x1, b.y1}) && b.x0 < b.x1 && b.y0 < b.y1;
}

struct Pad {
    const KiCadPad* data;
    const KiCadSExpr* layers;
};

struct Body {
    std::string reference, side;
    Box box;
    std::optional<double> height_mm;
};

bool bare_land(const KiCadFootprint& fp, const KiCadSExpr& node) {
    if (fp.pads.empty()) return false;
    if (std::all_of(fp.pads.begin(), fp.pads.end(), [](const auto& pad) {
            return pad.pad_type == "np_thru_hole";
        })) return true;
    if (fp.pads.size() != 1 || fp.pads.front().pad_type != "smd") return false;
    const auto* pad = node.find("pad");
    const auto* property = pad ? pad->find("property") : nullptr;
    return (property && property->size() > 1 && property->atom_at(1) == "pad_prop_testpoint") ||
           fp.library_id.starts_with("TestPoint:TestPoint_Pad") ||
           (fp.reference.starts_with("TP") && fp.reference.size() > 2 &&
            fp.reference.find_first_not_of("0123456789", 2) == std::string::npos);
}

// Item 345 reads placement properties. Apply the variant fields to the
// private syntax tree before either placement extraction or probe selection.
void apply_fields(KiCadSExpr& node, const AssemblyPart& part, const std::string& variant) {
    auto replace = [&](const std::string& name, const std::string& value) {
        std::erase_if(node.items, [&](const auto& field) {
            return field.is_list && field.head() == "property" && field.size() >= 2 && field.atom_at(1) == name;
        });
        auto prop = parse_kicad_sexpr("(property key \"\")");
        prop.items[1].atom = name;
        prop.items[2].atom = value;
        node.items.push_back(std::move(prop));
    };
    if (part.mpn_source.starts_with("variant[")) replace("MPN", part.mpn);
    if (variant.empty()) return;
    std::map<std::string, std::string> overrides;
    for (const auto* v : node.find_all("variant")) {
        const auto* selected = v->find("name");
        if (!selected || selected->size() < 2 || selected->atom_at(1) != variant) continue;
        for (const auto* field : v->find_all("field")) {
            const auto* key = field->find("name");
            if (!key || key->size() < 2) continue;
            const auto& name = key->atom_at(1);
            if (name != "Height" && name != "Height_mm") continue;
            const auto* value = field->find("value");
            overrides[name] = value && value->size() > 1 ? value->atom_at(1) : "";
        }
    }
    for (const auto& [key, value] : overrides) replace(key, value);
}

// Resolve the effective population on a private copy. Item 264 reads the
// footprint flags directly, whereas item 199 returns a sorted parts list.
struct AccessBoard {
    KiCadPcb pcb;
    std::map<std::string, const KiCadFootprint*> parts;
    std::map<std::string, Pad> pads;
    std::vector<Body> bodies;
    TestAccessReport probes;
    std::string probe_error, error;

    AccessBoard(const KiCadPcb& input, const ProgAccessPlan& plan, const std::string& variant) : pcb(input) {
        AssemblyVariantOptions options;
        options.project_json = plan.project_json;
        options.variant = variant;
        const auto assembly = audit_assembly_variant(input, options);
        std::map<std::size_t, KiCadFootprint*> by_index;
        for (auto& fp : pcb.footprints) by_index.emplace(fp.top_level_index, &fp);
        for (const auto& part : assembly.parts) {
            auto& fp = *by_index.at(part.top_level_index);
            fp.reference = part.reference;
            fp.dnp = part.dnp;
            if (blank(part.reference) || !parts.emplace(fp.reference, &fp).second ||
                (!part.dnp && part.package != fp.library_id)) {
                error = "Unknown or ambiguous footprint " + part.reference;
                return;
            }
            auto& node = pcb.root.items.at(part.top_level_index);
            apply_fields(node, part, variant);
            const auto raw = node.find_all("pad");
            for (std::size_t i = 0; i < fp.pads.size(); ++i) {
                const auto& pad = fp.pads[i];
                auto [it, added] = pads.emplace(fp.reference + "." + pad.pad_number,
                                               Pad{&pad, raw.at(i)->find("layers")});
                if (!added) it->second.data = nullptr;  // Ambiguous pad number.
            }
        }
        const auto placement = extract_placement_board(pcb);
        const auto heights = resolve_part_heights(pcb, placement, plan.heights);
        for (std::size_t i = 0; i < placement.parts.size(); ++i) {
            const auto& part = placement.parts[i];
            const auto& fp = *by_index.at(part.top_level_index);
            if (fp.dnp) continue;
            const auto& outline = part.body_world.empty() ? part.active_courtyard() : part.body_world;
            if (part.body_world.empty() && bare_land(fp, pcb.root.items.at(part.top_level_index))) continue;
            bodies.push_back({fp.reference, fp.layer, outline.bbox_um, heights.parts.at(i).mm});
        }
        try {
            probes = audit_test_access(pcb, plan.profile, plan.do_not_probe, plan.heights);
        } catch (const std::invalid_argument& e) {
            probe_error = e.what();
        }
    }
};

struct Pose {
    Vec2 key, origin, local_axis, board_axis;
    double handedness;

    Vec2 apply(Vec2 p) const {
        const auto delta = p - key;
        const Vec2 normal{-board_axis.y, board_axis.x};
        return origin + board_axis * dot(delta, local_axis) +
               normal * (handedness * cross(local_axis, delta));
    }
};

struct Sweep {
    std::string name, side;
    Vec2 center;
    double radius;
};

// Apply item 201 to one tool and the fixed bodies in its path. Round body
// bounds outwards. Extend the radius by the error in rounding the tool center.
std::optional<std::string> obstruction(const Sweep& path, int tip, int gap,
                                       const std::vector<const Body*>& nearby) {
    const auto x = std::lround(path.center.x), y = std::lround(path.center.y);
    const int r = static_cast<int>(std::ceil(path.radius + norm(path.center - Vec2{double(x), double(y)})));
    auto n = [](double a) { return std::to_string(static_cast<long>(a)); };
    AssemblyVariantReport tools;
    auto& tool = tools.parts.emplace_back();
    tool.reference = "tool";
    tool.layer = path.side;
    // The tool is the only movable object. Only the fixed obstacles supply
    // height limits, so the tool's own body ends at the tip (minimum 1 um).
    std::string config = R"({"side":")" + std::string(path.side == "F.Cu" ? "front" : "back") +
        R"(","parts":{"tool":{"outline_um":[)" + n(x - r) + "," + n(y - r) + "," + n(x + r) + "," + n(y + r) +
        "],\"height_um\":" + n(std::max(1, tip)) + ",\"pickup_um\":[" + n(x) + "," + n(y) + "],\"radius_um\":" + n(r) +
        ",\"tip_um\":" + n(tip) + ",\"gap_um\":" + n(gap) + "}},\"obstacles\":{";
    for (std::size_t i = 0; i < nearby.size(); ++i) {
        const auto& b = *nearby[i];
        if (i) config += ',';
        config += '"';
        config += std::to_string(i) + "\":{\"outline_um\":[" +
            n(std::floor(b.box.x0)) + "," + n(std::floor(b.box.y0)) + "," +
            n(std::ceil(b.box.x1)) + "," + n(std::ceil(b.box.y1)) +
            "],\"height_um\":" + n(std::ceil(*b.height_mm * 1000)) + "}";
    }
    const auto result = audit_tool_access(tools, config + "}}");
    if (result.status == "unassessed") throw std::invalid_argument("Unsupported tool dimensions");
    if (result.status == "blocked") return nearby.at(std::stoul(result.findings.front().blocker))->reference;
    return std::nullopt;
}

struct Check {
    const AccessBoard& board;
    const ProgVariant& variant;
    const ProgMethod& method;
    ProgResult& row;
    std::vector<Sweep> paths;
    std::set<std::string> used;

    bool issue(std::string why, ProgStatus status = ProgStatus::Incomplete) {
        row.reason = std::move(why);
        row.status = status;
        return false;
    }

    bool fitted(const std::string& ref, const std::string& side = {}) {
        const auto p = board.parts.find(ref);
        if (p == board.parts.end()) return issue("Missing footprint " + ref);
        if (p->second->dnp) return issue(ref + " is DNP", ProgStatus::Fail);
        if (!side.empty() && side != p->second->layer) return issue(ref + " is on the wrong face", ProgStatus::Fail);
        return true;
    }

    bool pin(const std::string& id, const std::string& net) {
        const auto it = board.pads.find(id);
        if (blank(net) || it == board.pads.end() || !it->second.data) return issue("Missing pin map for " + id);
        if (it->second.data->net_name != net)
            return issue(id + " does not connect to " + net, ProgStatus::Fail);
        return true;
    }

    bool no_paste(const std::string& id, const std::string& side) {
        const auto it = board.pads.find(id);
        if (it == board.pads.end()) return true;  // Via.
        const auto* layers = it->second.layers;
        if (!it->second.data || !layers) return issue("Unknown paste or pad identity for " + id);
        for (std::size_t i = 1; i < layers->size(); ++i) {
            const auto& layer = layers->atom_at(i);
            if (layer == "*.Paste" || layer == "F&B.Paste" || layer == (side == "F.Cu" ? "F.Paste" : "B.Paste"))
                return issue("Forbidden paste on " + id, ProgStatus::Fail);
        }
        return true;
    }

    bool sweep(const Sweep& path, int tip, const std::string& owner = {}, bool independent = false) {
        const double radius = path.radius + method.tolerance_um;
        if (blank(path.name) || !face(path.side) || !valid(path.center) ||
            !(path.radius > 0 && radius <= 100000000) || tip < 0 || tip > 100000000)
            return issue("Unknown approach dimensions for " + path.name);
        const auto p = path.center;
        if (method.state == ProgState::Cased) {
            if (!variant.openings) return issue("Missing case openings for " + path.name);
            bool open = false;
            for (const auto& zone : *variant.openings) {
                if (!face(zone.side) || !valid(zone.box_um)) return issue("Unknown case opening " + zone.name);
                const auto inner = zone.box_um.inflated(-radius);
                if (zone.side == path.side && inner.contains(p)) open = true;
            }
            if (!open) return issue("Case blocks " + path.name, ProgStatus::Fail);
        }
        auto distance = [&](Box box) {
            return norm(p - Vec2{std::clamp(p.x, box.x0, box.x1), std::clamp(p.y, box.y0, box.y1)});
        };
        for (const auto& zone : variant.keepouts) {
            if (!face(zone.side) || !valid(zone.box_um)) return issue("Unknown keepout " + zone.name);
            if (zone.side == path.side && distance(zone.box_um) < radius)
                return issue(zone.name + " blocks " + path.name, ProgStatus::Fail);
        }
        std::vector<const Body*> nearby;
        for (const auto& body : board.bodies) {
            if (!face(body.side)) return issue("Unknown face for " + body.reference);
            if (body.reference == owner || body.side != path.side) continue;
            if (!valid(body.box)) return issue("Missing body outline for " + body.reference);
            if (distance(body.box) >= radius) continue;
            if (!body.height_mm || !(*body.height_mm > 0 && *body.height_mm <= 100000))
                return issue("Unknown height of " + body.reference);
            nearby.push_back(&body);
        }
        if (!nearby.empty()) {
            if (const auto ref = obstruction(path, tip, method.tolerance_um, nearby))
                return issue(*ref + " blocks " + path.name, ProgStatus::Fail);
        }
        if (independent) {
            for (const auto& other : paths)
                if (path.side == other.side && norm(p - other.center) < radius + other.radius)
                    return issue(other.name + " blocks " + path.name, ProgStatus::Fail);
        }
        paths.push_back(path);
        return true;
    }

    bool probe(const std::string& name, const std::string& net, const std::string& side,
               Vec2 center, const std::string& id = {}, ProgSweep control = {}) {
        if (!board.probe_error.empty()) return issue(board.probe_error);
        const auto& report = board.probes;
        if (!face(side) || (report.profile.side != "Both" && report.profile.side != side))
            return issue("Unsupported probe face for " + name);
        const auto row_it = report.nets.find(net);
        if (row_it == report.nets.end()) return issue("Missing net " + net);
        const auto& access = row_it->second;
        auto matches = [&](const ProbeTarget& t) {
            return t.side == side && (id.empty() || t.id == id) &&
                   norm(t.position_um - center) <= method.tolerance_um + kZeroGap;
        };
        const ProbeTarget* match = nullptr;
        for (const auto& target : access.targets) {
            if (!matches(target)) continue;
            if (match) return issue("Ambiguous target for " + name);
            match = &target;
        }
        if (!match) {
            if (std::any_of(access.unknown_mask.begin(), access.unknown_mask.end(), matches))
                return issue("Unknown mask for " + name);
            return issue("No exposed target for " + name + " on " + net + " in this pose", ProgStatus::Fail);
        }
        if (norm(match->position_um - center) > match->diameter_um / 2 + kZeroGap)
            return issue("Contact misses " + match->id, ProgStatus::Fail);
        if (!used.insert(match->id).second) return issue("Repeated target " + match->id, ProgStatus::Fail);
        if (!no_paste(match->id, side)) return false;
        if (!id.empty()) return sweep({name, side, center, double(control.radius_um)}, control.tip_um, {}, true);
        return sweep({name, side, center, report.profile.min_diameter_um / 2}, 0);
    }

    bool fixture(const ProgFixture& f) {
        if (f.holes.size() < 2 || f.envelopes.empty()) return issue("Missing key or fixture envelope");
        std::vector<Vec2> centers;
        for (const auto& h : f.holes) {
            const auto it = board.pads.find(h.id);
            if (it == board.pads.end() || !it->second.data || h.peg_radius_um <= 0 || !valid(h.at_um))
                return issue("Missing hole data for " + h.id);
            const auto& pad = *it->second.data;
            if (pad.drill_is_oval) return issue("Unsupported slotted hole " + h.id);
            if (!valid(pad.position_um) || !(pad.drill_um > 0 && std::isfinite(pad.drill_um)))
                return issue("Unknown hole dimensions for " + h.id);
            if (pad.pad_type != "np_thru_hole" || !used.insert(h.id).second)
                return issue("Invalid alignment hole " + h.id, ProgStatus::Fail);
            centers.push_back(pad.position_um);
        }
        const auto local = f.holes[1].at_um - f.holes[0].at_um;
        const auto world = centers[1] - centers[0];
        if (norm(local) <= kZeroGap || norm(world) <= kZeroGap) return issue("Coincident fixture keys");
        const Pose pose{f.holes[0].at_um, centers[0], local * (1 / norm(local)), world * (1 / norm(world)),
                        method.side == "B.Cu" ? -1.0 : 1.0};
        for (std::size_t i = 0; i < f.holes.size(); ++i) {
            const auto& h = f.holes[i];
            const auto at = pose.apply(h.at_um);
            const double offset = norm(at - centers[i]);
            const double radius = board.pads.at(h.id).data->drill_um / 2;
            if (offset > method.tolerance_um + kZeroGap || offset + h.peg_radius_um > radius + kZeroGap)
                return issue("Alignment hole does not fit " + h.id, ProgStatus::Fail);
            if (!no_paste(h.id, method.side) ||
                !sweep({h.id, method.side, at, double(h.peg_radius_um)}, 0)) return false;
        }
        for (const auto& [name, pin] : method.required) {
            const auto it = f.contacts_um.find(name);
            if (it == f.contacts_um.end() || !valid(it->second)) return issue("Missing fixture pin " + name);
            if (!probe(name, pin.net, method.side, pose.apply(it->second))) return false;
        }
        if (f.contacts_um.size() != method.required.size()) return issue("Unmapped fixture contacts");
        for (const auto& e : f.envelopes) {
            if (!valid(e.at_um)) return issue("Unknown position for " + e.name);
            if (!sweep({e.name, method.side, pose.apply(e.at_um), double(e.sweep.radius_um)}, e.sweep.tip_um))
                return false;
        }
        return true;
    }

    bool connector(const ProgConnector& c) {
        if (!fitted(c.reference, method.side)) return false;
        for (const auto& [name, target] : method.required) {
            const auto it = c.pins.find(name);
            if (it == c.pins.end() || blank(it->second)) return issue("Missing connector pin " + name);
            const auto id = c.reference + "." + it->second;
            if (!used.insert(id).second) return issue("Repeated connector pin " + id);
            if (!pin(id, target.net)) return false;
        }
        if (c.pins.size() != method.required.size()) return issue("Unmapped connector contacts");
        const auto p = board.parts.at(c.reference)->position_um;
        return sweep({c.reference, method.side, p, double(c.plug.radius_um)}, c.plug.tip_um, c.reference);
    }

    bool control(const ProgControl& c) {
        if (blank(c.name) || blank(c.pin) || blank(c.target.device_pin) || !face(c.side))
            return issue("Missing control data for " + c.name);
        const auto id = c.reference + "." + c.pin;
        if (!pin(row.device + "." + c.target.device_pin, c.target.net) || !pin(id, c.target.net)) return false;
        if (c.button) {
            if (!fitted(c.reference, c.side)) return false;
            return sweep({c.name, c.side, board.parts.at(c.reference)->position_um, double(c.sweep.radius_um)},
                         c.sweep.tip_um, c.reference, true);
        }
        return probe(c.name, c.target.net, c.side, board.pads.at(id).data->position_um, id, c.sweep);
    }

    bool run() {
        if (!board.error.empty()) return issue(board.error);
        if (method.state == ProgState::Unknown || !face(method.side) || method.tolerance_um < 0 ||
            method.tolerance_um > 100000000) return issue("Missing assembly state, face or tolerance");
        if (blank(method.pin_map_source) || method.required.empty()) return issue("Missing pin map or source");
        if (!method.controls) return issue("Missing control declaration");
        if (!fitted(row.device)) return false;
        for (const auto& [name, target] : method.required) {
            if (blank(name) || blank(target.device_pin)) return issue("Missing target pin for " + name);
            if (!pin(row.device + "." + target.device_pin, target.net)) return false;
        }
        if (const auto* f = std::get_if<ProgFixture>(&method.access)) {
            if (!fixture(*f)) return false;
        } else if (!connector(std::get<ProgConnector>(method.access))) return false;
        for (const auto& c : *method.controls)
            if (!control(c)) return false;
        row.status = ProgStatus::Pass;
        return true;
    }
};

const char* status(ProgStatus value) {
    switch (value) {
        case ProgStatus::Pass: return "pass";
        case ProgStatus::Fail: return "fail";
        case ProgStatus::Incomplete: return "incomplete";
        case ProgStatus::DeclaredUnused: return "declared_unused";
    }
    throw std::logic_error("Unknown access result");
}

}  // namespace

ProgAccessReport audit_prog_recovery_access(const KiCadPcb& pcb, const ProgAccessPlan& plan) {
    ProgAccessReport rows;
    for (const auto& [variant, spec] : plan.variants) {
        std::optional<AccessBoard> board;
        std::string error;
        try {
            board.emplace(pcb, plan, variant);
        } catch (const std::invalid_argument& e) {
            error = e.what();
        }
        for (const auto& [device, methods] : spec.devices) {
            auto assess = [&](const char* name, const ProgMethod& m) {
                auto& row = rows.emplace_back(ProgResult{variant, device, name, m.pin_map_source,
                                                        ProgStatus::Incomplete, {}});
                if (std::holds_alternative<ProgUnused>(m.access)) row.status = ProgStatus::DeclaredUnused;
                else if (std::holds_alternative<std::monostate>(m.access)) row.reason = "missing_data";
                else if (!board) row.reason = error;
                else {
                    try {
                        Check{*board, spec, m, row, {}, {}}.run();
                    } catch (const std::invalid_argument& e) {
                        row.reason = e.what();
                    }
                }
            };
            assess("first_load", methods.first_load);
            assess("update", methods.update);
            assess("recovery", methods.recovery);
        }
    }
    return rows;
}

std::string format_prog_recovery_access_json(const ProgAccessReport& report) {
    std::string out = R"({"metric":"physical access only","methods":[)";
    for (const auto& row : report) {
        if (out.back() != '[') out += ',';
        out += "{\"variant\":" + plot_json_string(row.variant) + ",\"device\":" + plot_json_string(row.device) +
               ",\"method\":" + plot_json_string(row.method) + ",\"status\":\"" + status(row.status) +
               "\",\"pin_map_source\":" + plot_json_string(row.pin_map_source) +
               ",\"reason\":" + plot_json_string(row.reason) + "}";
    }
    return out + "]}";
}

std::string format_prog_recovery_access_text(const ProgAccessReport& report) {
    std::string out = "Physical access only. This check cannot verify firmware behavior.\n";
    for (const auto& row : report) {
        out += plot_json_string(row.variant) + " " + plot_json_string(row.device) + " " + row.method +
               " " + status(row.status) + " " + plot_json_string(row.pin_map_source) +
               " " + plot_json_string(row.reason) + "\n";
    }
    return out;
}

}  // namespace kr

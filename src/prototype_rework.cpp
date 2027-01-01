// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/prototype_rework.hpp"

#include "kr/ai_remediation_loop.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/schematic_writer.hpp"
#include "kr/sync_sch_pcb_workflow.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <iomanip>
#include <locale>
#include <numeric>
#include <optional>
#include <sstream>
#include <stdexcept>

namespace kr::rework {
namespace {
using Node = KiCadSExpr;
using Index = std::size_t;

void require(bool condition, const char* message) {
    if (!condition) throw std::invalid_argument(message);
}

const Node& field(const Node& node, std::string_view key) {
    const auto items = node.find_all(key);
    require(items.size() == 1, "Missing or duplicate field.");
    return *items.front();
}

std::string uuid(const Node& node) {
    const auto& id = field(node, "uuid").atom_at(1);
    require(id.size() == 36, "Invalid UUID.");
    for (Index i = 0; i < id.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        require(dash ? id[i] == '-'
                     : std::string_view("0123456789abcdef").find(id[i]) != std::string_view::npos,
                "Use canonical UUIDs.");
    }
    return id;
}

std::string hash(const std::string& bytes, const Node& node) {
    return input_sha256(std::string_view(bytes).substr(node.byte_start, node.byte_end - node.byte_start));
}

bool outer(const std::string& layer) {
    return layer == "F.Cu" || layer == "B.Cu";
}

bool valid(double x) {
    return x > 0 && x < 1e8;
}

void check_text(const std::string& s) {
    require(!s.empty() && std::ranges::none_of(s, [](unsigned char c) { return c < 32; }), "Invalid name.");
}

void supported(const Node& node, std::initializer_list<std::string_view> keys) {
    std::set<std::string> seen;
    for (const auto& child : node.items) {
        if (!child.is_list) continue;
        const auto& key = child.head();
        require(std::ranges::find(keys, key) != keys.end(), "Unmodelled board feature.");
        if (key != "net" && key != "footprint" && key != "segment" && key != "via" && key != "property" &&
            key != "pad")
            require(seen.insert(key).second, "Duplicate geometry field.");
    }
}

Vec2 point(const Node& node) {
    return {1000 * node.number_at(1), 1000 * node.number_at(2)};
}

struct Conductor {
    std::string id, net, layer; // An empty layer identifies a through via.
    Shape shape;
    Pin pin{};
    Vec2 centre{};
    double opening = 0;
    double drill = 0;
    bool locked = false;

    Shape offset(double d) const {
        Shape s = shape;
        if (s.kind == Shape::Kind::Polygon) {
            const auto b = s.bbox().inflated(d);
            require(b.x0 < b.x1 && b.y0 < b.y1, "Pad tolerance is too large.");
            return Shape::rect(b.x0, b.y0, b.x1, b.y1);
        }
        s.r += d;
        require(valid(s.r) && (!drill || s.r > drill + std::abs(d)), "Copper tolerance is too large.");
        return s;
    }
};

using Copper = std::vector<Conductor>;

struct Board {
    KiCadPcb pcb;
    Box bounds;
    Copper copper;
    Netlist pins;
    std::map<std::string, const Node*> items;

    explicit Board(const std::string& bytes) : pcb(read_kicad_pcb(bytes)) {
        require(pcb.uses_named_nets && pcb.warnings.empty(), "Use a KiCad 10 board with named nets.");
        supported(pcb.root,
                  {"version", "generator", "generator_version", "general", "paper", "title_block", "layers",
                   "setup", "net", "footprint", "segment", "via", "gr_rect", "embedded_fonts"});
        const auto& edge = field(pcb.root, "gr_rect");
        require(field(edge, "layer").atom_at(1) == "Edge.Cuts", "Use one rectangular outline.");
        bounds.add(point(field(edge, "start")));
        bounds.add(point(field(edge, "end")));
        require(valid(bounds.x1 - bounds.x0) && valid(bounds.y1 - bounds.y0), "Invalid outline.");
        const auto layers = pcb.copper_layer_names();
        require(layers.size() >= 2 && layers.front() == "F.Cu" && layers.back() == "B.Cu", "Invalid stack.");
        auto add = [&](const Node& node) {
            const auto id = uuid(node);
            require(items.emplace(id, &node).second, "Duplicate UUID.");
            return id;
        };
        std::set<std::string> refs;
        for (const auto& fp : pcb.footprints) {
            const auto& node = pcb.root.items.at(fp.top_level_index);
            add(node);
            supported(node, {"layer", "at", "uuid", "property", "path", "sheetname", "sheetfile", "attr", "pad",
                             "locked", "descr", "tags", "embedded_fonts"});
            check_text(fp.reference);
            require(field(node, "at").size() >= 3 && refs.insert(fp.reference).second && fp.rotation_deg == 0,
                    "Ambiguous or rotated footprint.");
            for (const auto* prop : node.find_all("property"))
                if (const auto* layer = prop->find("layer"))
                    require(!layer->atom_at(1).ends_with(".Cu"), "Copper text.");
            const auto pads = node.find_all("pad");
            require(pads.size() == fp.pads.size() && !pads.empty(), "Missing pad.");
            for (Index i = 0; i < pads.size(); ++i) {
                const auto& raw = *pads[i];
                const auto& p = fp.pads[i];
                supported(raw, {"at", "size", "layers", "net", "uuid", "pinfunction", "pintype", "locked"});
                require(field(raw, "at").size() >= 3 && p.pad_type == "smd" && p.rotation_deg == 0 &&
                            p.copper_layers.size() == 1 && outer(p.copper_layers.front()) &&
                            valid(p.size_um.x) && valid(p.size_um.y) &&
                            (p.pad_shape == "rect" || (p.pad_shape == "circle" && p.size_um.x == p.size_um.y)),
                        "Unsupported pad geometry.");
                const auto& face = p.copper_layers.front();
                const auto mask = face.substr(0, 2) + "Mask";
                const bool exposed = std::ranges::any_of(field(raw, "layers").items,
                                                         [&](const auto& layer) { return layer.atom == mask; });
                check_text(p.pad_number);
                Pin pin{fp.reference, p.pad_number};
                require(pins.emplace(pin, p.net_name).second, "Duplicate pin.");
                copper.push_back({add(raw), p.net_name, face, p.copper_shape_world(), pin, p.position_um,
                                  exposed ? std::min(p.size_um.x, p.size_um.y) / 2 : 0});
            }
        }
        for (const auto& v : pcb.vias) {
            const auto& raw = pcb.root.items.at(v.top_level_index);
            supported(raw, {"at", "size", "drill", "layers", "net", "uuid", "tenting", "covering", "locked"});
            require(field(raw, "at").size() >= 3 && !v.remove_unused_layers && v.via_type == "through" &&
                        v.span_layers == layers && valid(v.drill_um) && valid(v.size_um) &&
                        v.size_um > v.drill_um,
                    "Unsupported via.");
            copper.push_back({add(raw),
                              v.net_name,
                              {},
                              Shape::circle(v.position_um, v.size_um / 2),
                              {},
                              v.position_um,
                              (v.size_um - v.drill_um) / 4,
                              v.drill_um / 2});
        }
        for (const auto& s : pcb.segments) {
            const auto& raw = pcb.root.items.at(s.top_level_index);
            supported(raw, {"start", "end", "layer", "width", "net", "uuid", "locked"});
            require(field(raw, "start").size() == 3 && field(raw, "end").size() == 3 &&
                        std::ranges::find(layers, s.layer) != layers.end() && valid(s.length_um()) &&
                        valid(s.width_um),
                    "Invalid track.");
            copper.push_back({add(raw),
                              s.net_name,
                              s.layer,
                              Shape::capsule(s.start_um, s.end_um, s.width_um / 2),
                              {},
                              {},
                              0,
                              0,
                              s.locked});
        }
        for (const auto& c : copper) {
            check_text(c.net);
            require(field(*items.at(c.id), "net").atom_at(1) == c.net, "Ambiguous net.");
            const auto b = c.shape.bbox();
            require(bounds.contains({b.x0, b.y0}) && bounds.contains({b.x1, b.y1}), "Copper outside outline.");
        }
    }
};

// Join physical copper first. Check the net names only after all joins.
// The optional insulated wire conducts only at its two joints.
bool matches(const Copper& copper, const Netlist& wanted, double offset,
             std::optional<std::pair<Index, Index>> wire = {}) {
    std::vector<Index> parent(copper.size());
    std::iota(parent.begin(), parent.end(), Index{0});
    auto root = [&](Index i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    std::vector<Shape> shapes;
    for (Index i = 0; i < copper.size(); ++i) {
        const auto& c = copper[i];
        shapes.push_back(c.offset(offset));
        for (Index j = 0; j < i; ++j) {
            const auto& d = copper[j];
            if (!c.layer.empty() && !d.layer.empty() && c.layer != d.layer) continue;
            const bool contact = shapes_connect(shapes[i], shapes[j]);
            if (!contact && dist_shape_shape(shapes[i], shapes[j]) <= kZeroGap) return false;
            if (!contact) continue;
            // A solid disk would join tracks inside a drill. Require any
            // track that enters the drill to extend past the largest hole.
            const auto reaches_ring = [&](const Conductor& via, const Shape& other) {
                if (!via.drill) return true;
                const double hole = via.drill + std::abs(offset);
                if (dist_point_shape(via.centre, other) > hole) return true;
                return other.kind == Shape::Kind::Capsule &&
                       std::max(norm(other.a - via.centre), norm(other.b - via.centre)) > hole;
            };
            if (!reaches_ring(c, shapes[j]) || !reaches_ring(d, shapes[i])) return false;
            parent[root(i)] = root(j);
        }
    }
    if (wire) parent[root(wire->first)] = root(wire->second);
    std::map<Index, std::string> nets;
    std::map<std::string, Index> components;
    for (Index i = 0; i < copper.size(); ++i) {
        if (copper[i].pin.first.empty()) continue;
        const auto& net = wanted.at(copper[i].pin);
        const auto group = root(i);
        if (nets.emplace(group, net).first->second != net ||
            components.emplace(net, group).first->second != group)
            return false;
    }
    for (Index i = 0; i < copper.size(); ++i)
        if (!nets.contains(root(i)) || (!wire && nets.at(root(i)) != copper[i].net)) return false;
    return true;
}

Netlist target(const Board& board, const Change& change) {
    Netlist result = board.pins;
    require(result.at(change.pin) == change.from && change.from != change.to &&
                std::ranges::any_of(result, [&](const auto& p) { return p.second == change.to; }),
            "Invalid pin change.");
    result.at(change.pin) = change.to;
    return result;
}

bool clear(const Board& b, const Inspection& survey, Vec2 a, Vec2 z, double r) {
    const auto inside = b.bounds.inflated(-r);
    if (!inside.contains(a) || !inside.contains(z)) return false;
    for (const auto& box : survey.exclusions)
        if (dist_segment_shape(a, z, Shape::rect(box.x0, box.y0, box.x1, box.y1)) <= r) return false;
    return true;
}

std::optional<Vec2> joint(const Board& b, const Conductor& c, const Inspection& s, const std::string& face) {
    if (!s.accessible_contacts.contains(c.id) ||
        c.opening <= s.joint_radius + s.position_error + s.copper_error)
        return {};
    if (!c.drill) return c.layer == face ? std::optional{c.centre} : std::nullopt;
    const auto v = std::ranges::find(b.pcb.vias, c.id, &KiCadVia::uuid);
    require(v != b.pcb.vias.end(), "Missing via.");
    const auto p = b.pcb.effective_protection(*v);
    const bool front = face == "F.Cu";
    if ((front ? p.tent_front : p.tent_back) != ViaFeature::No ||
        (front ? p.cover_front : p.cover_back) != ViaFeature::No)
        return {};
    return c.centre + Vec2{c.drill + c.opening, 0};
}

GhostPrimitive mark(const std::string& id, const std::string& face, Vec2 a, Vec2 z, double width) {
    return {
        GhostKind::Segment, id, face, {{a.x / 1000, a.y / 1000, 0}, {z.x / 1000, z.y / 1000, 0}}, width / 1000};
}

struct Cut {
    std::string id, face;
    Vec2 centre{};
};

std::string drawing(const Inspection& s, const Cut& cut, const Plan& p, const std::string& face, Vec2 a,
                    Vec2 z) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    auto xy = [&](Vec2 v) { out << '[' << v.x << ',' << v.y << ']'; };
    auto range = [&](Limits v) { out << '[' << v.low << ',' << v.high << ']'; };
    out << R"({"units":"um","pcb_sha256":)" << std::quoted(s.pcb_sha256) << R"(,"position_error":)"
        << s.position_error << R"(,"copper_error":)" << s.copper_error << R"(,"cut":)";
    if (cut.id.empty())
        out << "null";
    else {
        out << R"({"track":)" << std::quoted(cut.id) << R"(,"face":)" << std::quoted(cut.face)
            << R"(,"centre":)";
        xy(cut.centre);
        out << R"(,"round_kerf":)";
        range(s.kerf);
        out << R"(,"depth":)";
        range(s.depth);
        out << '}';
    }
    out << R"(,"insulated_wire":{"face":)" << std::quoted(face) << R"(,"source":)" << std::quoted(p.source)
        << R"(,"destination":)" << std::quoted(p.destination) << R"(,"path":[)";
    xy(a);
    out << ',';
    xy(z);
    out << R"(],"length":)" << norm(z - a) << R"(,"diameter":)";
    range(s.wire_diameter);
    out << R"(,"joint_radius":)" << s.joint_radius << R"(},"delta":{"reference":)"
        << std::quoted(p.change.pin.first) << R"(,"pin":)" << std::quoted(p.change.pin.second)
        << R"(,"before":)" << std::quoted(p.change.from) << R"(,"after":)" << std::quoted(p.change.to) << "}}";
    return out.str();
}

} // namespace

std::vector<Plan> plan(const GhostDesign& design, const Change& change, const Inspection& s) {
    const auto ordered = [](Limits v) { return valid(v.low) && v.low <= v.high && valid(v.high); };
    require(s.isolated_low_voltage && s.survey_complete && s.pcb_sha256 == input_sha256(design.pcb) &&
                ordered(s.kerf) && ordered(s.depth) && ordered(s.wire_diameter) &&
                valid(s.deepest_surface_copper) && valid(s.nearest_other_layer) && valid(s.joint_radius) &&
                s.position_error >= 0 && s.position_error < 1e8 && s.copper_error >= 0 && s.copper_error < 1e8,
            "Incomplete inspection.");
    for (auto box : s.exclusions)
        require(valid(box.x1 - box.x0) && valid(box.y1 - box.y0), "Invalid exclusion.");
    Board b(design.pcb);
    const auto wanted = target(b, change);
    const double e = s.copper_error;
    for (double d : {-e, e})
        require(matches(b.copper, b.pins, d), "The original copper does not match the netlist.");
    std::vector<Plan> plans;
    auto straps = [&](const Copper& copper, const Cut& cut) {
        for (Index i = 0; i < copper.size(); ++i) {
            if (copper[i].net != change.from) continue;
            for (const std::string face : {"F.Cu", "B.Cu"}) {
                const auto a = joint(b, copper[i], s, face);
                if (!a) continue;
                for (Index j = 0; j < copper.size(); ++j) {
                    if (copper[j].net != change.to) continue;
                    const auto z = joint(b, copper[j], s, face);
                    if (!z) continue;
                    // The largest envelope contains all smaller wire and joint envelopes.
                    const double r = s.position_error + std::max(s.wire_diameter.high / 2, s.joint_radius);
                    if (!clear(b, s, *a, *z, r) || norm(*z - *a) <= 2 * r) continue;
                    if (!cut.id.empty() && cut.face == face &&
                        dist_point_segment(cut.centre, *a, *z) <= r + s.kerf.high / 2 + s.position_error)
                        continue;
                    bool blocked = false;
                    for (const auto& c : copper) {
                        if (!c.layer.empty() && c.layer != face) continue;
                        if (c.id == copper[i].id || c.id == copper[j].id) continue;
                        if (c.shape.kind == Shape::Kind::Capsule &&
                            (c.net == change.from || c.net == change.to))
                            continue;
                        if (dist_segment_shape(*a, *z, c.shape) <= r + e) blocked = true;
                    }
                    if (blocked || !matches(copper, wanted, -e, {{i, j}}) ||
                        !matches(copper, wanted, e, {{i, j}}))
                        continue;
                    Plan p{change, cut.id, copper[i].id, copper[j].id, {}, {}};
                    if (!cut.id.empty())
                        p.overlay.before.push_back(mark(cut.id, cut.face, cut.centre, cut.centre, s.kerf.high));
                    p.overlay.after.push_back(mark("strap", face, *a, *z, s.wire_diameter.high));
                    p.drawing_json = drawing(s, cut, p, face, *a, *z);
                    plans.push_back(std::move(p));
                }
            }
        }
    };
    if (b.pcb.pads_on_net(change.from).size() == 1) {
        straps(b.copper, {});
        return plans;
    }
    if (s.depth.low <= s.deepest_surface_copper || s.depth.high >= s.nearest_other_layer) return plans;
    for (Index i = 0; i < b.copper.size(); ++i) {
        const auto& track = b.copper[i];
        const auto& line = track.shape;
        if (line.kind != Shape::Kind::Capsule || track.net != change.from || !outer(track.layer) ||
            !s.permitted_tracks.contains(track.id) || track.locked)
            continue;
        const auto mid = (line.a + line.b) * .5;
        const auto length = norm(line.b - line.a);
        // The smallest displaced circular cut must span the widest trace.
        // Keep all other contacts outside the largest cut and both stub caps.
        const double radius = line.r + e;
        const double reach = s.kerf.high / 2 + s.position_error;
        const double guard = reach + 2 * radius;
        if (s.kerf.low / 2 <= radius + s.position_error || length <= 2 * guard || !clear(b, s, mid, mid, reach))
            continue;
        if (std::ranges::any_of(b.copper, [&](const auto& c) {
                return c.id != track.id && (c.layer.empty() || c.layer == track.layer) &&
                       dist_point_shape(mid, c.shape) <= guard + e;
            }))
            continue;
        // No other copper touches the omitted interval. Each actual cut
        // therefore has the same neighbours as these two disjoint stubs.
        auto trial = b.copper;
        const auto shift = (line.b - line.a) * (reach / length);
        trial[i].shape.b = mid - shift;
        trial.push_back(track);
        trial.back().shape.a = mid + shift;
        straps(trial, {track.id, track.layer, mid});
    }
    return plans;
}

namespace {
using Edits = std::map<Index, std::pair<Index, std::string>, std::greater<>>;

void replace(Edits& edits, const Node& node, std::string text) {
    require(edits.emplace(node.byte_start, std::pair{node.byte_end, std::move(text)}).second,
            "Duplicate edit.");
}

std::string patched(std::string bytes, const Edits& edits) {
    auto limit = bytes.size();
    for (const auto& [start, patch] : edits) {
        require(patch.first <= limit, "Overlapping edits.");
        bytes.replace(start, patch.first - start, patch.second);
        limit = start;
    }
    return bytes;
}

const Node& label(const Node& sheet, const std::string& id) {
    const Node* result = nullptr;
    for (const auto* item : sheet.find_all("label"))
        if (uuid(*item) == id) {
            require(!result, "Duplicate label.");
            result = item;
        }
    require(result, "Missing label.");
    return *result;
}

void parity(const Board& b, const std::string& sheet) {
    const auto nets = extract_schematic_netlist_memory("board.kicad_sch", {{"board.kicad_sch", sheet}});
    Netlist pins;
    for (const auto& component : nets.components) {
        for (const auto& p : component.pins)
            require(pins.emplace(Pin{component.reference, p.number}, p.net_name).second,
                    "Duplicate schematic pin.");
    }
    require(pins == b.pins && matches(b.copper, pins, 0), "The schematic and copper differ.");
}

const Node& pad_node(const Board& b, const Change& change) {
    const auto* pad = b.pcb.find_pad(change.pin.first, change.pin.second);
    require(pad && pad->net_name == change.from && !pad->locked &&
                !b.pcb.find_footprint(change.pin.first)->locked,
            "Invalid source pad.");
    return *b.items.at(pad->uuid);
}

void feature(const Node& item, Feature kind) {
    if (kind == Feature::BranchTrack) {
        require(item.head() == "segment", "Expected a branch track.");
    } else {
        const auto count = item.find_all("pad").size();
        require(item.head() == "footprint" && ((kind == Feature::EscapePad && count == 1) ||
                                               (kind == Feature::IsolationLink && count == 2)),
                "Invalid prototype footprint.");
    }
}

std::string mm(double um) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6) << um / 1000;
    return out.str();
}
} // namespace

std::string Manifest::json() const {
    std::ostringstream out;
    out << R"({"format":"RevB-1","reference":)" << std::quoted(change.pin.first) << R"(,"pin":)"
        << std::quoted(change.pin.second) << R"(,"from":)" << std::quoted(change.from) << R"(,"to":)"
        << std::quoted(change.to) << R"(,"label_uuid":)" << std::quoted(label_uuid) << R"(,"track_uuid":)"
        << std::quoted(track_uuid) << R"(,"destination_pad_uuid":)" << std::quoted(destination_pad_uuid)
        << R"(,"pad_sha256":)" << std::quoted(pad_sha256) << R"(,"label_sha256":)" << std::quoted(label_sha256)
        << R"(,"track_sha256":)" << std::quoted(track_sha256) << R"(,"remove":[)";
    bool first = true;
    for (const auto& entry : remove) {
        if (!first) out << ',';
        first = false;
        const char* kind = nullptr;
        switch (entry.kind) {
        case Feature::EscapePad:
            kind = "escape_pad";
            break;
        case Feature::IsolationLink:
            kind = "isolation_link";
            break;
        case Feature::BranchTrack:
            kind = "branch_track";
            break;
        default:
            throw std::invalid_argument("Unknown prototype item.");
        }
        out << R"({"kind":)" << std::quoted(kind) << R"(,"uuid":)" << std::quoted(entry.uuid) << R"(,"sha256":)"
            << std::quoted(entry.sha256) << '}';
    }
    return out.str() + "]}";
}

std::string Manifest::sha256() const {
    return input_sha256(json());
}

Manifest read_manifest(const std::string& bytes, const std::string& trusted_sha256) {
    require(input_sha256(bytes) == trusted_sha256, "Changed removal manifest.");
    detail::JsonValue root;
    std::string error;
    require(detail::StrictJsonParser(bytes).parse(root, error), "Invalid removal manifest.");
    const auto get = [&](const char* key) { return root.obj_val.at(key).str_val; };
    Manifest m{{},
               {{get("reference"), get("pin")}, get("from"), get("to")},
               get("label_uuid"),
               get("track_uuid"),
               get("destination_pad_uuid"),
               get("pad_sha256"),
               get("label_sha256"),
               get("track_sha256")};
    for (const auto& entry : root.obj_val.at("remove").arr_val) {
        const auto& row = entry.obj_val;
        const auto& name = row.at("kind").str_val;
        const auto kind = name == "escape_pad"       ? Feature::EscapePad
                          : name == "isolation_link" ? Feature::IsolationLink
                                                     : Feature::BranchTrack;
        m.remove.push_back({kind, row.at("uuid").str_val, row.at("sha256").str_val});
    }
    // Reject unknown fields, kinds and types. The saved file has one exact encoding.
    require(m.json() == bytes, "Unexpected removal manifest fields.");
    return m;
}

Prototype prepare_a(const GhostDesign& live, const Change& change, const std::string& label_uuid,
                    const std::string& track_uuid, const std::string& destination_pad_uuid,
                    const std::vector<Addition>& additions) {
    Board original(live.pcb);
    parity(original, live.schematic);
    target(original, change);
    const auto sheet = parse_kicad_sexpr(live.schematic);
    const auto& track = *original.items.at(track_uuid);
    const auto* dest = original.pcb.find_pad_by_uuid(destination_pad_uuid);
    const auto segment = std::ranges::find(original.pcb.segments, track_uuid, &KiCadSegment::uuid);
    require(dest && dest->net_name == change.to && segment != original.pcb.segments.end() && !segment->locked,
            "Invalid branch or destination.");
    Manifest m{{},
               change,
               label_uuid,
               track_uuid,
               destination_pad_uuid,
               hash(live.pcb, pad_node(original, change)),
               hash(live.schematic, label(sheet, label_uuid)),
               hash(live.pcb, track)};
    std::string insert;
    for (const auto& addition : additions) {
        const auto item = parse_kicad_sexpr(addition.native_item);
        feature(item, addition.kind);
        m.remove.push_back({addition.kind, uuid(item), hash(addition.native_item, item)});
        insert.append(addition.native_item, item.byte_start, item.byte_end - item.byte_start);
    }
    auto bytes = live.pcb;
    bytes.insert(original.pcb.root.byte_end - 1, insert);
    Board prototype(bytes);
    require(matches(prototype.copper, prototype.pins, 0), "Invalid prototype copper.");
    return {{GhostDomain::Copper, live.sha256(), std::move(bytes)}, std::move(m)};
}

RevisionB::RevisionB(const GhostDesign& live, const Manifest& m, const std::string& trusted_sha256)
    : before_(live) {
    require(m.sha256() == trusted_sha256, "Changed removal manifest.");
    Board a(live.pcb);
    require(matches(a.copper, a.pins, 0), "The Rev A copper changed connectivity.");
    Edits remove;
    for (const auto& entry : m.remove) {
        const auto& node = *a.items.at(entry.uuid);
        feature(node, entry.kind);
        require(hash(live.pcb, node) == entry.sha256, "A prototype item changed.");
        replace(remove, node, {});
        if (node.head() == "footprint") {
            const auto xy = point(field(node, "at"));
            geometry_.before.push_back({GhostKind::Component,
                                        entry.uuid,
                                        field(node, "layer").atom_at(1),
                                        {{xy.x / 1000, xy.y / 1000, 0}}});
        } else {
            geometry_.before.push_back(mark(entry.uuid, field(node, "layer").atom_at(1),
                                            point(field(node, "start")), point(field(node, "end")),
                                            field(node, "width").number_at(1) * 1000));
        }
    }
    Board base(patched(live.pcb, remove));
    parity(base, live.schematic);
    const auto wanted = target(base, m.change);
    const auto& pad = pad_node(base, m.change);
    const auto& track = *base.items.at(m.track_uuid);
    const auto sheet = parse_kicad_sexpr(live.schematic);
    const auto& old = label(sheet, m.label_uuid);
    require(hash(base.pcb.raw_text, pad) == m.pad_sha256 && hash(base.pcb.raw_text, track) == m.track_sha256 &&
                hash(live.schematic, old) == m.label_sha256,
            "A reviewed ECO item changed.");
    const auto* src = base.pcb.find_pad_by_uuid(uuid(pad));
    const auto* dest = base.pcb.find_pad_by_uuid(m.destination_pad_uuid);
    const auto& face = field(track, "layer").atom_at(1);
    const auto start = point(field(track, "start"));
    require(src && dest && dest->net_name == m.change.to && src->on_layer(face) && dest->on_layer(face) &&
                norm(start - src->position_um) <= kZeroGap && field(track, "net").atom_at(1) == m.change.from &&
                m.change.to.starts_with("/") && m.change.to.size() > 1,
            "Invalid direct branch.");
    Edits pcb, sch;
    for (const auto* node : {&pad, &track})
        replace(pcb, field(*node, "net").items.at(1), quote_kicad_string(m.change.to));
    const auto& end = field(track, "end");
    replace(pcb, end.items.at(1), mm(dest->position_um.x));
    replace(pcb, end.items.at(2), mm(dest->position_um.y));
    replace(sch, old.items.at(1), quote_kicad_string(m.change.to.substr(1)));
    after_ = AiRemediationLoop::stage_ghost(
        live, {GhostDomain::Copper, live.sha256(), patched(base.pcb.raw_text, pcb)});
    after_ = AiRemediationLoop::stage_ghost(
        after_, {GhostDomain::Schematic, after_.sha256(), patched(live.schematic, sch)});
    Board result(after_.pcb);
    require(result.pins == wanted, "Unrelated pin change.");
    parity(result, after_.schematic);
    const auto width = field(track, "width").number_at(1) * 1000;
    geometry_.before.push_back(mark(m.track_uuid, face, start, point(end), width));
    geometry_.after.push_back(mark(m.track_uuid, face, start, dest->position_um, width));
}

bool RevisionB::approve(GhostDesign& live, const std::string& kicad_cli) {
    using State = GhostDiffPreview::State;
    if (state_ != State::Pending || live != before_) return false;
    check_private_board(after_.pcb, after_.schematic, kicad_cli);
    if (live != before_) return false;
    auto next = after_;
    std::swap(live, next);
    state_ = State::Accepted;
    return true;
}

bool RevisionB::undo(GhostDesign& live) {
    using State = GhostDiffPreview::State;
    if (state_ != State::Accepted || live != after_) return false;
    auto original = before_;
    std::swap(live, original);
    state_ = State::Undone;
    return true;
}

} // namespace kr::rework

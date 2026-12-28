// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/approved_floorplan.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>

#include "kr/board_input.hpp"
#include "kr/decoupling_names.hpp"
#include "kr/placement_io.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

using Json = detail::JsonValue;
constexpr std::array<std::string_view, 4> states{"pending", "approved", "rejected", "locked"};

std::string quote(std::string_view s) {
    std::string out = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

bool power(std::string name) {
    for (auto& c : name)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (name.ends_with("_SENSE") || name.ends_with("_EN")) return false;
    return is_canonical_supply_net(name) || is_canonical_ground_net(name);
}

// Include the original obstacle records for custom shapes, slots and layer masks.
// Also include world coordinates so a move in memory invalidates the review.
std::string obstacles(const KiCadPcb& pcb) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(std::numeric_limits<double>::max_digits10);
    auto point = [&](Vec2 p) { s << ' ' << p.x << ',' << p.y; };
    for (const auto& node : pcb.root.items) {
        const auto& tag = node.head();
        if (tag == "footprint" || tag == "module" || tag == "zone" || tag == "segment" ||
            tag == "arc" || tag == "via" || tag == "layers" || tag.starts_with("gr_"))
            s << std::string_view(pcb.raw_text).substr(node.byte_start, node.byte_end - node.byte_start) << '\n';
    }
    for (const auto& part : pcb.footprints) {
        s << "part " << part.rotation_deg << quote(part.layer);
        point(part.position_um);
        for (const auto& pad : part.pads) {
            s << "pad " << pad.rotation_deg << quote(pad.pad_shape);
            point(pad.position_um);
            point(pad.size_um);
            point(pad.drill_size_um);
        }
    }
    auto segment = [&](const KiCadSegment& t) {
        s << "track " << t.width_um << quote(t.layer);
        point(t.start_um);
        point(t.end_um);
    };
    for (const auto& t : pcb.segments) segment(t);
    for (const auto& t : pcb.arcs) {
        segment(t);
        point(t.mid_um);
    }
    for (const auto& v : pcb.vias) {
        s << "via " << v.size_um << ' ' << v.drill_um << quote(v.start_layer) << quote(v.end_layer);
        point(v.position_um);
    }
    for (const auto& z : pcb.zones) {
        s << "zone " << z.is_keepout;
        for (const auto& layer : z.layers) s << quote(layer);
        for (Vec2 p : z.outline_um) point(p);
        for (const auto& hole : z.cutouts_um) {
            s << "hole";
            for (Vec2 p : hole) point(p);
        }
    }
    return input_sha256(s.str());
}

struct Anchor {
    Vec2 center;
    Box body;
    std::vector<std::string> refs;
};

using Anchors = std::map<std::string, Anchor>;
using Terminals = std::map<std::string, std::set<std::string>>;

Anchors group(const KiCadPcb& pcb, const PlacementBoard& placement, Terminals& nets) {
    Anchors anchors;
    std::map<std::string, Box> bounds;
    for (const auto& part : placement.parts) {
        auto& box = bounds[part.reference];
        box.add(part.assembly_envelope().bbox_um);
        box.add(part.body_world.bbox_um);
    }
    const KiCadFootprint* largest = nullptr;
    for (const auto& f : pcb.footprints) {
        if (f.reference.empty() || f.pads.empty()) continue;
        if (!largest || largest->pads.size() < f.pads.size()) largest = &f;
        auto& box = bounds[f.reference];
        for (const auto& pad : f.pads) {
            const double radius = norm(pad.size_um) * 0.5;
            box.add(pad.position_um - Vec2{radius, radius});
            box.add(pad.position_um + Vec2{radius, radius});
        }
        if (f.pads.size() >= 4 || f.reference.starts_with("J") || is_active_ic_reference(f.reference) ||
            box.x1 - box.x0 >= 10000 || box.y1 - box.y0 >= 10000)
            anchors[f.reference] = {f.position_um, box, {f.reference}};
    }
    if (anchors.empty() && largest)
        anchors[largest->reference] = {largest->position_um, bounds.at(largest->reference), {largest->reference}};
    for (const auto& f : pcb.footprints) {
        if (f.reference.empty() || f.pads.empty()) continue;
        auto a = anchors.find(f.reference);
        if (a == anchors.end()) {
            auto distance = [&](const auto& entry) { return norm(entry.second.center - f.position_um); };
            a = std::min_element(anchors.begin(), anchors.end(),
                                 [&](const auto& x, const auto& y) { return distance(x) < distance(y); });
            a->second.refs.push_back(f.reference);
        }
        for (const auto& pad : f.pads)
            if (!pad.net_name.empty()) nets[pad.net_name].insert(a->first);
    }
    return anchors;
}

// Use whole cells only. A disk around the cell covers all four corners and
// all points between them, even at a concave edge or a small board cutout.
class DraftGrid {
    static constexpr int n = 64;
    std::array<bool, n * n> plane_{}, signal_{};
    Vec2 origin_, step_;

    Vec2 corner(int x, int y) const {
        return origin_ + Vec2{step_.x * x, step_.y * y};
    }
    Vec2 center(int i) const { return corner(i % n, i / n) + step_ * 0.5; }

    int nearest(Vec2 p) const {
        int best = -1;
        double distance = std::numeric_limits<double>::infinity();
        for (int i = 0; i < n * n; ++i) {
            if (!signal_[i]) continue;
            const double d = norm(p - center(i));
            if (d < distance) {
                best = i;
                distance = d;
            }
        }
        return best;
    }

public:
    DraftGrid(const PlacementBoard& board, const Anchors& anchors) {
        const auto box = board.outline_bbox();
        if (box.empty() || box.x1 <= box.x0 || box.y1 <= box.y0)
            throw std::invalid_argument("The board needs a closed outline.");
        origin_ = {box.x0, box.y0};
        step_ = {(box.x1 - box.x0) / n, (box.y1 - box.y0) / n};
        const double radius = norm(step_) * 0.5;
        std::vector<Shape> blocked = board.cutouts;
        for (const auto& k : board.keepouts)
            blocked.push_back(Shape::polygon(k.outline_um, k.cutouts_um));
        for (int i = 0; i < n * n; ++i) {
            const auto p = center(i);
            if (!board.inside_outline(p)) continue;
            if (std::any_of(board.outlines.begin(), board.outlines.end(), [&](const auto& ring) {
                    return dist_point_polyline_closed(p, ring) <= radius;
                })) continue;
            if (std::any_of(blocked.begin(), blocked.end(), [&](const auto& shape) {
                    return dist_point_shape(p, shape) <= radius;
                })) continue;
            plane_[i] = true;
            signal_[i] = std::none_of(anchors.begin(), anchors.end(), [&](const auto& a) {
                return a.second.body.inflated(radius).contains(p);
            });
        }
    }

    // Keep a fixed neighbour order. Retain only the ends and turns.
    std::vector<Vec2> corridor(Vec2 a, Vec2 b) const {
        const int start = nearest(a), end = nearest(b);
        if (start < 0 || start == end) return {};
        std::array<int, n * n> parent;
        parent.fill(-1);
        parent[start] = start;
        std::queue<int> todo;
        todo.push(start);
        while (!todo.empty() && parent[end] < 0) {
            const int i = todo.front();
            todo.pop();
            for (int j : {i - n, i - 1, i + 1, i + n}) {
                if (j < 0 || j >= n * n || std::abs(j % n - i % n) > 1 ||
                    !signal_[j] || parent[j] >= 0) continue;
                parent[j] = i;
                todo.push(j);
            }
        }
        if (parent[end] < 0) return {};
        std::vector<Vec2> path{center(end)};
        for (int i = end; i != start; i = parent[i]) {
            const int j = parent[i];
            if (j == start || i - j != j - parent[j]) path.push_back(center(j));
        }
        std::reverse(path.begin(), path.end());
        return path;
    }

    // Split a layer into strips. Clip each strip to runs of interior cells.
    std::vector<Box> partition(size_t index, size_t count) const {
        std::vector<Box> regions;
        const int left = static_cast<int>(n * index / count);
        const int right = static_cast<int>(n * (index + 1) / count);
        for (int y = 0; y < n; ++y) {
            for (int x = left; x < right;) {
                if (!plane_[y * n + x]) {
                    ++x;
                    continue;
                }
                const auto a = corner(x, y);
                while (x < right && plane_[y * n + x]) ++x;
                const auto b = corner(x, y + 1);
                if (!regions.empty() && regions.back().x0 == a.x && regions.back().x1 == b.x &&
                    regions.back().y1 == a.y)
                    regions.back().y1 = b.y;
                else
                    regions.push_back({a.x, a.y, b.x, b.y});
            }
        }
        return regions;
    }
};

void strings(std::ostream& out, const std::vector<std::string>& values) {
    out << '[';
    for (size_t i = 0; i < values.size(); ++i) out << (i ? "," : "") << quote(values[i]);
    out << ']';
}

void point_json(std::ostream& out, Vec2 p) {
    out << '[' << std::llround(p.x) << ',' << std::llround(p.y) << ']';
}

std::string proposal(const RoutingProposal& item) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "\"id\":" << quote(item.id) << ",\"kind\":" << quote(item.kind)
        << ",\"layer\":" << quote(item.layer) << ",\"members\":";
    strings(out, item.members);
    out << ",\"nets\":";
    strings(out, item.nets);
    out << ",\"path_um\":[";
    for (size_t i = 0; i < item.path_um.size(); ++i) {
        if (i) out << ',';
        point_json(out, item.path_um[i]);
    }
    out << "],\"via_clusters\":[";
    if (!item.path_um.empty()) {
        for (size_t i : {size_t{0}, item.path_um.size() - 1}) {
            out << (i ? "," : "") << "{\"center_um\":";
            point_json(out, item.path_um[i]);
            out << ",\"estimated_vias\":" << item.nets.size() << '}';
        }
    }
    out << "],\"regions_um\":[";
    for (size_t i = 0; i < item.regions_um.size(); ++i) {
        const auto& box = item.regions_um[i];
        out << (i ? "," : "") << '[' << std::llround(box.x0) << ',' << std::llround(box.y0)
            << ',' << std::llround(box.x1) << ',' << std::llround(box.y1) << ']';
    }
    out << ']';
    return out.str();
}

Json parse(std::string_view text) {
    Json value;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(value, error))
        throw std::invalid_argument("Invalid routing floorplan. " + error);
    return value;
}

// Compare by type and value. JSON object order and white space can change.
bool equal_json(const Json& a, const Json& b) {
    if (a.kind != b.kind) return false;
    if (a.kind == Json::Kind::String) return a.str_val == b.str_val;
    if (a.kind == Json::Kind::Number) return a.is_int && b.is_int && a.int_val == b.int_val;
    if (a.kind == Json::Kind::Array)
        return std::equal(a.arr_val.begin(), a.arr_val.end(), b.arr_val.begin(), b.arr_val.end(), equal_json);
    return a.kind == Json::Kind::Object &&
           std::equal(a.obj_val.begin(), a.obj_val.end(), b.obj_val.begin(), b.obj_val.end(),
                      [](const auto& x, const auto& y) { return x.first == y.first && equal_json(x.second, y.second); });
}

}  // namespace

RoutingFloorplan seed_routing_plan(const KiCadPcb& pcb, std::string_view dsn) {
    const auto board = extract_placement_board(pcb);
    Terminals terminals;
    const auto anchors = group(pcb, board, terminals);
    const DraftGrid grid(board, anchors);
    RoutingFloorplan plan{input_sha256(pcb.raw_text), obstacles(pcb), dsn.empty() ? "" : input_sha256(dsn), {}};
    for (const auto& [name, a] : anchors) {
        RoutingProposal item;
        item.kind = "group";
        item.id = "group/" + name;
        item.members = a.refs;
        plan.items.push_back(std::move(item));
    }

    std::vector<std::string> signals, planes;
    for (const auto& layer : pcb.layers) {
        if (!layer.is_copper) continue;
        (layer.raw_type == "power" ? planes : signals).push_back(layer.canonical_name);
    }
    if (planes.empty() && !signals.empty())
        planes.push_back(signals.size() > 2 ? signals[1] : signals.back());

    std::map<std::pair<std::string, std::string>, std::vector<std::string>> bundles;
    std::vector<std::string> rails;
    for (const auto& [name, refs] : terminals) {
        if (power(name)) {
            rails.push_back(name);
        } else if (refs.size() > 1) {
            const auto& first = *refs.begin();
            for (auto it = std::next(refs.begin()); it != refs.end(); ++it)
                bundles[{first, *it}].push_back(name);
        }
    }
    for (const auto& [pair, nets] : bundles) {
        if (nets.size() < 2 || signals.empty()) continue;
        RoutingProposal item;
        item.kind = "corridor";
        item.id = "corridor/" + std::to_string(pair.first.size()) + "/" + pair.first + "/" + pair.second;
        item.members = {pair.first, pair.second};
        item.nets = nets;
        item.layer = signals.front();
        item.path_um = grid.corridor(anchors.at(pair.first).center, anchors.at(pair.second).center);
        if (!item.path_um.empty()) plan.items.push_back(std::move(item));
    }
    for (size_t i = 0; i < rails.size() && !planes.empty(); ++i) {
        RoutingProposal item;
        item.kind = "plane";
        item.id = "plane/" + rails[i];
        item.nets = {rails[i]};
        item.layer = planes[i % planes.size()];
        const size_t count = 1 + (rails.size() - 1 - i % planes.size()) / planes.size();
        item.regions_um = grid.partition(i / planes.size(), count);
        if (!item.regions_um.empty()) plan.items.push_back(std::move(item));
    }
    return plan;
}

std::string format_routing_floorplan(const RoutingFloorplan& plan) {
    std::string json = "{\n  \"schema_version\":1,\n  \"board_sha256\":" + quote(plan.board_sha256) +
                       ",\n  \"obstacle_fingerprint\":" + quote(plan.obstacle_fingerprint) +
                       ",\n  \"dsn_sha256\":" + quote(plan.dsn_sha256) + ",\n  \"items\":[";
    for (const auto& item : plan.items) {
        const auto body = proposal(item);
        const auto binding = input_sha256(plan.board_sha256 + plan.obstacle_fingerprint + plan.dsn_sha256 + body);
        if (&item != &plan.items.front()) json += ',';
        json += "\n    {" + body + ",\"binding_sha256\":" + quote(binding) +
                ",\"state\":" + quote(states.at(static_cast<size_t>(item.state))) + "}";
    }
    return json + "\n  ]\n}\n";
}

RoutingFloorplan read_routing_floorplan(const KiCadPcb& pcb, std::string_view json, std::string_view dsn) {
    auto root = parse(json);
    auto& fields = root.obj_val;
    if (fields.size() != 5 || !fields.contains("board_sha256") || !fields.contains("obstacle_fingerprint") ||
        !fields.contains("dsn_sha256") || !fields.contains("items") || !fields.contains("schema_version") ||
        !fields.at("schema_version").is_int || fields.at("schema_version").int_val != 1 ||
        fields.at("items").kind != Json::Kind::Array)
        throw std::invalid_argument("Use routing floorplan schema version 1 with all five fields.");

    std::map<std::string, const Json*> supplied;
    std::string ids;
    for (const auto& item : fields.at("items").arr_val) {
        const auto id = item.obj_val.find("id");
        if (id == item.obj_val.end() || id->second.str_val.empty())
            throw std::invalid_argument("A floorplan item has no ID.");
        const auto& name = id->second.str_val;
        if (!supplied.emplace(name, &item).second)
            throw std::invalid_argument("Duplicate floorplan item " + quote(name));
        ids += " " + quote(name);
    }
    std::string drift;
    auto check = [&](const char* key, const std::string& value) {
        const auto& field = fields.at(key);
        if (field.kind != Json::Kind::String || field.str_val != value) drift += std::string(" ") + key;
    };
    check("board_sha256", input_sha256(pcb.raw_text));
    check("obstacle_fingerprint", obstacles(pcb));
    check("dsn_sha256", dsn.empty() ? "" : input_sha256(dsn));
    if (!drift.empty()) throw std::invalid_argument("Stale floorplan." + drift + " changed. Review" + ids);

    auto plan = seed_routing_plan(pcb, dsn);
    if (plan.items.empty()) throw std::invalid_argument("The board has no items to approve.");
    std::string errors;
    for (auto& item : plan.items) {
        const auto found = supplied.find(item.id);
        if (found == supplied.end()) {
            errors += " Missing " + quote(item.id);
            continue;
        }
        const auto& obj = found->second->obj_val;
        auto state = obj.find("state");
        if (state == obj.end() || state->second.kind != Json::Kind::String)
            throw std::invalid_argument("Missing state for " + quote(item.id));
        const auto pos = std::find(states.begin(), states.end(), state->second.str_val);
        if (pos == states.end()) throw std::invalid_argument("Invalid state for " + quote(item.id));
        item.state = static_cast<FloorplanDecision>(pos - states.begin());
    }
    // A valid file cannot omit a proposal, add one, or change the approved geometry.
    const auto expected = parse(format_routing_floorplan(plan));
    for (const auto& item : expected.obj_val.at("items").arr_val) {
        const auto& id = item.obj_val.at("id").str_val;
        if (auto it = supplied.find(id); it != supplied.end()) {
            if (!equal_json(item, *it->second)) errors += " Stale " + quote(id);
            supplied.erase(it);
        }
    }
    for (const auto& entry : supplied) errors += " Unknown " + quote(entry.first);
    if (!errors.empty()) throw std::invalid_argument("Invalid floorplan." + errors);
    return plan;
}

void require_approved_plan(const KiCadPcb& pcb, std::string_view json, std::string_view dsn) {
    const auto plan = read_routing_floorplan(pcb, json, dsn);
    std::string errors;
    for (const auto& item : plan.items)
        if (item.state != FloorplanDecision::Approved && item.state != FloorplanDecision::Locked)
            errors += " " + quote(item.id) + " (" + std::string(states.at(static_cast<size_t>(item.state))) + ")";
    if (!errors.empty()) throw std::invalid_argument("Approval required for" + errors);
}

}  // namespace kr

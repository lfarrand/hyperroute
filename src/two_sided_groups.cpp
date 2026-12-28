// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/two_sided_groups.hpp"

#include <algorithm>
#include <tuple>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

#include "strict_json.hpp"

namespace kr {
namespace {
using Json = detail::JsonValue;
using Kind = Json::Kind;
using Side = PlacerSide;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

Json parse(std::string_view text) {
    Json value;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(value, error)) throw std::invalid_argument(error);
    return value;
}

void fields(const Json& value, std::initializer_list<std::string_view> names) {
    require(value.kind == Kind::Object, "Expected an object.");
    for (const auto& [name, field] : value.obj_val)
        require(std::find(names.begin(), names.end(), name) != names.end(), "Unknown field " + name);
}

const Json& get(const Json& obj, const char* key) {
    const auto it = obj.obj_val.find(key);
    require(it != obj.obj_val.end(), std::string("Missing field ") + key);
    return it->second;
}

std::string text(const Json& obj, const char* key) {
    const auto& v = get(obj, key);
    require(v.kind == Kind::String && !v.str_val.empty(), std::string("Invalid name for ") + key);
    return v.str_val;
}

double number(const Json& v) {
    require(v.kind == Kind::Number && std::isfinite(v.num_val), "Expected a finite number.");
    return v.num_val;
}

Side face(const Json& obj) {
    const auto side = text(obj, "side");
    require(side == "front" || side == "back", "Invalid side " + side);
    return side == "front" ? Side::Front : Side::Back;
}

bool valid(const Box& b) {
    return std::isfinite(b.x0) && std::isfinite(b.y0) && std::isfinite(b.x1) && std::isfinite(b.y1) &&
           b.x0 < b.x1 && b.y0 < b.y1;
}

void validate(const TwoSidedRules& rules) {
    std::set<std::string> ids;
    auto add = [&](const std::string& id) {
        require(!id.empty() && id.front() != '@' && ids.insert(id).second, "Invalid or repeated rule ID " + id);
    };
    require(std::isfinite(rules.second_pass_cost_um) && rules.second_pass_cost_um >= 0, "Invalid pass cost.");
    for (const auto& [ref, h] : rules.heights_um)
        require(!ref.empty() && std::isfinite(h) && h >= 0, "Invalid height for " + ref);
    for (const auto& rule : rules.relations) add(rule.id);
    for (const auto& pin : rules.fixed) add(pin.id);
    for (const auto& zone : rules.zones) {
        add(zone.id);
        require(valid(zone.rect_um), "Invalid rectangle for " + zone.id);
        if (zone.max_height_um)
            require(std::isfinite(*zone.max_height_um) && *zone.max_height_um >= 0, "Invalid limit for " + zone.id);
    }
}

}  // namespace

TwoSidedRules parse_two_sided_groups(std::string_view json) {
    TwoSidedRules rules;
    const auto root = parse(json);
    fields(root, {"relations", "fixed", "keepouts", "height_zones", "heights_um", "second_pass_cost_um"});
    for (const auto& [key, value] : root.obj_val) {
        if (key == "second_pass_cost_um") {
            rules.second_pass_cost_um = number(value);
            continue;
        }
        if (key == "heights_um") {
            require(value.kind == Kind::Object, "Expected a height table.");
            for (const auto& [ref, h] : value.obj_val) rules.heights_um.emplace(ref, number(h));
            continue;
        }
        require(value.kind == Kind::Array, "Expected an array for " + key);
        for (const auto& row : value.arr_val) {
            const auto id = text(row, "id");
            if (key == "relations") {
                fields(row, {"id", "ref", "kind", "target"});
                const auto kind = text(row, "kind");
                require(kind == "same_side_as" || kind == "opposite_side_of" || kind == "under_ic",
                        "Unknown relation " + kind);
                rules.relations.push_back({id, text(row, "ref"), text(row, "target"),
                    kind == "same_side_as" ? SideRelationKind::Same :
                    kind == "under_ic" ? SideRelationKind::UnderIc : SideRelationKind::Opposite});
            } else if (key == "fixed") {
                fields(row, {"id", "ref", "side"});
                rules.fixed.push_back({id, text(row, "ref"), face(row)});
            } else {
                fields(row, {"id", "side", "rect_um", "max_height_um"});
                const auto& rect = get(row, "rect_um");
                require(rect.kind == Kind::Array && rect.arr_val.size() == 4, "Expected four coordinates.");
                const auto& a = rect.arr_val;
                SideZone zone{id, face(row), {number(a[0]), number(a[1]), number(a[2]), number(a[3])}, {}};
                if (key == "height_zones") zone.max_height_um = number(get(row, "max_height_um"));
                else require(!row.obj_val.contains("max_height_um"), "A keepout cannot have a height limit.");
                rules.zones.push_back(zone);
            }
        }
    }
    validate(rules);
    return rules;
}

namespace {
// A literal is a part index times two plus the side bit. XOR with 1 changes the side.
using Lit = std::size_t;
using Ids = std::set<std::string>;
constexpr Lit bit(Side side) { return side == Side::Back ? 1 : 0; }
constexpr Side side_of(Lit x) { return x % 2 ? Side::Back : Side::Front; }

struct Edge {
    Lit from, to;
    std::string id;
    bool operator==(const Edge&) const = default;
};

struct Problem {
    std::vector<std::string> refs;
    std::vector<std::size_t> index;
    std::vector<std::vector<Edge>> graph;
    std::vector<std::vector<Lit>> links;
    std::map<std::string, std::string> kinds;

    void forbid(Lit a, Lit b, const std::string& id, const std::string& kind) {
        kinds.emplace(id, kind);
        graph[a].push_back({a, b ^ 1, id});
        if (a != b) graph[b].push_back({b, a ^ 1, id});
    }
};

bool overlap(const Box& a, const Box& b) {
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

Problem compile(const PlacerBoard& board, const TwoSidedRules& rules) {
    validate(rules);
    Problem p;
    std::map<std::string, std::size_t> order;
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        const auto& ref = board.parts[i].ref;
        require(!ref.empty() && order.emplace(ref, i).second, "Invalid or repeated part " + ref);
    }
    const auto n = order.size();
    p.graph.resize(2 * n);
    p.links.resize(n);
    std::map<std::string, Lit> ids;
    std::vector<Box> boxes;
    for (const auto& [ref, index] : order) {
        const Lit a = boxes.size();
        ids.emplace(ref, a);
        p.refs.push_back(ref);
        p.index.push_back(index);
        auto part = board.parts[index];
        if (part.locked || !part.allow_side_flip) {
            const Lit blocked = a + (bit(part.side) ^ 1);
            p.forbid(blocked, blocked, "@fixed/" + ref, "fixed");
        }
        for (Side side : {Side::Front, Side::Back}) {
            part.side = side;
            const auto box = placer_part_courtyard_world(part);
            require(valid(box), "Invalid courtyard for " + ref);
            boxes.push_back(box);
        }
        for (const auto& z : rules.zones) {
            const Lit x = a + bit(z.side);
            if (!overlap(boxes[x], z.rect_um)) continue;
            if (z.max_height_um) {
                require(rules.heights_um.contains(ref), "Missing height for " + ref);
                if (rules.heights_um.at(ref) <= *z.max_height_um) continue;
            }
            p.forbid(x, x, z.id, z.max_height_um ? "height" : "keepout");
        }
    }
    auto find = [&](const std::string& ref) {
        require(ids.contains(ref), "Unknown part " + ref);
        return ids.at(ref);
    };
    for (const auto& [ref, height] : rules.heights_um) find(ref);
    for (const auto& pin : rules.fixed) {
        const Lit blocked = find(pin.ref) + (bit(pin.side) ^ 1);
        p.forbid(blocked, blocked, pin.id, "fixed");
    }
    for (const auto& r : rules.relations) {
        const Lit a = find(r.ref), b = find(r.target);
        const bool opposite = r.kind != SideRelationKind::Same;
        p.links[a / 2].push_back(b + opposite);
        p.links[b / 2].push_back(a + opposite);
        const bool under = r.kind == SideRelationKind::UnderIc;
        const auto kind = under ? "under_ic" : opposite ? "opposite_side_of" : "same_side_as";
        for (Lit x : {a, a + 1}) {
            const Lit y = b + ((x % 2) ^ opposite);
            p.forbid(x, y ^ 1, r.id, kind);
            if (under && !overlap(boxes[x], boxes[y])) p.forbid(x, y, r.id, kind);
        }
    }
    // Use the actual mirrored courtyard for each side. Contact at an edge is legal.
    for (Lit a = 0; a < boxes.size(); ++a)
        for (Lit b = a + 2; b < boxes.size(); b += 2)
            if (overlap(boxes[a], boxes[b]))
                p.forbid(a, b, "@pair/" + std::to_string(a / 2) + "/" + std::to_string(b / 2), "courtyard");
    for (auto& edges : p.graph)
        std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) {
            // Prefer a declared link if the courtyard gives the same implication.
            if (a.id.starts_with("@pair/") != b.id.starts_with("@pair/"))
                return b.id.starts_with("@pair/");
            return std::tie(a.id, a.to) < std::tie(b.id, b.to);
        });
    return p;
}

using Assignment = std::vector<bool>;

bool legal(const Problem& p, const Assignment& selected, const Ids* only = nullptr) {
    for (Lit x = 0; x < selected.size(); ++x) {
        if (selected[x] == selected[x ^ 1]) return false;
        if (!selected[x]) continue;
        for (const auto& e : p.graph[x])
            if ((!only || only->contains(e.id)) && !selected[e.to]) return false;
    }
    return true;
}

// Each rule forbids a pair of literals. In this binary problem a consistent
// implication closure can extend to a model if the problem has a model.
// If a choice implies both sides, undo only that choice and try its complement.
std::optional<Assignment> assign(const Problem& p, const Ids* only = nullptr) {
    Assignment selected(p.graph.size());
    std::vector<Lit> trail;
    auto choose = [&](Lit first) {
        const auto start = trail.size();
        selected[first] = true;
        trail.push_back(first);
        for (auto i = start; i < trail.size(); ++i) {
            for (const auto& e : p.graph[trail[i]]) {
                if ((only && !only->contains(e.id)) || selected[e.to]) continue;
                if (selected[e.to ^ 1]) {
                    while (trail.size() > start) {
                        selected[trail.back()] = false;
                        trail.pop_back();
                    }
                    return false;
                }
                selected[e.to] = true;
                trail.push_back(e.to);
            }
        }
        return true;
    };
    for (Lit a = 0; a < selected.size(); a += 2)
        if (!selected[a] && !selected[a + 1] && !choose(a) && !choose(a + 1)) return std::nullopt;
    return selected;
}

using Path = std::vector<Edge>;

Path path_to_opposite(const Problem& p, Lit start, const Ids* only) {
    std::vector<const Edge*> prev(p.graph.size());
    std::vector<Lit> queue{start};
    for (std::size_t i = 0; i < queue.size(); ++i) {
        for (const auto& e : p.graph[queue[i]]) {
            if (e.to == start || prev[e.to] || (only && !only->contains(e.id))) continue;
            prev[e.to] = &e;
            if (e.to == (start ^ 1)) {
                Path path;
                for (Lit x = e.to; x != start; x = prev[x]->from) path.push_back(*prev[x]);
                std::reverse(path.begin(), path.end());
                return path;
            }
            queue.push_back(e.to);
        }
    }
    return {};
}

Path contradiction(const Problem& p, const Ids* only) {
    for (Lit a = 0; a < p.graph.size(); a += 2) {
        auto path = path_to_opposite(p, a, only);
        if (path.empty()) continue;
        const auto back = path_to_opposite(p, a + 1, only);
        if (back.empty()) continue;
        path.insert(path.end(), back.begin(), back.end());
        return path;
    }
    throw std::logic_error("The side conflict has no proof.");
}

std::string quote(std::string_view name) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : name) {
        if (c < 32) {
            out += "\\u00";
            out += digits[c >> 4];
            out += digits[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

Ids rule_ids(const Path& path) {
    Ids ids;
    for (const auto& e : path) ids.insert(e.id);
    return ids;
}

std::string render(const Problem& p, const Path& path) {
    Ids refs, kinds;
    std::string edges;
    auto endpoint = [&](Lit x) {
        refs.insert(p.refs[x / 2]);
        return "[" + quote(p.refs[x / 2]) + "," + (x % 2 ? "\"back\"]" : "\"front\"]");
    };
    for (const auto& e : path) {
        if (!edges.empty()) edges += ',';
        const auto& kind = p.kinds.at(e.id);
        kinds.insert(kind);
        edges += "{\"from\":" + endpoint(e.from) + ",\"to\":" + endpoint(e.to) +
                 ",\"id\":" + quote(e.id) + ",\"kind\":" + quote(kind) + "}";
    }
    std::string kind = "odd_cycle";
    if (kinds.contains("courtyard")) kind = "courtyard";
    else if (kinds.contains("height")) kind = "height";
    else if (kinds.contains("keepout")) kind = "keepout";
    else if (kinds.contains("fixed")) kind = "fixed_face";
    else if (kinds.contains("under_ic")) {
        // A missing overlap can block both faces without an odd cycle.
        for (const auto& e : path)
            if (p.kinds.at(e.id) == "under_ic" && (e.from % 2 == e.to % 2)) kind = "under_ic";
    }
    std::string names, relax;
    for (const auto& ref : refs) {
        if (!names.empty()) names += ',';
        names += quote(ref);
    }
    for (const auto& id : rule_ids(path)) {
        if (!relax.empty()) relax += ',';
        relax += "{\"remove\":" + quote(id) + "}";
    }
    return "{\"scope\":\"fixed_poses\",\"kind\":" + quote(kind) +
           ",\"reason\":\"Each side of the first part implies the other side.\",\"refs\":[" +
           names + "],\"edges\":[" + edges + "],\"relaxations\":[" + relax + "]}";
}

std::string certificate(const Problem& p) {
    const auto candidates = rule_ids(contradiction(p, nullptr));
    auto core = candidates;
    for (const auto& id : candidates) {
        core.erase(id);
        if (assign(p, &core)) core.insert(id);
    }
    return render(p, contradiction(p, &core));
}

using Group = std::vector<Lit>;

std::vector<Group> components(const Problem& p) {
    std::vector<Group> groups;
    std::vector<bool> seen(p.refs.size());
    for (Lit i = 0; i < seen.size(); ++i) {
        if (seen[i]) continue;
        seen[i] = true;
        Group group{2 * i};
        for (std::size_t j = 0; j < group.size(); ++j) {
            const Lit x = group[j];
            for (Lit link : p.links[x / 2]) {
                if (seen[link / 2]) continue;
                seen[link / 2] = true;
                group.push_back(link ^ (x % 2));
            }
        }
        groups.push_back(std::move(group));
    }
    return groups;
}

void toggle(Assignment& selected, const Group& group) {
    for (Lit x : group) {
        selected[x].flip();
        selected[x ^ 1].flip();
    }
}

void apply(PlacerBoard& board, const Problem& p, const Assignment& selected) {
    for (Lit i = 0; i < p.index.size(); ++i)
        board.parts[p.index[i]].side = selected[2 * i] ? Side::Front : Side::Back;
}

bool both_sides(const PlacerBoard& board) {
    return std::any_of(board.parts.begin(), board.parts.end(),
                       [&](const auto& part) { return part.side != board.parts.front().side; });
}

}  // namespace

double two_sided_score(const PlacerBoard& board, double second_pass_cost_um) {
    require(std::isfinite(second_pass_cost_um) && second_pass_cost_um >= 0, "Invalid pass cost.");
    return compute_weighted_hpwl(board) + (both_sides(board) ? second_pass_cost_um : 0);
}

SideSolution solve_two_sided_groups(PlacerBoard& board, const TwoSidedRules& rules) {
    if (rules.relations.empty() && rules.fixed.empty() && rules.zones.empty() &&
        rules.heights_um.empty() && rules.second_pass_cost_um == 0) return {};
    const auto p = compile(board, rules);
    auto best = assign(p);
    if (!best) return {{}, certificate(p)};

    const auto groups = components(p);
    auto trial = board;
    apply(trial, p, *best);
    double score = two_sided_score(trial, rules.second_pass_cost_um);
    bool mixed = both_sides(trial);
    auto consider = [&](const Assignment& candidate) {
        if (!legal(p, candidate)) return;
        apply(trial, p, candidate);
        const double cost = two_sided_score(trial, rules.second_pass_cost_um);
        if (cost < score || (cost == score && mixed && !both_sides(trial))) {
            *best = candidate;
            score = cost;
            mixed = both_sides(trial);
        }
    };
    // A single group move cannot always remove the second pass.
    Assignment all_front(p.graph.size());
    for (Lit a = 0; a < all_front.size(); a += 2) all_front[a] = true;
    consider(all_front);
    all_front.flip();
    consider(all_front);
    for (const auto& group : groups) {
        auto candidate = *best;
        toggle(candidate, group);
        consider(candidate);
    }
    SideSolution result;
    for (const auto& group : groups) {
        SideGroup out;
        for (Lit x : group) out.base.emplace(p.refs[x / 2], side_of(x));
        out.mirror = !(*best)[group.front()];
        result.groups.push_back(std::move(out));
    }
    apply(board, p, *best);
    return result;
}

bool flip_two_sided_group(PlacerBoard& board, const TwoSidedRules& rules, std::string_view member) {
    const auto p = compile(board, rules);
    Assignment selected(p.graph.size());
    for (Lit i = 0; i < p.index.size(); ++i) selected[2 * i + bit(board.parts[p.index[i]].side)] = true;
    if (!legal(p, selected)) return false;
    for (const auto& group : components(p)) {
        if (std::none_of(group.begin(), group.end(), [&](Lit x) { return p.refs[x / 2] == member; })) continue;
        toggle(selected, group);
        if (!legal(p, selected)) return false;
        apply(board, p, selected);
        return true;
    }
    return false;
}

bool verify_side_certificate(const PlacerBoard& board, const TwoSidedRules& rules,
                             std::string_view certificate_json) {
    try {
        const auto p = compile(board, rules);
        const auto root = parse(certificate_json);
        auto literal = [&](const Json& v) {
            require(v.kind == Kind::Array && v.arr_val.size() == 2, "Invalid endpoint.");
            const auto& ref = v.arr_val[0].str_val;
            const auto pos = std::lower_bound(p.refs.begin(), p.refs.end(), ref);
            require(pos != p.refs.end() && *pos == ref, "Unknown endpoint.");
            return 2 * static_cast<Lit>(pos - p.refs.begin()) + (v.arr_val[1].str_val == "back");
        };
        Path path;
        bool opposite = false;
        for (const auto& row : get(root, "edges").arr_val) {
            const Edge e{literal(get(row, "from")), literal(get(row, "to")), text(row, "id")};
            const auto& allowed = p.graph[e.from];
            if (std::find(allowed.begin(), allowed.end(), e) == allowed.end()) return false;
            if (!path.empty() && path.back().to != e.from) return false;
            path.push_back(e);
            if (e.to == (path.front().from ^ 1)) opposite = true;
        }
        // A closed walk through a literal and its complement proves the conflict.
        if (!opposite || path.back().to != path.front().from || render(p, path) != certificate_json) return false;
        const auto ids = rule_ids(path);
        for (const auto& id : ids) {
            auto reduced = ids;
            reduced.erase(id);
            const auto witness = assign(p, &reduced);
            if (!witness || !legal(p, *witness, &reduced)) return false;
        }
        return true;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

}  // namespace kr

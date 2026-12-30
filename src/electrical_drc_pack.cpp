// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/electrical_drc_pack.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <future>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace kr::edrc {
namespace {

void require(bool ok) {
    if (!ok) throw std::invalid_argument("invalid electrical rule, geometry or ShareList");
}

bool positive(double n) { return n > 0 && std::isfinite(n); }
bool finite(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

void validate_shape(const Shape& s) {
    if (s.kind == Shape::Kind::Polygon) {
        require(s.pts.size() >= 3 && std::all_of(s.pts.begin(), s.pts.end(), finite));
    } else {
        require((s.kind == Shape::Kind::Circle || s.kind == Shape::Kind::Capsule) &&
                finite(s.a) && finite(s.b) && s.r >= 0 && std::isfinite(s.r));
    }
    for (const auto& h : s.holes) validate_shape(h);
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        require(c >= 32 && c <= 126);
        if (c == '"' || c == '\\') out += '\\';
        out += static_cast<char>(c);
    }
    return out + '"';
}

using Areas = std::map<std::string, Shape>;

Areas validate(const Deck& d) {
    require(d.max_stitch_radius_um >= 0 && d.flight_divisor > 0 &&
            d.max_exposed_um >= 0 && d.max_standoff_um >= 0);
    std::set<std::string> rules{"split", "stitch", "flight", "clock", "pitch", "protection"};
    auto material = [](Material m) { return m >= Material::Copper && m <= Material::Dielectric; };
    for (const auto& [name, c] : d.custom)
        require(!name.empty() && rules.insert(name).second && c.minimum_um > 0 &&
                material(c.first) && material(c.second));
    Areas areas;
    for (const auto& [name, points] : d.areas) {
        require(!name.empty() && points.size() >= 3);
        std::vector<Vec2> p;
        for (auto [x, y] : points) p.push_back({double(x), double(y)});
        const size_t n = p.size();
        double area = 0;
        for (size_t i = 0; i < n; ++i) {
            const auto a = p[i], b = p[(i + 1) % n];
            require(norm(b - a) > 0);
            area += cross(a, b);
            for (size_t j = i + 2; j < n; ++j)
                if ((j + 1) % n != i) require(!segments_intersect(a, b, p[j], p[(j + 1) % n]));
        }
        require(area != 0);
        areas.emplace(name, Shape::polygon(p));
    }
    for (const auto& [name, scope] : d.scopes)
        require(rules.contains(name) && areas.contains(scope.area));
    for (const auto& w : d.waivers)
        require(rules.contains(w.rule) && !w.subject.empty() && !w.reason.empty());
    return areas;
}

using Json = detail::JsonValue;
const std::vector<Json>& array(const Json& v) {
    require(v.kind == Json::Kind::Array);
    return v.arr_val;
}
const std::string& string(const Json& v) {
    require(v.kind == Json::Kind::String);
    return v.str_val;
}
int integer(const Json& v) {
    require(v.is_int && v.int_val >= std::numeric_limits<int>::min() &&
            v.int_val <= std::numeric_limits<int>::max());
    return static_cast<int>(v.int_val);
}

}  // namespace

ShareList export_sharelist(const Deck& d) {
    validate(d);
    using std::to_string;
    std::string json = "{\"areas\":[";
    auto row = [&](const std::string& contents) {
        if (json.back() != '[') json += ',';
        json += '[' + contents + ']';
    };
    for (const auto& [name, points] : d.areas) {
        std::string s = quote(name);
        for (auto [x, y] : points) s += ",[" + to_string(x) + "," + to_string(y) + "]";
        row(s);
    }
    json += "],\"custom\":[";
    for (const auto& [name, c] : d.custom)
        row(quote(name) + "," + to_string(int(c.first)) + "," + to_string(int(c.second)) + "," +
            to_string(c.minimum_um) + "," + quote(c.first_layer) + "," + quote(c.second_layer));
    json += "],\"limits\":[" + to_string(d.max_stitch_radius_um) + "," + to_string(d.flight_divisor) +
            "," + to_string(d.max_exposed_um) + "," + to_string(d.max_standoff_um) + "],\"scopes\":[";
    for (const auto& [name, s] : d.scopes)
        row(quote(name) + "," + quote(s.area) + "," + to_string(s.outside));
    json += "],\"waivers\":[";
    for (const auto& w : d.waivers)
        row(quote(w.rule) + "," + quote(w.subject) + "," + quote(w.related) + "," + quote(w.reason));
    json += "]}";
    return {json, input_sha256(json)};
}

Deck import_sharelist(const ShareList& share) {
    require(input_sha256(share.json) == share.sha256);
    Json root;
    std::string error;
    require(detail::StrictJsonParser(share.json).parse(root, error));
    Deck d;
    const auto& obj = root.obj_val;
    const auto& l = array(obj.at("limits"));
    d.max_stitch_radius_um = integer(l.at(0));
    d.flight_divisor = integer(l.at(1));
    d.max_exposed_um = integer(l.at(2));
    d.max_standoff_um = integer(l.at(3));
    for (const auto& v : array(obj.at("areas"))) {
        const auto& r = array(v);
        auto& p = d.areas[string(r.at(0))];
        for (size_t i = 1; i < r.size(); ++i) {
            const auto& point = array(r[i]);
            p.emplace_back(integer(point.at(0)), integer(point.at(1)));
        }
    }
    for (const auto& v : array(obj.at("custom"))) {
        const auto& r = array(v);
        d.custom[string(r.at(0))] = {Material(integer(r.at(1))), Material(integer(r.at(2))),
                                     integer(r.at(3)), string(r.at(4)), string(r.at(5))};
    }
    for (const auto& v : array(obj.at("scopes"))) {
        const auto& r = array(v);
        d.scopes[string(r.at(0))] = {string(r.at(1)), integer(r.at(2)) != 0};
    }
    for (const auto& v : array(obj.at("waivers"))) {
        const auto& r = array(v);
        d.waivers.insert({string(r.at(0)), string(r.at(1)), string(r.at(2)), string(r.at(3))});
    }
    require(export_sharelist(d).json == share.json);
    return d;
}

namespace {

struct Screening {
    const Deck& deck;
    const Areas& areas;
    std::vector<Finding> findings;

    void flag(const std::string& rule, const Shape& site, const std::string& id, const std::string& related,
              const std::string& reason, double measured, double limit) {
        if (auto it = deck.scopes.find(rule); it != deck.scopes.end()) {
            const auto& scope = it->second;
            const bool touches = dist_shape_shape(site, areas.at(scope.area)) <= kZeroGap;
            if (touches == scope.outside) return;
        }
        const auto w = deck.waivers.lower_bound({rule, id, related, {}});
        const bool waived = w != deck.waivers.end() && w->rule == rule && w->subject == id && w->related == related;
        findings.push_back({rule, id, related, reason, measured, limit, waived});
    }

    void perimeter(const Perimeter& edge) {
        require(positive(edge.length_um) && positive(edge.harmonic_mhz) && edge.effective_er >= 1 &&
                std::isfinite(edge.effective_er));
        const double limit = 299792458.0 / edge.harmonic_mhz / std::sqrt(edge.effective_er) / 20;
        auto vias = edge.ground;
        for (const auto& v : vias)
            require(finite(v.position) && v.offset_um >= 0 && v.offset_um < edge.length_um);
        std::sort(vias.begin(), vias.end(), [](const auto& a, const auto& b) {
            return std::tie(a.offset_um, a.id) < std::tie(b.offset_um, b.id);
        });
        if (vias.empty()) {
            require(!deck.scopes.contains("pitch"));  // No location to scope.
            flag("pitch", {}, "perimeter", {}, "no ground fence", edge.length_um, limit);
        }
        for (size_t i = 0; i < vias.size(); ++i) {
            const auto& a = vias[i];
            const auto& b = vias[(i + 1) % vias.size()];
            const double pitch = b.offset_um - a.offset_um + (i + 1 == vias.size() ? edge.length_um : 0);
            if (pitch > limit)
                flag("pitch", Shape::capsule(a.position, b.position, 0), a.id, b.id, "ground gap", pitch, limit);
        }
    }

    void clearance(const Context3D& scene, const std::string& name, const Clearance3D& c) {
        auto matches = [](const Solid& s, Material m, const std::string& l) {
            return s.material == m && (l.empty() || s.layer == l);
        };
        require((c.first_layer.empty() || scene.stackup.contains(c.first_layer)) &&
                (c.second_layer.empty() || scene.stackup.contains(c.second_layer)));
        for (const auto& a : scene.solids) {
            if (!matches(a, c.first, c.first_layer)) continue;
            for (const auto& b : scene.solids) {
                if (&a == &b || !matches(b, c.second, c.second_layer)) continue;
                if (b.id < a.id && matches(b, c.first, c.first_layer) && matches(a, c.second, c.second_layer))
                    continue;
                const auto u = scene.stackup.at(a.layer), v = scene.stackup.at(b.layer);
                const double dz = std::max({0.0, u.bottom_um - v.top_um, v.bottom_um - u.top_um});
                const double gap = norm({dist_shape_shape(a.footprint, b.footprint), dz});
                if (gap < c.minimum_um)
                    flag(name, a.footprint, a.id, b.id, "solid clearance", gap, c.minimum_um);
            }
        }
    }
};

}  // namespace

std::vector<Finding> audit(const BoardView& board, const Deck& deck, unsigned threads) {
    const auto areas = validate(deck);
    require(threads > 0);
    for (const auto& ic : board.ics) {
        require(!ic.reference_layer.empty());
        validate_shape(ic.body);
    }
    for (const auto& split : board.splits) validate_shape(split.void_shape);
    for (const auto& c : board.clocks) validate_shape(c.trace);
    for (const auto& p : board.paths) {
        validate_shape(p.body);
        for (const auto& trace : p.noisy_underlying_copper) validate_shape(trace);
    }
    std::set<std::string> ids;
    for (const auto& s : board.scene.solids) {
        validate_shape(s.footprint);
        require(s.material >= Material::Copper && s.material <= Material::Dielectric);
        require(!s.id.empty() && ids.insert(s.id).second && board.scene.stackup.contains(s.layer));
        const auto z = board.scene.stackup.at(s.layer);
        require(std::isfinite(z.bottom_um) && positive(z.top_um - z.bottom_um));
    }
    // Partition whole checks. Each worker owns its findings, including waiver state.
    const unsigned workers = std::min(threads, 7u);
    auto run = [&](unsigned worker) {
        Screening screen{deck, areas, {}};
        if (worker == 0) {
            for (const auto& ic : board.ics)
                for (const auto& split : board.splits)
                    if (ic.reference_layer == split.layer && dist_shape_shape(ic.body, split.void_shape) <= kZeroGap)
                        screen.flag("split", ic.body, ic.id, split.layer, "reference discontinuity", 0, 0);
        }
        if (worker == 1 % workers) {
            for (const auto& v : board.vias) {
                if (!v.high_speed) continue;
                require(finite(v.position) && !v.from_net.empty() && !v.to_net.empty());
                if (v.from_net == v.to_net) continue;
                double nearest = -1;
                for (const auto& c : board.capacitors) {
                    require(finite(c.position));
                    if (std::minmax(c.from_net, c.to_net) != std::minmax(v.from_net, v.to_net)) continue;
                    const double d = norm(c.position - v.position);
                    if (nearest < 0 || d < nearest) nearest = d;
                }
                if (nearest < 0 || nearest > deck.max_stitch_radius_um)
                    screen.flag("stitch", Shape::circle(v.position, 0), v.id, {}, "return capacitor",
                                nearest, deck.max_stitch_radius_um);
            }
        }
        if (worker == 2 % workers) {
            for (const auto& n : board.nets) {
                require(finite(n.origin) && n.length_um >= 0 && std::isfinite(n.length_um) &&
                        positive(n.velocity_um_per_ps) && positive(n.rise_ps));
                const double flight = n.length_um / n.velocity_um_per_ps, limit = n.rise_ps / deck.flight_divisor;
                if (!n.controlled && !n.terminated && flight > limit)
                    screen.flag("flight", Shape::circle(n.origin, 0), n.id, {}, "flight time", flight, limit);
            }
        }
        if (worker == 3 % workers) {
            for (const auto& c : board.clocks) {
                require(c.unshielded_um >= 0 && std::isfinite(c.unshielded_um));
                if (c.layer != "F.Cu" && c.layer != "B.Cu") continue;
                if (!c.adjacent_ground_guard || c.unshielded_um > deck.max_exposed_um)
                    screen.flag("clock", c.trace, c.id, c.layer,
                                c.adjacent_ground_guard ? "exposed length" : "no ground guard",
                                c.unshielded_um, deck.max_exposed_um);
            }
        }
        if (worker == 4 % workers)
            for (const auto& edge : board.edges) screen.perimeter(edge);
        if (worker == 5 % workers) {
            for (const auto& p : board.paths) {
                require(p.route.size() >= 2 && std::all_of(p.route.begin(), p.route.end(), finite));
                double length = 0;
                for (size_t i = 1; i < p.route.size(); ++i) length += norm(p.route[i] - p.route[i - 1]);
                if (length > deck.max_standoff_um)
                    screen.flag("protection", p.body, p.connector_pin, p.device, "trace standoff",
                                length, deck.max_standoff_um);
                for (const auto& trace : p.noisy_underlying_copper)
                    if (dist_shape_shape(p.body, trace) <= kZeroGap) {
                        screen.flag("protection", p.body, p.connector_pin, p.device, "noisy crossing", 1, 0);
                        break;
                    }
            }
        }
        if (worker == 6 % workers)
            for (const auto& [name, rule] : deck.custom) screen.clearance(board.scene, name, rule);
        return std::move(screen.findings);
    };
    std::vector<std::future<std::vector<Finding>>> tasks;
    for (unsigned i = 1; i < workers; ++i) tasks.push_back(std::async(std::launch::async, run, i));
    auto out = run(0);
    for (auto& task : tasks) {
        auto next = task.get();
        out.insert(out.end(), next.begin(), next.end());
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace kr::edrc

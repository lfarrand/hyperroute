// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/srj_io.hpp"
#include "kr/copper_connected.hpp"
#include "strict_json.hpp"
#include <algorithm>
#include <charconv>
#include <map>
#include <set>
#include <tuple>

namespace kr {
SrjError::SrjError(std::string reason, std::size_t count)
    : std::invalid_argument("SRJ unsupported_exclusions=" + std::to_string(count) + ": " + reason),
      unsupported_exclusions(count), reason(std::move(reason)) {}

namespace {
using Json = detail::JsonValue;
using Kind = Json::Kind;
using Names = std::map<std::string, int>;

void require(bool ok, const std::string& reason) {
    if (!ok) throw SrjError(reason);
}

void fields(const Json& v, std::initializer_list<std::string_view> allowed) {
    require(v.kind == Kind::Object, "expected object");
    for (const auto& [key, value] : v.obj_val)
        require(std::find(allowed.begin(), allowed.end(), key) != allowed.end(), "unsupported field " + key);
}

const Json& get(const Json& v, const char* key) {
    auto it = v.obj_val.find(key);
    require(it != v.obj_val.end(), std::string("missing ") + key);
    return it->second;
}

const std::vector<Json>& array(const Json& v, const char* key) {
    const auto& a = get(v, key);
    require(a.kind == Kind::Array, std::string("expected array ") + key);
    return a.arr_val;
}

const std::string& name(const Json& v) {
    require(v.kind == Kind::String && !v.str_val.empty() &&
            std::none_of(v.str_val.begin(), v.str_val.end(), [](unsigned char c) { return c < 32; }),
            "expected nonempty identifier");
    return v.str_val;
}

double um(const Json& v, const char* key, bool positive = true) {
    const auto& n = get(v, key);
    double length = n.num_val * 1000;
    require(n.kind == Kind::Number && valid_length_um(std::abs(length)) && (!positive || length > 0),
            std::string("invalid dimension ") + key);
    return length;
}

double rule(const Json& v, const char* key, double fallback) {
    return v.obj_val.contains(key) ? um(v, key) : fallback;
}

double aliased(const Json& v, const char* key, const char* alias) {
    if (!v.obj_val.contains(key)) return um(v, alias);
    double value = um(v, key);
    require(value == rule(v, alias, value), std::string("conflicting ") + alias);
    return value;
}

Vec2 in_bounds(Vec2 p, const Board& b) {
    const auto& box = b.boundaries.front();
    require(p.x >= box[0].x && p.y >= box[0].y && p.x <= box[2].x && p.y <= box[2].y,
            "point outside bounds");
    return p;
}

Vec2 point(const Json& v, const Board& b) {
    return in_bounds({um(v, "x", false), um(v, "y", false)}, b);
}

int layer(const Json& v, const Board& b) {
    int index = b.layer_index(name(v));
    require(index >= 0, "unknown layer " + v.str_val);
    return index;
}

int owner(const Json& v, const Names& names) {
    const auto it = names.find(name(v));
    require(it != names.end(), "unknown connection " + v.str_val);
    return it->second;
}

void connection(const Json& c, SrjProblem& problem, Names& names, std::set<std::string>& pins, double minimum) {
    fields(c, {"name", "id", "pointsToConnect", "nominalTraceWidth", "clearance", "metadata"});
    auto& b = problem.board;
    Net n;
    n.name = name(get(c, "name"));
    const int index = static_cast<int>(b.nets.size());
    require(!names.contains(n.name), "duplicate connection " + n.name);
    std::string id;
    if (c.obj_val.contains("id")) {
        id = name(get(c, "id"));
        require(!names.contains(id), "duplicate connection id " + id);
    }
    n.width = rule(c, "nominalTraceWidth", b.default_width);
    n.min_width = minimum;
    require(n.width >= minimum, "nominal width below minimum");
    n.clearance = rule(c, "clearance", b.default_clearance);
    n.via = b.layers.size() == 1 ? -1 : 0;
    std::set<std::tuple<double, double, int>> seen;
    std::set<std::string> local_pins;
    const auto& points = array(c, "pointsToConnect");
    require(points.size() >= 2, "connection needs two points");
    for (const auto& p : points) {
        fields(p, {"x", "y", "layer", "pointId"});
        Pad pad;
        pad.net = index;
        pad.ref = "SRJ" + std::to_string(index) + "." + std::to_string(n.pads.size());
        pad.pin = std::to_string(n.pads.size());
        if (p.obj_val.contains("pointId")) {
            pad.pin = name(get(p, "pointId"));
            require(!pins.contains(pad.pin) && local_pins.insert(pad.pin).second, "duplicate pointId " + pad.pin);
        }
        pad.pos = point(p, b);
        const int z = layer(get(p, "layer"), b);
        require(seen.emplace(pad.pos.x, pad.pos.y, z).second, "duplicate terminal");
        pad.copper.push_back({z, Shape::circle(pad.pos, 0)});
        n.pads.push_back(static_cast<int>(b.pads.size()));
        b.pads.push_back(std::move(pad));
    }
    pins.merge(local_pins);
    names.emplace(n.name, index);
    if (!id.empty()) names.emplace(id, index);
    problem.connection_ids.push_back(id);
    b.nets.push_back(std::move(n));
}

void obstacle(const Json& o, Board& b, const Names& names, std::set<std::string>& ids) {
    fields(o, {"type", "id", "layers", "center", "width", "height", "connectedTo", "metadata"});
    require(name(get(o, "type")) == "rect", "only rect obstacles supported");
    Keepout k;
    if (o.obj_val.contains("id")) {
        k.name = name(get(o, "id"));
        require(ids.insert(k.name).second, "duplicate obstacle id");
    }
    const auto& linked = array(o, "connectedTo");
    require(linked.size() <= 1, "ambiguous obstacle ownership");
    if (!linked.empty()) k.allowed_net = owner(linked.front(), names);
    const auto& center = get(o, "center");
    fields(center, {"x", "y"});
    auto p = point(center, b);
    double w = um(o, "width") / 2, h = um(o, "height") / 2;
    k.shape = Shape::rect(p.x - w, p.y - h, p.x + w, p.y + h);
    std::set<int> seen;
    for (const auto& l : array(o, "layers")) {
        k.layer = layer(l, b);
        require(seen.insert(k.layer).second, "duplicate obstacle layer");
        b.keepouts.push_back(k);
    }
    require(!seen.empty(), "empty obstacle layers");
}

void trace(const Json& t, Board& b, const Names& names, std::set<std::string>& ids) {
    fields(t, {"type", "pcb_trace_id", "connection_name", "connection_id", "route", "metadata"});
    require(name(get(t, "type")) == "pcb_trace", "unsupported trace type");
    if (t.obj_val.contains("pcb_trace_id"))
        require(ids.insert(name(get(t, "pcb_trace_id"))).second, "duplicate trace id");
    int net = owner(get(t, "connection_name"), names);
    if (t.obj_val.contains("connection_id"))
        require(owner(get(t, "connection_id"), names) == net, "trace id mismatch");
    const auto& route = array(t, "route");
    require(!route.empty(), "empty route");
    FixedWire wire;
    wire.net = net;
    wire.locked = true;
    auto flush = [&] {
        if (wire.pts.empty()) return;
        require(wire.pts.size() >= 2, "isolated wire point");
        b.fixed_wires.push_back(wire);
        wire.pts.clear();
    };
    std::optional<Vec2> via;
    for (const auto& step : route) {
        auto pos = point(step, b);
        auto kind = name(get(step, "route_type"));
        if (kind == "wire") {
            fields(step, {"route_type", "x", "y", "layer", "width"});
            auto z = layer(get(step, "layer"), b);
            auto width = um(step, "width");
            require(width >= b.nets[net].min_width, "trace too narrow");
            if (via) require(norm(*via - pos) < 1e-6, "disconnected via");
            via.reset();
            require(wire.pts.empty() || (wire.layer == z && wire.width == width &&
                    norm(wire.pts.back() - pos) > 0), "unsupported wire transition");
            wire.layer = z;
            wire.width = width;
            wire.pts.push_back(pos);
        } else {
            fields(step, {"route_type", "x", "y", "from_layer", "to_layer", "via_diameter", "hole_diameter"});
            require(kind == "via" && !via && b.layers.size() > 1, "unsupported route geometry");
            if (!wire.pts.empty()) require(norm(wire.pts.back() - pos) < 1e-6, "via misses wire");
            flush();
            int a = layer(get(step, "from_layer"), b), z = layer(get(step, "to_layer"), b);
            require(std::min(a, z) == 0 && std::max(a, z) == static_cast<int>(b.layers.size()) - 1,
                    "only through vias supported");
            const auto& pad = b.vias.front();
            require(rule(step, "via_diameter", pad.diameter) == pad.diameter &&
                    rule(step, "hole_diameter", pad.drill) == pad.drill, "unsupported via size");
            FixedVia v;
            v.net = net;
            v.padstack = 0;
            v.pos = pos;
            v.locked = true;
            b.fixed_vias.push_back(v);
            via = pos;
        }
    }
    flush();
}
}  // namespace

SrjProblem parse_srj(std::string_view json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw SrjError(error);
    require(root.obj_val.contains("defaultObstacleMargin") || root.obj_val.contains("clearance"),
            "missing defaultObstacleMargin or clearance");
    fields(root, {"problemId", "outline", "bounds", "layerCount", "minTraceWidth", "nominalTraceWidth", "minViaDiameter",
                  "minViaPadDiameter", "minViaHoleDiameter", "defaultObstacleMargin", "clearance",
                  "minTraceToPadEdgeClearance", "minBoardEdgeClearance", "obstacles", "connections",
                  "traces", "metadata", "name", "id"});
    SrjProblem problem;
    Board& b = problem.board;
    if (root.obj_val.contains("id")) problem.problem_id = name(get(root, "id"));
    if (root.obj_val.contains("problemId")) {
        const auto& id = name(get(root, "problemId"));
        require(problem.problem_id.empty() || problem.problem_id == id, "conflicting problem id");
        problem.problem_id = id;
    }
    b.name = root.obj_val.contains("name") ? name(get(root, "name")) : "SRJ";
    const auto& count = get(root, "layerCount");
    require(count.is_int && count.int_val >= 1 && count.int_val <= 32, "invalid layerCount");
    for (int i = 0; i < count.int_val; ++i)
        b.layers.push_back({i == 0 ? "top" : i + 1 == count.int_val ? "bottom" : "inner" + std::to_string(i)});
    const auto& bounds = get(root, "bounds");
    fields(bounds, {"minX", "minY", "maxX", "maxY"});
    const double x = um(bounds, "minX", false), y = um(bounds, "minY", false);
    const double X = um(bounds, "maxX", false), Y = um(bounds, "maxY", false);
    require(x < X && y < Y, "inverted bounds");
    b.boundaries = {{{x, y}, {X, y}, {X, Y}, {x, Y}}};
    if (root.obj_val.contains("outline")) {
        const auto& outline = array(root, "outline");
        require(outline.size() == 4 || outline.size() == 5, "expected rectangular outline");
        int first = -1, step = 0;
        for (std::size_t i = 0; i < outline.size(); ++i) {
            fields(outline[i], {"x", "y"});
            const auto pos = point(outline[i], b);
            const auto& corners = b.boundaries.front();
            const auto it = std::find_if(corners.begin(), corners.end(), [&](Vec2 c) {
                return c.x == pos.x && c.y == pos.y;
            });
            require(it != corners.end(), "outline differs from bounds");
            const int corner = static_cast<int>(it - corners.begin());
            if (!i) first = corner;
            if (i == 1) step = (corner - first + 4) % 4;
            require((!i || step % 2) && corner == (first + step * static_cast<int>(i)) % 4,
                    "outline must follow bounds");
        }
    }
    const double minimum = um(root, "minTraceWidth");
    b.default_width = rule(root, "nominalTraceWidth", minimum);
    require(b.default_width >= minimum, "default width below minimum");
    b.default_clearance = aliased(root, "defaultObstacleMargin", "clearance");
    require(rule(root, "minTraceToPadEdgeClearance", b.default_clearance) == b.default_clearance,
            "nonuniform pad clearance");
    problem.options.clearance_margin_um = 0;  // Apply the declared dimensions without an extra manufacturing margin.
    problem.options.edge_clearance_um = rule(root, "minBoardEdgeClearance", b.default_clearance);
    problem.options.hole_clearance_um = problem.options.hole_to_hole_um = b.default_clearance;
    ViaPadstack via;
    via.name = "SRJ-through";
    via.diameter = aliased(root, "minViaDiameter", "minViaPadDiameter");
    via.drill = um(root, "minViaHoleDiameter");
    require(via.drill < via.diameter, "via hole must be smaller than pad");
    if (b.layers.size() > 1) b.vias.push_back(via);

    // Count once per excluded object. Never return a partially populated board.
    std::size_t excluded = 0;
    auto each = [&](const char* key, auto parse) {
        const auto it = root.obj_val.find(key);
        if (it == root.obj_val.end() || it->second.kind != Kind::Array ||
            (std::string_view(key) == "connections" && it->second.arr_val.empty())) {
            if (excluded++) error += "; ";
            error += std::string("missing or invalid ") + key;
            return;
        }
        std::size_t index = 0;
        for (const auto& item : it->second.arr_val) {
            try {
                parse(item);
            } catch (const SrjError& e) {
                if (excluded++) error += "; ";
                error += std::string(key) + "[" + std::to_string(index) + "] " + e.reason;
            }
            ++index;
        }
    };
    Names names;
    std::set<std::string> pins, obstacles;
    each("connections", [&](const Json& c) { connection(c, problem, names, pins, minimum); });
    // Only complete connections enter the ownership table.
    each("obstacles", [&](const Json& o) { obstacle(o, b, names, obstacles); });
    if (root.obj_val.contains("traces")) {
        each("traces", [&](const Json& t) { trace(t, b, names, problem.trace_ids); });
        problem.traces_begin = get(root, "traces").byte_start + 1;
        problem.has_traces = !get(root, "traces").arr_val.empty();
    }
    if (excluded) throw SrjError(error, excluded);
    problem.source = json;
    return problem;
}

namespace {
std::string quoted_id(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + '"';
}

std::string mm(double value) {
    require(valid_length_um(std::abs(value)), "invalid output dimension");
    char buf[64];
    auto end = std::to_chars(buf, buf + sizeof buf, value / 1000).ptr;
    return {buf, end};
}

std::string xy(Vec2 p) {
    return "\"x\":" + mm(p.x) + ",\"y\":" + mm(p.y);
}
}  // namespace

bool srj_clear(const SrjProblem& problem, const RouteResult& result) {
    const auto& b = problem.board;
    if (b.fixed_wires.empty() && b.fixed_vias.empty())
        return verify_routes(b, result, problem.options).empty();
    // The verifier compares routed items to static items. Present every trace
    // as routed so two conflicting imported items cannot escape the check.
    RouteResult all;
    all.nets = result.nets;
    all.fixed_wire_removed.assign(b.fixed_wires.size(), 1);
    all.fixed_via_removed.assign(b.fixed_vias.size(), 1);
    for (const auto& w : b.fixed_wires) all.nets.at(w.net).wires.push_back({w.layer, w.width, w.pts});
    for (const auto& v : b.fixed_vias) all.nets.at(v.net).vias.push_back({v.padstack, v.pos});
    return verify_routes(b, all, problem.options).empty();
}

bool srj_connected(const Board& b, const RouteResult& result) {
    if (result.nets.size() != b.nets.size()) return false;
    for (int i = 0; i < static_cast<int>(b.nets.size()); ++i) {
        const auto& net = result.nets[i];
        for (const auto& v : net.vias)
            if (v.padstack != 0 || b.vias.empty()) return false;
        if (!copper_connected(b, result, i, true)) return false;
        for (int pin : b.nets[i].pads) {
            const auto& pad = b.pads[pin];
            auto wire = [&](const auto& w) {
                if (!pad.on_layer(w.layer)) return false;
                for (std::size_t j = 1; j < w.pts.size(); ++j)
                    if (dist_point_segment(pad.pos, w.pts[j - 1], w.pts[j]) <= 1) return true;
                return false;
            };
            auto via = [&](const auto& v) { return norm(v.pos - pad.pos) <= 1; };
            if (std::none_of(net.wires.begin(), net.wires.end(), wire) &&
                std::none_of(net.vias.begin(), net.vias.end(), via) &&
                std::none_of(b.fixed_wires.begin(), b.fixed_wires.end(), [&](const auto& w) { return w.net == i && wire(w); }) &&
                std::none_of(b.fixed_vias.begin(), b.fixed_vias.end(), [&](const auto& v) { return v.net == i && via(v); }))
                return false;
        }
    }
    return true;
}

std::string export_srj_traces(const SrjProblem& problem, const RouteResult& result) {
    const auto& b = problem.board;
    require(result.nets.size() == b.nets.size() && problem.connection_ids.size() == b.nets.size(),
            "net count mismatch");
    auto removed = [](const auto& flags) { return std::any_of(flags.begin(), flags.end(), [](auto x) { return x; }); };
    require(!removed(result.fixed_via_removed) && !removed(result.fixed_wire_removed) &&
            result.fixed_wire_kept_parts.empty(), "cannot modify imported traces");
    std::string traces;
    std::size_t serial = 0;
    for (std::size_t i = 0; i < b.nets.size(); ++i) {
        const auto& net = result.nets[i];
        require(net.arcs.empty(), "arcs unsupported");
        auto begin = [&] {
            if (!traces.empty()) traces += ',';
            std::string trace_id;
            do {
                trace_id = "hr-trace-" + std::to_string(++serial);
            } while (problem.trace_ids.contains(trace_id));
            traces += "{\"type\":\"pcb_trace\",\"pcb_trace_id\":" + quoted_id(trace_id) +
                      ",\"connection_name\":" + quoted_id(b.nets[i].name);
            const auto& id = problem.connection_ids[i];
            if (!id.empty()) traces += ",\"connection_id\":" + quoted_id(id);
            traces += ",\"route\":[";
        };
        for (const auto& w : net.wires) {
            require(w.layer >= 0 && static_cast<std::size_t>(w.layer) < b.layers.size() &&
                    w.width >= b.nets[i].min_width && w.pts.size() >= 2, "invalid routed wire");
            begin();
            for (std::size_t j = 0; j < w.pts.size(); ++j) {
                const auto p = in_bounds(w.pts[j], b);
                require(!j || norm(w.pts[j - 1] - p) > 0, "zero length output segment");
                if (traces.back() != '[') traces += ',';
                traces += "{\"route_type\":\"wire\"," + xy(p) + ",\"layer\":" +
                          quoted_id(b.layers[w.layer].name) + ",\"width\":" + mm(w.width) + "}";
            }
            traces += "]}";
        }
        for (const auto& v : net.vias) {
            require(v.padstack == 0 && !b.vias.empty(), "invalid routed via");
            begin();
            traces += "{\"route_type\":\"via\"," + xy(in_bounds(v.pos, b)) +
                      ",\"from_layer\":\"top\",\"to_layer\":\"bottom\",\"via_diameter\":" +
                      mm(b.vias[0].diameter) + ",\"hole_diameter\":" + mm(b.vias[0].drill) + "}]}";
        }
    }
    require(srj_connected(b, result), "unconnected terminal or endpoint outside 1 um tolerance");
    auto output = problem.source;
    if (problem.traces_begin == std::string::npos)
        output.insert(output.rfind('}'), ",\"traces\":[" + traces + "]");
    else
        output.insert(problem.traces_begin, traces + (!traces.empty() && problem.has_traces ? "," : ""));
    return output;
}
}  // namespace kr

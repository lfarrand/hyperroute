// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/harness_nailboard.hpp"

#include <algorithm>
#include <tuple>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using P = NailboardPoint;
using Nodes = std::map<std::string, NailboardNode>;
using Bundles = std::map<std::string, NailboardBundle>;
constexpr double pi = std::numbers::pi;
constexpr double border = 10;

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument("nailboard: " + reason);
}

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool allowance(double x) { return std::isfinite(x) && x >= 0; }

// All three outputs share the printable ASCII repertoire of the plotter.
void label(const std::string& s, bool optional = false) {
    check((optional || !s.empty()) && std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return c >= 32 && c <= 126;
    }), "missing or non-printable label");
}

std::string number(double v, int precision = 8) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(precision) << v;
    auto s = out.str();
    if (precision != 2) {
        s.erase(s.find_last_not_of('0') + 1);
        if (s.back() == '.') s.pop_back();
        if (s == "-0") s = "0";
    }
    return s;
}

P operator+(P a, P b) { return {a.x + b.x, a.y + b.y}; }
P operator-(P a, P b) { return {a.x - b.x, a.y - b.y}; }
P operator*(P a, double k) { return {a.x * k, a.y * k}; }
P normal(P a) { return {-a.y, a.x}; }
double dot(P a, P b) { return a.x * b.x + a.y * b.y; }
double norm(P a) { return std::hypot(a.x, a.y); }
P direction(double degrees) {
    const auto radians = degrees * (pi / 180);
    return {std::cos(radians), std::sin(radians)};
}

std::string kind_name(NailboardKind kind) {
    switch (kind) {
        case NailboardKind::connector: return "connector";
        case NailboardKind::breakout: return "breakout";
        case NailboardKind::splice: return "splice";
        case NailboardKind::grommet: return "grommet";
        case NailboardKind::clamp: return "clamp";
    }
    throw std::invalid_argument("nailboard: invalid node kind");
}

struct Model {
    Nodes nodes;
    Bundles edges;
    std::map<std::string, std::string> cuts;
    std::map<std::string, double> lengths, diameters;
    std::map<std::string, std::vector<std::string>> adjacent;

    explicit Model(const NailboardJob& job, NailboardDrawing& drawing) {
        check(job.units == "mm" && job.scale == 1, "expected 1:1 millimetres");
        check(positive(job.width_mm) && positive(job.height_mm) && job.width_mm >= 120,
              "sheet must fit the scale bar");
        label(job.title);
        for (const auto& n : job.nodes) {
            label(n.id);
            check(nodes.emplace(n.id, n).second && positive(n.holder_radius_mm) &&
                  std::isfinite(n.orientation_deg), "invalid or duplicate station " + n.id);
        }
        check(!job.bundles.empty(), "empty harness");
        for (const auto& e : job.bundles) {
            label(e.id);
            label(e.covering, e.wall_mm == 0);
            check(edges.emplace(e.id, e).second && nodes.contains(e.from) && nodes.contains(e.to)
                  && e.from != e.to, "invalid bundle " + e.id);
        }

        std::map<std::string, NailboardWire> wires;
        for (const auto& w : job.wires) {
            label(w.id);
            label(w.color);
            label(w.insulation);
            check(wires.emplace(w.id, w).second && positive(w.od_mm) && w.awg >= 0 &&
                  allowance(w.service_loop_mm), "invalid wire " + w.id);
        }
        std::map<std::string, std::vector<std::string>> routes;
        std::map<std::string, NailboardPoint3> stations;
        const auto station = [&](const std::string& name, NailboardPoint3 p) {
            const auto q = stations.emplace(name, p).first->second;
            check(p.x == q.x && p.y == q.y && p.z == q.z, "inconsistent 3D station " + name);
        };
        for (auto& [id, e] : edges) {
            check(e.path_mm.size() >= 2 && positive(e.min_radius_mm) && allowance(e.wall_mm)
                  && !e.wire_ids.empty(), "missing path, radius or wires on " + id);
            station(e.from, e.path_mm.front());
            station(e.to, e.path_mm.back());
            double length = 0;
            for (std::size_t i = 1; i < e.path_mm.size(); ++i) {
                const auto a = e.path_mm[i - 1], b = e.path_mm[i];
                const double leg = std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
                check(positive(leg), "invalid leg on " + id);
                length += leg;
            }
            check(positive(length) && (!e.length_mm || (positive(*e.length_mm) &&
                  std::abs(length - *e.length_mm) <= 1e-8)), "inconsistent length on " + id);
            lengths[id] = length;
            std::sort(e.wire_ids.begin(), e.wire_ids.end());
            double packed = 0;
            for (const auto& wire : e.wire_ids) {
                auto& route = routes[wire];
                check(wires.contains(wire) && (route.empty() || route.back() != id),
                      "unknown or duplicate wire on " + id);
                route.push_back(id);
                packed = std::hypot(packed, wires.at(wire).od_mm);
            }
            diameters[id] = 1.15 * packed + 2 * e.wall_mm;
            check(positive(diameters[id]), "invalid diameter on " + id);
        }
        for (const auto& [id, wire] : wires) add_cut(wire, routes[id], drawing);
        std::sort(drawing.cavities.begin(), drawing.cavities.end(), [](const auto& a, const auto& b) {
            return std::tie(a.connector, a.pin, a.wire_id) < std::tie(b.connector, b.pin, b.wire_id);
        });

        // Open only the drawing. The physical wire routes above use the original endpoints.
        for (auto& [id, e] : edges) {
            if (e.cut_at_to) {
                cuts[id] = e.to;
                auto copy = nodes.at(e.to);
                copy.id += "/cut/" + id;
                check(nodes.emplace(copy.id, copy).second, "duplicate cut station");
                e.to = copy.id;
            }
            adjacent[e.from].push_back(id);
            adjacent[e.to].push_back(id);
        }
        check(edges.size() + 1 == nodes.size(), "expected tree: mark one cut per loop");
    }

    void add_cut(const NailboardWire& w, const std::vector<std::string>& route,
                 NailboardDrawing& drawing) const {
        NailboardCut cut{w};
        std::map<std::string, std::vector<std::string>> links;
        for (const auto& id : route) {
            const auto& e = edges.at(id);
            links[e.from].push_back(e.to);
            links[e.to].push_back(e.from);
            cut.routed_bundle_length_mm += lengths.at(id);
        }
        check(w.from.node != w.to.node, "identical wire endpoints");
        for (const auto* end : {&w.from, &w.to}) {
            check(nodes.contains(end->node) && links[end->node].size() == 1 &&
                  allowance(end->strip_mm) && allowance(end->crimp_mm), "invalid end on " + w.id);
            const auto kind = nodes.at(end->node).kind;
            check(kind == NailboardKind::connector || kind == NailboardKind::splice,
                  "end must be a connector or splice");
            label(end->pin, kind == NailboardKind::splice);
            label(end->terminal, kind == NailboardKind::splice);
            if (kind == NailboardKind::connector)
                drawing.cavities.push_back({end->node, end->pin, w.id, end->terminal});
            cut.connector_strip_allowance_mm += end->strip_mm;
            cut.crimp_allowance_mm += end->crimp_mm;
        }
        std::set<std::string> visited;
        std::string current = w.from.node, previous;
        while (visited.insert(current).second && current != w.to.node) {
            const auto& next = links.at(current);
            check(next.size() == (previous.empty() ? 1u : 2u), "wire branches on " + w.id);
            auto target = next.front() == previous ? next.back() : next.front();
            previous = current;
            current = target;
        }
        check(current == w.to.node && visited.size() == route.size() + 1,
              "disconnected or cyclic wire " + w.id);
        check(w.splice_id.empty() || (visited.contains(w.splice_id) &&
              nodes.at(w.splice_id).kind == NailboardKind::splice), "invalid splice on " + w.id);
        cut.total_cut_length_mm = cut.routed_bundle_length_mm + cut.connector_strip_allowance_mm +
                                  cut.crimp_allowance_mm + w.service_loop_mm;
        check(positive(cut.total_cut_length_mm), "cut length overflow");
        drawing.cuts.push_back(cut);
    }
};

// Each chord encloses the corresponding arc in a capsule inflated by its sagitta.
// Only the two straight legs incident on the same station may meet there.
struct Stroke {
    P a, b;
    double radius;
    std::string start, end;
};

double distance(P p, const Stroke& s) {
    const P d = s.b - s.a;
    if (dot(d, d) == 0) return norm(p - s.a);
    const double t = std::clamp(dot(p - s.a, d) / dot(d, d), 0., 1.);
    return norm(p - (s.a + d * t));
}

bool separates(const Stroke& a, const Stroke& b) {
    for (const auto* id : {&a.start, &a.end}) {
        if (!id->empty() && (*id == b.start || *id == b.end)) {
            const auto u = *id == a.start ? a.b - a.a : a.a - a.b;
            const auto v = *id == b.start ? b.b - b.a : b.a - b.b;
            return dot(u, v) <= 0.71 * norm(u) * norm(v);  // At least 45 degrees on the fan.
        }
    }
    const auto straddles = [](const Stroke& s, const Stroke& t) {
        const auto n = normal(s.b - s.a);
        return dot(n, t.a - s.a) * dot(n, t.b - s.a) < 0;
    };
    if (straddles(a, b) && straddles(b, a)) return false;
    return std::min({distance(a.a, b), distance(a.b, b), distance(b.a, a), distance(b.b, a)})
           > a.radius + b.radius;
}

std::vector<Stroke> envelope(const NailboardRun& run) {
    const auto& p = run.points;
    const double r = run.od_mm / 2;
    if (!run.fold_radius_mm) return {{p[0], p[1], r, run.from, run.to}};
    std::vector<Stroke> result{{p[0], p[1], r, run.from, {}}};
    const P center = (p[1] + p[2]) * 0.5, u = p[1] - center;
    const P v = normal(u) * (run.clockwise ? 1 : -1);
    constexpr int chords = 32;
    const double extra = run.fold_radius_mm * (1 - std::cos(pi / (2 * chords)));
    P last = p[1];
    for (int i = 1; i <= chords; ++i) {
        const double angle = i * pi / chords;
        P next = center + u * std::cos(angle) + v * std::sin(angle);
        result.push_back({last, next, r + extra, {}, {}});
        last = next;
    }
    result.push_back({p[2], p[3], r, {}, run.to});
    return result;
}

struct Bounds {
    P lo{}, hi{};
    void include(P p, double r) {
        lo.x = std::min(lo.x, p.x - r);
        lo.y = std::min(lo.y, p.y - r);
        hi.x = std::max(hi.x, p.x + r);
        hi.y = std::max(hi.y, p.y + r);
    }
};

struct Step {
    std::string id;
    std::size_t parent;
    NailboardNode child;
};

NailboardPeg peg(const NailboardNode& node, P point) {
    return {node.id, kind_name(node.kind), point, node.orientation_deg, node.holder_radius_mm};
}

class Layout {
    const Model& model;
    NailboardDrawing& drawing;
    std::vector<Step> steps;
    std::vector<Stroke> strokes;
    P available;
    bool folds;
    unsigned attempts = 0;

    bool fits(const std::vector<Stroke>& added, const NailboardPeg& child, Bounds& box) const {
        box.include(child.at, child.holder_radius_mm);
        for (const auto& p : drawing.pegs)
            if (norm(p.at - child.at) <= p.holder_radius_mm + child.holder_radius_mm) return false;
        for (const auto& s : strokes)
            if (distance(child.at, s) <= child.holder_radius_mm + s.radius) return false;
        for (const auto& s : added) {
            box.include(s.a, s.radius);
            box.include(s.b, s.radius);
            if (box.hi.x - box.lo.x > available.x || box.hi.y - box.lo.y > available.y) return false;
            for (const auto& other : strokes)
                if (!separates(s, other)) return false;
            for (const auto& p : drawing.pegs)
                if (s.start != p.id && distance(p.at, s) <= p.holder_radius_mm + s.radius) return false;
            if (s.end != child.id && distance(child.at, s) <= child.holder_radius_mm + s.radius)
                return false;
        }
        return true;
    }

    bool place(std::size_t index, Bounds box) {
        if (index == steps.size()) {
            const P shift = (available - (box.hi - box.lo)) * 0.5 - box.lo + P{border, border};
            for (auto& p : drawing.pegs) p.at = p.at + shift;
            for (auto& run : drawing.runs)
                for (auto& p : run.points) p = p + shift;
            return true;
        }
        const auto& step = steps[index];
        const auto parent = drawing.pegs[step.parent];
        const auto& edge = model.edges.at(step.id);
        const double length = model.lengths.at(step.id), od = model.diameters.at(step.id);
        const double radius = std::max({edge.min_radius_mm, od, parent.holder_radius_mm +
                                        step.child.holder_radius_mm});
        // Straight candidates first. A symmetric return uses L = 2 * leg + pi * R.
        for (int turn : {0, 1, -1}) {
            if (turn && (!folds || length <= pi * radius)) break;
            for (int angle : {0, 90, -90, 180, 45, -45, 135, -135}) {
                check(++attempts <= 100000, "layout search limit reached");
                const P u = direction(angle), a = parent.at;
                NailboardRun run{step.id, parent.id, step.child.id, length, od, {a}};
                if (turn) {
                    const auto b = a + u * ((length - pi * radius) / 2);
                    const auto offset = normal(u) * (turn * 2 * radius);
                    run.points.insert(run.points.end(), {b, b + offset, a + offset});
                    run.fold_radius_mm = radius;
                    run.clockwise = turn > 0;
                } else {
                    run.points.push_back(a + u * length);
                }
                const auto child = peg(step.child, run.points.back());
                const auto added = envelope(run);
                Bounds next = box;
                if (!fits(added, child, next)) continue;
                const auto count = strokes.size();
                strokes.insert(strokes.end(), added.begin(), added.end());
                drawing.pegs.push_back(child);
                drawing.runs.push_back(run);
                if (place(index + 1, next)) return true;
                drawing.runs.pop_back();
                drawing.pegs.pop_back();
                strokes.resize(count);
            }
        }
        return false;
    }

public:
    Layout(const Model& m, const NailboardJob& job, NailboardDrawing& out, double footer)
        : model(m), drawing(out), available{job.width_mm - 2 * border,
                                           job.height_mm - 2 * border - footer}, folds(job.allow_folds) {}

    void flatten() {
        const auto leaf = std::find_if(model.adjacent.begin(), model.adjacent.end(),
                                       [](const auto& entry) { return entry.second.size() == 1; });
        check(leaf != model.adjacent.end(), "no root station");
        std::vector<std::string> queue{leaf->first};
        std::set<std::string> seen{leaf->first};
        for (std::size_t i = 0; i < queue.size(); ++i) {
            for (const auto& id : model.adjacent.at(queue[i])) {
                const auto& e = model.edges.at(id);
                const auto& child = queue[i] == e.from ? e.to : e.from;
                if (!seen.insert(child).second) continue;
                steps.push_back({id, i, model.nodes.at(child)});
                queue.push_back(child);
            }
        }
        check(queue.size() == model.nodes.size(), "disconnected harness or unmarked cycle");
        const auto& root = model.nodes.at(leaf->first);
        drawing.pegs.push_back(peg(root, {}));
        Bounds box;
        box.include({}, root.holder_radius_mm);
        check(place(0, box), "no collision-free full-scale sheet layout");
        for (const auto& run : drawing.runs) {
            const auto& p = run.points;
            double actual = norm(p[1] - p[0]);
            if (run.fold_radius_mm) {
                actual += pi * norm(p[2] - p[1]) / 2 + norm(p[3] - p[2]);
                drawing.pegs.push_back({run.id + "/in", "bend", p[1]});
                drawing.pegs.push_back({run.id + "/out", "bend", p[2]});
                const P mid = (p[1] + p[2]) * 0.5;
                const P apex = mid + normal(p[1] - mid) * (run.clockwise ? 1 : -1);
                drawing.pegs.push_back({run.id + "/apex", "bend", apex});
            }
            check(std::abs(actual - run.length_mm) <= std::min(0.01, 0.0005 * run.length_mm),
                  "centreline precision lost on " + run.id);
        }
    }
};

std::string xml(const std::string& value) {
    std::string result;
    for (char c : value) {
        if (c == '&') result += "&amp;";
        else if (c == '<') result += "&lt;";
        else if (c == '>') result += "&gt;";
        else result += c;
    }
    return result;
}

std::string xy(P p) { return number(p.x) + " " + number(p.y); }

std::string svg_start(double width, double height, P origin = {}) {
    return "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + number(width) +
           "mm\" height=\"" + number(height) + "mm\" viewBox=\"" + xy(origin) + " " +
           number(width) + " " + number(height) + "\">\n";
}

std::string endpoint(const NailboardEnd& end) { return end.node + ":" + end.pin; }

// Typeset fixed-pitch rows at 2.5 mm. Fold long rows onto continuation lines.
std::vector<std::string> tables(const NailboardJob& job, const NailboardDrawing& drawing) {
    std::vector<std::string> rows;
    auto row = [&](std::string s) {
        const auto capacity = static_cast<std::size_t>(std::min(10000., (job.width_mm - 24) / 1.65));
        while (s.size() > capacity) {
            rows.push_back(s.substr(0, capacity));
            s = "  " + s.substr(capacity);
        }
        rows.push_back(s);
    };
    row(job.title + "  |  1:1  |  mm  |  PRINT AT 100% - VERIFY SCALE BEFORE USE");
    row("WIRE CUT LIST  |  ID / FROM / TO / AWG / COLOR / INSULATION / ROUTE + STRIP + CRIMP + LOOP = CUT (mm) / TERMINALS / SPLICE");
    for (const auto& cut : drawing.cuts) {
        const auto& w = cut.wire;
        row(w.id + " / " + endpoint(w.from) + " / " + endpoint(w.to) + " / " +
            std::to_string(w.awg) + " / " + w.color + " / " + w.insulation + " / " +
            number(cut.routed_bundle_length_mm, 2) + " + " + number(cut.connector_strip_allowance_mm, 2) +
            " + " + number(cut.crimp_allowance_mm, 2) + " + " + number(w.service_loop_mm, 2) +
            " = " + number(cut.total_cut_length_mm, 2) + " / " + w.from.terminal + " / " +
            w.to.terminal + " / " + w.splice_id);
    }
    row("CONNECTOR PINOUT  |  CONNECTOR / CAVITY / WIRE / TERMINAL");
    for (const auto& c : drawing.cavities)
        row(c.connector + " / " + c.pin + " / " + c.wire_id + " / " + c.terminal);
    return rows;
}

// The sheet has a top-left origin. DXF uses the same sheet with Y pointing up.
class Plot {
    const NailboardJob& job;
    std::string body;
    std::string cad = "0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\nAC1015\n9\n$INSUNITS\n70\n4\n"
                      "9\n$MEASUREMENT\n70\n1\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n";

    std::string coord(P p, int index = 0) const {
        return std::to_string(10 + index) + "\n" + number(p.x) + "\n" +
               std::to_string(20 + index) + "\n" + number(job.height_mm - p.y) + "\n";
    }

    void line(P a, P b, const std::string& layer, double width = 0.25) {
        body += "<path d=\"M " + xy(a) + " L " + xy(b) + "\" stroke-width=\"" + number(width) + "\"/>\n";
        cad += "0\nLINE\n8\n" + layer + "\n" + coord(a) + coord(b, 1);
    }

    void text(P p, const std::string& s) {
        body += "<text x=\"" + number(p.x) + "\" y=\"" + number(p.y) +
                "\" fill=\"#142a40\" stroke=\"none\" font-size=\"2.5\" font-family=\"monospace\" "
                "xml:space=\"preserve\">" + xml(s) + "</text>\n";
        cad += "0\nTEXT\n8\nTEXT\n" + coord(p) + "40\n2.5\n1\n" + s + "\n";
    }

    void circle(P p, double radius, const std::string& layer) {
        body += "<circle cx=\"" + number(p.x) + "\" cy=\"" + number(p.y) + "\" r=\"" +
                number(radius) + "\"/>\n";
        cad += "0\nCIRCLE\n8\n" + layer + "\n" + coord(p) + "40\n" + number(radius) + "\n";
    }

    void arc(const NailboardRun& run) {
        const P a = run.points[1], b = run.points[2], c = (a + b) * 0.5;
        const std::string r = number(run.fold_radius_mm);
        body += "<path d=\"M " + xy(a) + " A " + r + " " + r + " 0 0 " +
                (run.clockwise ? "1 " : "0 ") + xy(b) + "\" stroke-width=\"" + number(run.od_mm) + "\"/>\n";
        // DXF arcs always travel counter-clockwise.
        const auto start = (run.clockwise ? b : a) - c;
        const double degrees = std::atan2(-start.y, start.x) * 180 / pi;
        cad += "0\nARC\n8\nLINES\n" + coord(c) + "40\n" + r + "\n50\n" +
               number(std::fmod(degrees + 360, 360)) + "\n51\n" +
               number(std::fmod(degrees + 540, 360)) + "\n";
    }

    // Reserve a line of fixed-pitch text, including a small margin. Move a crowded
    // callout in 5 mm steps and lead it back to the same dimension or fixture.
    std::vector<Stroke> exclusions;
    double drawing_bottom = 0;

    void callout(P anchor, P preferred, const std::string& note) {
        const double width = 1.65 * static_cast<double>(note.size());
        check(width + 10 <= job.width_mm, "callout too wide for sheet");
        for (int ring = 0; ring <= 30; ++ring) {
            for (int side : {1, -1}) {
                const auto y = preferred.y + side * ring * 5;
                if (y < 6 || y > drawing_bottom - 4) continue;
                const auto x = std::clamp(preferred.x - width / 2, 5., job.width_mm - width - 5);
                const Stroke box{{x, y}, {x + width, y}, 2.1, {}, {}};
                if (std::any_of(exclusions.begin(), exclusions.end(),
                                [&](const Stroke& s) { return !separates(box, s); })) continue;
                exclusions.push_back(box);
                if (ring || norm(preferred - anchor) > 5)
                    line(anchor, {std::clamp(anchor.x, x, x + width), y + (anchor.y < y ? -2 : 2)}, "DIM");
                text({x, y + 0.8}, note);
                return;
            }
        }
        throw std::invalid_argument("nailboard: no room for callout " + note);
    }

    void dimension(const NailboardRun& run, const Model& model) {
        const auto& edge = model.edges.at(run.id);
        const P a = run.points[0], b = run.points[1];
        const P u = (b - a) * (1 / norm(b - a));
        const P n = normal(u) * (run.clockwise ? -1 : 1);
        const P offset = n * (run.od_mm / 2 + 3);
        line(a + offset, b + offset, "DIM");
        for (const auto& tip : {a + offset, b + offset}) {
            const P d = u * (dot(tip - a, u) < norm(b - a) / 2 ? 2 : -2);
            line(tip, tip + d + n * 0.8, "DIM");
            line(tip, tip + d - n * 0.8, "DIM");
        }
        std::string note = run.id + " " + number(run.length_mm, 2) + " mm  OD " + number(run.od_mm, 2);
        if (run.fold_radius_mm) note += " TRUE LENGTH  R" + number(run.fold_radius_mm);
        if (!edge.covering.empty()) note += " " + edge.covering;
        if (edge.cut_at_to) note += " CUT " + model.cuts.at(run.id);
        const P anchor = (a + b) * 0.5 + offset;
        callout(anchor, anchor + n * 3, note);
    }

    void tiles(NailboardDrawing& drawing) const {
        const double w = job.tile_width_mm, h = job.tile_height_mm;
        if (w == 0 && h == 0) return;
        check(positive(w) && positive(h) && w >= 120 && h >= 40, "invalid tile dimensions");
        const double dx = w - 20, dy = h - 24;
        check(std::ceil(job.width_mm / dx) * std::ceil(job.height_mm / dy) <= 4096,
              "too many tiles");
        for (double y = 0; y < job.height_mm; y += dy) {
            for (double x = 0; x < job.width_mm; x += dx) {
                P origin{x, y};
                auto tile = svg_start(w, h, origin - P{10, 10});
                tile += "<defs><clipPath id=\"sheet\"><rect x=\"" + number(x - 4) + "\" y=\"" +
                        number(y - 4) + "\" width=\"" + number(dx + 8) + "\" height=\"" +
                        number(dy + 8) + "\"/></clipPath></defs>\n<g clip-path=\"url(#sheet)\">\n" +
                        body + "</g>\n<g fill=\"none\" stroke=\"black\" stroke-width=\"0.2\">\n";
                for (auto corner : {origin, origin + P{dx, 0}, origin + P{0, dy}, origin + P{dx, dy}})
                    tile += "<path d=\"M " + xy(corner - P{3, 0}) + " h 6 M " +
                            xy(corner - P{0, 3}) + " v 6\"/>\n";
                tile += "<path d=\"M " + xy(origin + P{0, dy + 6}) + " h 100\"/></g>\n"
                        "<text font-size=\"2.5\" x=\"" + number(x) + "\" y=\"" + number(y + dy + 10) +
                        "\">100.00 mm | 1:1 | X Y " + xy(origin) + " mm</text>\n</svg>\n";
                drawing.tiles.push_back({origin, std::move(tile)});
            }
        }
    }

public:
    explicit Plot(const NailboardJob& input) : job(input) {}

    void render(const Model& model, NailboardDrawing& drawing, const std::vector<std::string>& rows,
                double footer) {
        body = "<g fill=\"none\" stroke=\"#9db9cf\" stroke-linecap=\"round\">\n";
        for (const auto& run : drawing.runs) {
            const auto& p = run.points;
            line(p[0], p[1], "LINES", run.od_mm);
            if (run.fold_radius_mm) {
                arc(run);
                line(p[2], p[3], "LINES", run.od_mm);
            }
        }
        body += "</g>\n<g fill=\"none\" stroke=\"#142a40\" stroke-width=\"0.25\">\n";
        drawing_bottom = job.height_mm - footer - 5;
        for (const auto& run : drawing.runs) {
            const auto band = envelope(run);
            exclusions.insert(exclusions.end(), band.begin(), band.end());
        }
        for (const auto& p : drawing.pegs)
            exclusions.push_back({p.at, p.at, std::max(0.7, p.holder_radius_mm), {}, {}});
        for (const auto& run : drawing.runs) dimension(run, model);
        for (const auto& p : drawing.pegs) {
            circle(p.at, 0.7, "CIRCLES");
            if (p.holder_radius_mm > 0) {
                circle(p.at, p.holder_radius_mm, "HOLDERS");
                if (p.kind == "connector")
                    line(p.at, p.at + direction(p.orientation_deg) * p.holder_radius_mm, "HOLDERS");
                callout(p.at, p.at - P{0, p.holder_radius_mm + 3}, p.id);
            }
        }
        double y = job.height_mm - footer - 5;
        const double right = job.width_mm - border;
        line({border, y}, {right, y}, "TITLE");
        line({border, y}, {border, job.height_mm - 5}, "TITLE");
        line({right, y}, {right, job.height_mm - 5}, "TITLE");
        for (const auto& row : rows) {
            y += 4;
            text({border + 2, y}, row);
        }
        line({border, y + 2}, {right, y + 2}, "TITLE");
        line({border, job.height_mm - 5}, {right, job.height_mm - 5}, "TITLE");
        y += 8;
        line({border, y}, {border + 100, y}, "SCALE");
        for (double x : {border, border + 100}) line({x, y - 2}, {x, y + 2}, "SCALE");
        text({border + 40, y - 1}, "100.00 mm");
        body += "</g>\n";
        drawing.svg = svg_start(job.width_mm, job.height_mm) + body + "</svg>\n";
        drawing.dxf = cad + "0\nENDSEC\n0\nEOF\n";
        tiles(drawing);
    }
};

std::string quote(const std::string& value) {
    std::string s = "\"";
    for (char c : value) {
        if (c == '"' || c == '\\') s += '\\';
        s += c;
    }
    return s + '"';
}

std::string point(P p) {
    return "{\"x_mm\":" + number(p.x) + ",\"y_mm\":" + number(p.y) + "}";
}

template<class T, class Format>
std::string array(const std::vector<T>& items, Format format) {
    std::string s = "[";
    for (const auto& item : items) {
        if (s.size() > 1) s += ',';
        s += format(item);
    }
    return s + ']';
}

std::string manifest(const NailboardJob& job, const Model& model, const NailboardDrawing& drawing) {
    std::string result = "{\"title\":" + quote(job.title) + ",\"units\":\"mm\",\"scale\":1,"
        "\"origin\":\"top-left\",\"width_mm\":" + number(job.width_mm) +
        ",\"height_mm\":" + number(job.height_mm);
    result += ",\"bundles\":" + array(drawing.runs, [&](const NailboardRun& run) {
        const auto& edge = model.edges.at(run.id);
        return "{\"id\":" + quote(run.id) + ",\"from\":" + quote(run.from) + ",\"to\":" +
            quote(run.to) + ",\"length_mm\":" + number(run.length_mm) + ",\"od_mm\":" +
            number(run.od_mm) + ",\"min_radius_mm\":" + number(edge.min_radius_mm) +
            ",\"fold_radius_mm\":" + number(run.fold_radius_mm) + ",\"clockwise\":" +
            (run.clockwise ? "true" : "false") + ",\"covering\":" + quote(edge.covering) +
            ",\"wall_mm\":" + number(edge.wall_mm) + ",\"cut_at\":" +
            (edge.cut_at_to ? quote(model.cuts.at(run.id)) : "null") + ",\"wire_ids\":" +
            array(edge.wire_ids, quote) + ",\"points\":" + array(run.points, point) + "}";
    });
    result += ",\"pegs\":" + array(drawing.pegs, [](const NailboardPeg& p) {
        return "{\"id\":" + quote(p.id) + ",\"kind\":" + quote(p.kind) + ",\"x_mm\":" +
            number(p.at.x) + ",\"y_mm\":" + number(p.at.y) + ",\"orientation_deg\":" +
            number(p.orientation_deg) + ",\"holder_radius_mm\":" + number(p.holder_radius_mm) + "}";
    });
    result += ",\"cut_list\":" + array(drawing.cuts, [](const NailboardCut& cut) {
        const auto& w = cut.wire;
        return "{\"wire_id\":" + quote(w.id) + ",\"from_conn:pin\":" + quote(endpoint(w.from)) +
            ",\"to_conn:pin\":" + quote(endpoint(w.to)) + ",\"awg\":" + std::to_string(w.awg) +
            ",\"color\":" + quote(w.color) + ",\"insulation\":" + quote(w.insulation) +
            ",\"od_mm\":" + number(w.od_mm) + ",\"routed_bundle_length_mm\":" +
            number(cut.routed_bundle_length_mm) + ",\"connector_strip_allowance_mm\":" +
            number(cut.connector_strip_allowance_mm) + ",\"crimp_allowance_mm\":" +
            number(cut.crimp_allowance_mm) + ",\"extra_service_loop_mm\":" + number(w.service_loop_mm) +
            ",\"total_cut_length_mm\":" + number(cut.total_cut_length_mm) +
            ",\"from_terminal\":" + quote(w.from.terminal) + ",\"to_terminal\":" +
            quote(w.to.terminal) + ",\"from_strip_mm\":" + number(w.from.strip_mm) +
            ",\"to_strip_mm\":" + number(w.to.strip_mm) + ",\"from_crimp_mm\":" +
            number(w.from.crimp_mm) + ",\"to_crimp_mm\":" + number(w.to.crimp_mm) +
            ",\"splice_id\":" + quote(w.splice_id) + "}";
    });
    result += ",\"cavities\":" + array(drawing.cavities, [](const NailboardCavity& c) {
        return "{\"connector\":" + quote(c.connector) + ",\"pin\":" + quote(c.pin) +
            ",\"wire_id\":" + quote(c.wire_id) + ",\"terminal\":" + quote(c.terminal) + "}";
    });
    return result + ",\"tile_width_mm\":" + number(job.tile_width_mm) + ",\"tile_height_mm\":" +
        number(job.tile_height_mm) + ",\"tile_origins\":" +
        array(drawing.tiles, [](const NailboardTile& t) { return point(t.origin_mm); }) + "}\n";
}

}  // namespace

NailboardDrawing HarnessNailboardGenerator::generate(const NailboardJob& job) {
    NailboardDrawing drawing;
    const Model model(job, drawing);
    const auto rows = tables(job, drawing);
    const double footer = 13 + 4 * static_cast<double>(rows.size());
    Layout(model, job, drawing, footer).flatten();
    Plot(job).render(model, drawing, rows, footer);
    drawing.json = manifest(job, model, drawing);
    return drawing;
}

}  // namespace kr

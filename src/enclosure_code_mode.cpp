// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/enclosure_code_mode.hpp"

#include "board_shapes.hpp"
#include "kr/placement_io.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <numeric>
#include <set>
#include <sstream>
#include <tuple>

namespace kr {
EnclosureCodeError::EnclosureCodeError(std::size_t n, const std::string& message)
    : std::runtime_error("Line " + std::to_string(n) + ": " + message), line(n) {
}

namespace {
using Point = EnclosurePoint;
using Error = EnclosureCodeError;
using Text = std::string_view;

std::ostringstream output() {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17);
    return s;
}

struct Component {
    Box xy;
    double low, high;
    std::string ref;
    double overlap = 0;
};

struct Board {
    EnclosureBoardBindings data;
    std::vector<Component> parts;
};

Board bind_board(const KiCadPcb& pcb, const EnclosureCodeOptions& o) {
    Board result;
    auto& b = result.data;
    double largest = 0;
    for (auto& ring : detail::density_contours(pcb)) {
        double area = 0;
        for (size_t i = 0; i < ring.size(); ++i) area += cross(ring[i], ring[(i + 1) % ring.size()]);
        if (std::abs(area) > largest) {
            largest = std::abs(area);
            b.outline = std::move(ring);
        }
    }
    for (auto& p : b.outline) {
        p = p * .001;
        b.bounds.add(p);
    }
    auto bounds = b.bounds;
    b.width = bounds.x1 - bounds.x0;
    b.depth = bounds.y1 - bounds.y0;
    b.thickness = pcb.stackup.board_thickness_um.value_or(1600) * .001;
    if (!(b.width > 0 && b.depth > 0 && b.thickness > 0))
        throw Error(1, "Expected a closed board outline and positive thickness");
    auto placement = extract_placement_board(pcb);
    std::map<size_t, const PlacementPart*> parts;
    for (auto& p : placement.parts) parts.emplace(p.top_level_index, &p);
    for (auto& fp : pcb.footprints) {
        PlacementPart fallback;
        fallback.reference = fp.reference;
        fallback.footprint = fp.library_id;
        auto found = parts.find(fp.top_level_index);
        if (found == parts.end() || found->second->reference != fp.reference) {
            for (auto& pad : fp.pads) {
                auto& p = fallback.pads.emplace_back();
                p.drill_um = pad.drill_um;
                p.pad_type = pad.pad_type.empty() ? "thru_hole" : pad.pad_type;
                p.net_name = pad.net_name;
            }
        }
        auto& part = found != parts.end() && found->second->reference == fp.reference ? *found->second : fallback;
        auto field = [&](const char* key) {
            auto it = part.fields.find(key);
            return it == part.fields.end() ? std::string{} : it->second;
        };
        bool connector = !field("EnclosurePort").empty() || fp.reference.starts_with("J") ||
                         (fp.reference.starts_with("P") && fp.reference.size() > 1 && fp.reference[1] >= '0' &&
                          fp.reference[1] <= '9') ||
                         fp.library_id.find("Connector") != std::string::npos ||
                         fp.library_id.find("USB") != std::string::npos;
        bool mount = false;
        for (size_t i = 0; i < fp.pads.size(); ++i) {
            auto& pad = fp.pads[i];
            if (pad.drill_um > 0 &&
                ((field("EnclosureMount") == "yes" && pad.drill_um >= 1000) ||
                 (!connector && i < part.pads.size() && is_mounting_hole_placement_pad(part, part.pads[i])))) {
                auto c = pad.position_um * .001;
                b.mounting_holes.push_back({c.x, c.y, pad.drill_um * .001, fp.reference});
                mount = true;
            }
        }
        if (fp.dnp || mount) continue;
        auto p = fp.position_um * .001;
        auto cy = part.assembly_envelope().bbox_um;
        Box box;
        if (!cy.empty()) box = {cy.x0 * .001, cy.y0 * .001, cy.x1 * .001, cy.y1 * .001};
        double height = connector ? 5 : 2;
        auto read = [&](const char* name, auto&... values) {
            std::istringstream in(field(name));
            in.imbue(std::locale::classic());
            return bool((in >> ... >> values));
        };
        double w, d, h;
        if (read("Height", h) && h > 0) height = h;
        if (read("EnclosureBody", w, d, h) && w > 0 && d > 0 && h > 0) {
            height = h;
            for (double x : {-w / 2, w / 2})
                for (double y : {-d / 2, d / 2}) box.add(p + rotate({x, y}, -fp.rotation_deg));
        }
        if (box.empty()) {
            for (auto& pad : fp.pads) {
                auto c = pad.position_um * .001, half = pad.size_um * .0005;
                box.add(c - half);
                box.add(c + half);
            }
            if (box.empty()) box = Box{p.x, p.y, p.x, p.y}.inflated(connector ? 4 : 1);
        }
        bool back = fp.layer == "B.Cu";
        double bottom = o.wall_mm + o.standoff_mm;
        if (connector) {
            std::array distances{std::abs(p.x - bounds.x0), std::abs(p.x - bounds.x1), std::abs(p.y - bounds.y0),
                                 std::abs(p.y - bounds.y1)};
            int side = int(std::min_element(distances.begin(), distances.end()) - distances.begin());
            double width = side < 2 ? box.y1 - box.y0 : box.x1 - box.x0;
            std::string name;
            if (read("EnclosurePort", name, w, h) && w > 0 && h > 0) {
                width = w;
                height = h;
            }
            b.connectors.push_back({fp.reference, p.x, p.y, std::max(1., width), height, side, back});
        }
        double low = back ? bottom - height : bottom + b.thickness;
        result.parts.push_back({box, low, low + height, fp.reference});
    }
    return result;
}

enum class Op { Join, Cut, Intersect };
struct Prism {
    Op op;
    double x, y, z, w, d, h, r = 0;
    bool bevel = false;
    size_t line = 1;
};

struct Budget {
    size_t work, triangles;
    void charge(size_t n = 1) {
        if (work < n) throw Error(1, "Geometry work budget exhausted");
        work -= n;
    }
};

// Token views always refer to the immutable script. No call stack, dynamic
// dispatch into the host or general jumps are available to a program.
struct Interpreter {
    const EnclosureBoardBindings& b;
    size_t instructions, iterations, operations, line = 1;
    std::vector<Text> lines;
    std::map<std::string, double, std::less<>> vars;
    std::map<std::string, Text, std::less<>> refs;
    std::vector<Prism> solids;
    Text input;
    bool dry = false;

    Interpreter(const EnclosureBoardBindings& board, const EnclosureCodeOptions& o, Text script)
        : b(board), instructions(std::min(o.max_instructions, size_t(200000))),
          iterations(std::min(o.max_iterations, size_t(8192))),
          operations(std::min(o.max_operations, size_t(512))) {
        auto q = b.bounds;
        vars = {{"board.width", b.width},  {"board.depth", b.depth},  {"board.thickness", b.thickness},
                {"board.bounds.x0", q.x0}, {"board.bounds.y0", q.y0}, {"board.bounds.x1", q.x1},
                {"board.bounds.y1", q.y1}};
        while (!script.empty()) {
            auto s = script.substr(0, script.find('\n'));
            lines.push_back(s.substr(0, s.find('#')));
            script.remove_prefix(std::min(script.size(), s.size() + 1));
        }
    }
    void tick() {
        if (!instructions) throw Error(line, "Instruction budget exhausted");
        --instructions;
    }
    void space() {
        while (!input.empty() && (input.front() == ' ' || input.front() == '\t' || input.front() == '\r'))
            input.remove_prefix(1);
    }
    bool take(Text s) {
        space();
        if (!input.starts_with(s)) return false;
        input.remove_prefix(s.size());
        return true;
    }
    void expect(Text s) {
        if (!take(s)) throw Error(line, "Expected " + std::string(s));
    }
    Text name() {
        space();
        size_t n = 0;
        for (char c : input) {
            if (!(('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z') || c == '_' ||
                  (n && (c == '.' || ('0' <= c && c <= '9')))))
                break;
            ++n;
        }
        if (!n || n > 96) throw Error(line, "Expected identifier");
        auto s = input.substr(0, n);
        input.remove_prefix(n);
        return s;
    }
    std::string local() {
        auto s = name();
        if (s == "board" || s.find('.') != Text::npos || vars.contains(s) || refs.contains(s))
            throw Error(line, "Invalid or duplicate binding");
        return std::string(s);
    }
    double checked(double x) const {
        if (!std::isfinite(x) || std::abs(x) > 1e7) throw Error(line, "Number outside model range");
        return x;
    }
    double expr(int depth = 0, int priority = 0) {
        tick();
        if (depth > 32) throw Error(line, "Expression nesting limit");
        double value;
        if (take("-"))
            value = -expr(depth + 1, 3);
        else if (take("(")) {
            value = expr(depth + 1);
            expect(")");
        } else {
            auto [end, ec] = kr::from_chars_double(input.data(), input.data() + input.size(), value);
            if (ec == std::errc{})
                input.remove_prefix(size_t(end - input.data()));
            else {
                auto key = name();
                if (key == "min" || key == "max") {
                    expect("(");
                    auto x = expr(depth + 1);
                    expect(",");
                    auto y = expr(depth + 1);
                    expect(")");
                    value = key == "min" ? std::min(x, y) : std::max(x, y);
                } else if (auto it = refs.find(key); it != refs.end()) {
                    expect("==");
                    expect("\"");
                    auto text = input.substr(0, input.find('"'));
                    input.remove_prefix(text.size());
                    expect("\"");
                    value = it->second == text;
                } else {
                    auto it2 = vars.find(key);
                    if (it2 == vars.end()) throw Error(line, "Unknown variable " + std::string(key));
                    value = it2->second;
                }
            }
        }
        checked(value);
        while (true) {
            space();
            char op = input.empty() ? 0 : input[0];
            int p = (op == '+' || op == '-') ? 1 : (op == '*' || op == '/') ? 2 : 0;
            if (p <= priority) return value;
            input.remove_prefix(1);
            auto rhs = expr(depth + 1, p);
            if (op == '/' && rhs == 0 && !dry) throw Error(line, "Division by zero");
            value = checked(op == '+'   ? value + rhs
                            : op == '-' ? value - rhs
                            : op == '*' ? value * rhs
                            : rhs == 0  ? 0
                                        : value / rhs);
        }
    }
    void operation(Text cmd) {
        bool prefix = cmd == "join" || cmd == "cut" || cmd == "intersect";
        auto kind = prefix ? name() : cmd;
        Op op = cmd == "intersect" ? Op::Intersect
                : cmd == "cut" || (!prefix && (kind == "hole" || kind == "slot" || kind == "vent_array"))
                    ? Op::Cut
                    : Op::Join;
        expect("(");
        std::array<double, 8> a{};
        size_t n = 0;
        do {
            if (n == a.size()) throw Error(line, "Too many arguments");
            a[n++] = expr();
        } while (take(","));
        expect(")");
        bool circle = kind == "cylinder" || kind == "hole";
        bool vents = kind == "vent_array";
        bool modifier = kind == "fillet_edges" || kind == "chamfer_edges" || kind == "shell";
        size_t count = circle                            ? 5
                       : vents                           ? 8
                       : kind == "rounded_box"           ? 7
                       : modifier                        ? 1
                       : kind == "slot" || kind == "box" ? 6
                                                         : 0;
        if ((count != n && !(kind == "shell" && n == 2)) || (modifier && prefix))
            throw Error(line, "Unknown operation or wrong argument count");
        if (dry) return;
        auto spend = [&] {
            if (!operations) throw Error(line, "Solid operation budget exhausted");
            --operations;
        };
        auto add = [&](Prism p) {
            spend();
            p.line = line;
            if (!(p.w > 0 && p.d > 0 && p.h > 0 && p.r >= 0 && 2 * p.r <= std::min(p.w, p.d) + 1e-10))
                throw Error(line, "Invalid profile dimensions");
            if (solids.empty() && p.op != Op::Join) throw Error(line, "Expected initial solid");
            solids.push_back(p);
        };
        if (modifier) {
            if (solids.empty() || a[0] <= 0) throw Error(line, "Expected box and positive distance");
            auto& p = solids.back();
            if (kind == "shell") {
                auto w = a[0];
                if (p.op != Op::Join || a[1] < 0) throw Error(line, "Invalid shell");
                add({Op::Cut, p.x + w, p.y + w, p.z + w, p.w - 2 * w, p.d - 2 * w, p.h - w - a[1],
                     std::max(0., p.r - w), p.bevel});
            } else {
                spend();
                if (p.r || 2 * a[0] > std::min(p.w, p.d)) throw Error(line, "Invalid edge distance");
                p.r = a[0];
                p.bevel = kind == "chamfer_edges";
            }
        } else if (circle) {
            add({op, a[0] - a[3], a[1] - a[3], a[2], 2 * a[3], 2 * a[3], a[4], a[3]});
        } else {
            if (vents && (a[6] < 1 || std::floor(a[6]) != a[6] || a[7] <= 0 || op == Op::Intersect))
                throw Error(line, "Invalid vent array");
            double r = kind == "rounded_box" ? a[6] : kind == "slot" || vents ? std::min(a[3], a[4]) / 2 : 0;
            for (int i = 0; i < (vents ? a[6] : 1); ++i)
                add({op, a[0], checked(a[1] + i * a[7]), a[2], a[3], a[4], a[5], r});
        }
    }
    void finish() {
        space();
        if (!input.empty()) throw Error(line, "Unexpected trailing input");
    }
    void loop(size_t& pc, int depth) {
        auto k = local();
        if (name() != "in") throw Error(line, "Expected in");
        auto array = name();
        finish();
        bool holes = array == "board.mounting_holes", ports = array == "board.connectors";
        if (!holes && !ports && array != "board.outline") throw Error(line, "Expected board array");
        size_t length = holes ? b.mounting_holes.size() : ports ? b.connectors.size() : b.outline.size();
        auto start = pc;
        bool skipping = dry;
        dry = dry || !length;
        vars.emplace(k, 0);
        for (size_t i = 0; i < (dry ? 1 : length); ++i) {
            if (!iterations) throw Error(line, "Iteration budget exhausted");
            --iterations;
            Vec2 point;
            if (holes) {
                EnclosureHoleBinding empty{};
                auto& h = dry ? empty : b.mounting_holes[i];
                point = {h.x, h.y};
                vars[k + ".drill"] = h.drill;
                refs[k + ".ref"] = h.ref;
            } else if (ports) {
                EnclosureConnectorBinding empty{};
                auto& c = dry ? empty : b.connectors[i];
                point = {c.x, c.y};
                refs[k + ".ref"] = c.ref;
                vars[k + ".width"] = c.width;
                vars[k + ".height"] = c.height;
                vars[k + ".side"] = c.side;
                vars[k + ".back"] = c.back;
                vars[k + ".vertical"] = c.side < 2;
                vars[k + ".edge_x"] = c.side == 0 ? b.bounds.x0 : c.side == 1 ? b.bounds.x1 : c.x;
                vars[k + ".edge_y"] = c.side == 2 ? b.bounds.y0 : c.side == 3 ? b.bounds.y1 : c.y;
            } else if (!dry)
                point = b.outline[i];
            vars[k + ".x"] = point.x;
            vars[k + ".y"] = point.y;
            pc = start;
            block(pc, depth + 1);
        }
        vars.erase(k);
        refs.erase(k + ".ref");
        auto prefix = k + ".";
        auto i = vars.lower_bound(prefix);
        while (i != vars.end() && i->first.starts_with(prefix)) i = vars.erase(i);
        dry = skipping;
    }
    void block(size_t& pc, int depth = 0) {
        if (depth > 12) throw Error(line, "Loop nesting limit");
        std::vector<std::string> locals;
        while (pc < lines.size()) {
            line = pc + 1;
            input = lines[pc++];
            tick();
            space();
            if (input.empty()) continue;
            auto cmd = name();
            if (cmd == "end") {
                finish();
                if (!depth) throw Error(line, "Unmatched end");
                for (auto& k : locals) vars.erase(k);
                return;
            }
            if (cmd == "for") {
                loop(pc, depth);
                continue;
            }
            if (cmd == "let") {
                auto k = local();
                expect("=");
                vars.emplace(k, expr());
                locals.push_back(k);
            } else
                operation(cmd);
            finish();
        }
        if (depth) throw Error(line, "Missing end");
    }
};

// Partition at profile vertices and segment intersections. Between successive
// X events the order of all edges is fixed. Each open trapezoid times a Z
// interval therefore has an exact, constant boolean value. No voxel sampling.
double snap(double v) {
    return std::round(v * 1e8) / 1e8;
}
struct Segment {
    Vec2 a, b, axis;
    double radius;
    size_t owner;
    std::map<double, double> crossings;
    double at(double x) const {
        if (auto it = crossings.find(x); it != crossings.end()) return it->second;
        if (x == a.x) return a.y;
        if (x == b.x) return b.y;
        return snap(a.y + (b.y - a.y) * ((x - a.x) / (b.x - a.x)));
    }
};

void profile(std::vector<Segment>& edges, const Prism& p, size_t owner) {
    // Fixed quarter-circle stations keep chord placement independent of libm.
    constexpr double cosine[] = {1,
                                 .9807852804032304,
                                 .9238795325112867,
                                 .8314696123025452,
                                 .7071067811865476,
                                 .5555702330196022,
                                 .3826834323650898,
                                 .1950903220161283,
                                 0};
    auto edge = [&](Vec2 a, Vec2 b, Vec2 centre = {}, double r = 0) {
        if (a.x == b.x && a.y == b.y) return;
        edges.push_back({a, b, centre, r, owner, {}});
    };
    Vec2 first, last;
    for (int corner = 0; corner < 4; ++corner) {
        Vec2 centre{p.x + (corner == 0 || corner == 3 ? p.w - p.r : p.r), p.y + (corner < 2 ? p.d - p.r : p.r)};
        for (int i = 0; i <= 8; i += (p.bevel || !p.r) ? 8 : 1) {
            Vec2 v{cosine[i], cosine[8 - i]};
            for (int j = 0; j < corner; ++j) v = {-v.y, v.x};
            Vec2 q{snap(centre.x + v.x * p.r), snap(centre.y + v.y * p.r)};
            if (corner || i)
                edge(last, q, centre, i && !p.bevel ? p.r : 0);
            else
                first = q;
            last = q;
        }
    }
    edge(last, first);
}

struct Boundary {
    Vec2 a, b; // material on left
};

struct Model {
    EnclosureMesh mesh;
    std::vector<EnclosureFace> faces;
    double wall = 1e100;
    Budget budget;
    std::vector<std::vector<Boundary>> layers;

    void face(std::vector<Point> polygon, bool reverse, const Segment* side = nullptr) {
        if (polygon.size() < 3) throw Error(1, "Collapsed profile");
        if (reverse) std::reverse(polygon.begin() + 1, polygon.end());
        auto start = mesh.size();
        if ((polygon.size() > 4 ? polygon.size() : polygon.size() - 2) + start > budget.triangles)
            throw Error(1, "Triangle budget exhausted");
        if (polygon.size() <= 4) {
            for (size_t i = 2; i < polygon.size(); ++i) mesh.push_back({polygon[0], polygon[i - 1], polygon[i]});
        } else {
            Point centre{};
            for (auto p : polygon)
                for (int j = 0; j < 3; ++j) centre[j] += p[j] / polygon.size();
            centre[2] = polygon.front()[2];
            for (size_t i = 0; i < polygon.size(); ++i)
                mesh.push_back({centre, polygon[i], polygon[(i + 1) % polygon.size()]});
        }
        auto& t = mesh[start];
        Point normal{};
        for (int i = 0; i < 3; ++i) {
            int j = (i + 1) % 3, k = (i + 2) % 3;
            normal[i] = (t[1][j] - t[0][j]) * (t[2][k] - t[0][k]) - (t[1][k] - t[0][k]) * (t[2][j] - t[0][j]);
        }
        double length = std::sqrt(std::inner_product(normal.begin(), normal.end(), normal.begin(), 0.));
        if (!(length > 0)) throw Error(1, "Degenerate face");
        for (auto& x : normal) x /= length;
        Point origin = t[0];
        if (side && side->radius) origin = {side->axis.x, side->axis.y, t[0][2]};
        faces.push_back({start, mesh.size() - start, origin, normal, side ? side->radius : 0});
    }
    void vertical(Vec2 a, Vec2 b, size_t k, const std::vector<double>& z, const Segment* edge = nullptr) {
        layers[k].push_back({a, b});
        face({{a.x, a.y, z[k]}, {b.x, b.y, z[k]}, {b.x, b.y, z[k + 1]}, {a.x, a.y, z[k + 1]}}, false, edge);
    }

    // Measure opposing walls at the closest points of overlapping face
    // projections. Adjacent corners and the gap between separate ribs face out.
    void thickness() {
        for (auto& layer : layers) {
            std::sort(layer.begin(), layer.end(),
                      [](auto a, auto b) { return std::min(a.a.x, a.b.x) < std::min(b.a.x, b.b.x); });
            for (auto& a : layer) {
                Vec2 v = a.b - a.a;
                auto l = norm(v);
                Vec2 n{-v.y / l, v.x / l};
                for (auto& b : layer) {
                    budget.charge();
                    if (std::min(b.a.x, b.b.x) > std::max(a.a.x, a.b.x) + wall) break;
                    if (std::max(b.a.x, b.b.x) < std::min(a.a.x, a.b.x) - wall) continue;
                    auto u = b.b - b.a;
                    if (dot(v, u) > -.9 * l * norm(u)) continue;
                    for (auto q : {b.a, b.b}) {
                        double along = dot(q - a.a, v) / l;
                        if (along < -1e-8 || along > l + 1e-8) continue;
                        double gap = dot(q - a.a, n);
                        if (gap > 1e-8 && gap < wall) wall = gap;
                    }
                }
            }
        }
    }
};

struct Band {
    double left, right;
    const Segment* edge;
};
struct Slab {
    std::vector<Band> bands;
    std::vector<std::vector<bool>> cells;

    bool inside(size_t i, size_t k) const { return i < cells.size() && k < cells[i].size() && cells[i][k]; }
};

Slab classify(double x0, double x1, const std::vector<Segment>& edges, const std::vector<Prism>& shapes,
              const std::vector<double>& z, Budget& budget) {
    Slab s;
    budget.charge(edges.size());
    for (auto& e : edges) {
        if (std::min(e.a.x, e.b.x) > x0 || std::max(e.a.x, e.b.x) < x1) continue;
        s.bands.push_back({e.at(x0), e.at(x1), &e});
    }
    std::sort(s.bands.begin(), s.bands.end(), [](auto& a, auto& b) {
        return std::tie(a.left, a.right, a.edge->owner) < std::tie(b.left, b.right, b.edge->owner);
    });
    std::vector<bool> active(shapes.size());
    size_t out = 0;
    for (size_t i = 0; i < s.bands.size();) {
        auto band = s.bands[i];
        do {
            auto j = s.bands[i++].edge->owner;
            active[j] = !active[j];
        } while (i < s.bands.size() && s.bands[i].left == band.left && s.bands[i].right == band.right);
        if (out && band.right < s.bands[out - 1].right)
            throw Error(shapes[band.edge->owner].line, "Unresolved profile crossing");
        s.bands[out++] = band;
        if (i == s.bands.size()) break;
        budget.charge(z.size() * shapes.size());
        auto& values = s.cells.emplace_back(z.size() - 1, false);
        for (size_t j = 0; j < shapes.size(); ++j) {
            auto& p = shapes[j];
            if (!active[j] && p.op != Op::Intersect) continue;
            for (size_t k = 0; k + 1 < z.size(); ++k) {
                bool in = active[j] && z[k] >= p.z && z[k + 1] <= snap(p.z + p.h);
                if (p.op == Op::Intersect)
                    values[k] = values[k] && in;
                else if (in)
                    values[k] = p.op == Op::Join;
            }
        }
    }
    s.bands.resize(out);
    return s;
}

// Subdivide both caps at the union of the adjacent slabs' edge endpoints.
// This also splits the vertical transition faces at exactly the same vertices.
std::vector<double> station(Model& model, const Slab& left, const Slab& right, double x,
                            const std::vector<double>& z) {
    std::set<double> ys;
    for (auto& e : left.bands) ys.insert(e.right);
    for (auto& e : right.bands) ys.insert(e.left);
    std::vector<double> y(ys.begin(), ys.end());
    size_t i = 0, j = 0;
    model.budget.charge(y.size() * z.size());
    for (size_t m = 1; m < y.size(); ++m) {
        while (i < left.bands.size() && left.bands[i].right < y[m]) ++i;
        while (j < right.bands.size() && right.bands[j].left < y[m]) ++j;
        for (size_t k = 0; k + 1 < z.size(); ++k) {
            bool a = left.inside(i - 1, k), b = right.inside(j - 1, k);
            if (a != b) model.vertical({x, a ? y[m - 1] : y[m]}, {x, a ? y[m] : y[m - 1]}, k, z);
        }
    }
    return y;
}

void collide(Component& c, double margin, double x0, double x1, Band a, Band b, double z0, double z1) {
    auto q = c.xy.inflated(margin);
    double low = std::max(x0, q.x0), high = std::min(x1, q.x1);
    double dz = std::min(z1, c.high + margin) - std::max(z0, c.low - margin);
    if (low >= high || dz <= 0) return;
    auto y = [&](Band e, double x) { return e.left + (e.right - e.left) * ((x - x0) / (x1 - x0)); };
    double dy = std::min(q.y1, std::max(y(b, low), y(b, high))) - std::max(q.y0, std::min(y(a, low), y(a, high)));
    c.overlap = std::max(c.overlap, std::min({high - low, dy, dz}));
}

void emit(Model& model, const Slab& s, double x0, double x1, const std::vector<double>& left,
          const std::vector<double>& right, const std::vector<double>& z, std::vector<Component>& parts,
          double margin) {
    for (size_t i = 0; i < s.cells.size(); ++i) {
        auto a = s.bands[i], b = s.bands[i + 1];
        double bottom = 0;
        for (size_t k = 0; k + 1 < z.size(); ++k) {
            if (!s.inside(i, k)) continue;
            if (!s.inside(i - 1, k)) model.vertical({x0, a.left}, {x1, a.right}, k, z, a.edge);
            if (!s.inside(i + 1, k)) model.vertical({x1, b.right}, {x0, b.left}, k, z, b.edge);
            auto cap = [&](double h, bool down) {
                std::vector<Point> ring;
                auto r = std::lower_bound(right.begin(), right.end(), a.right);
                for (; r != right.end() && *r <= b.right; ++r) ring.push_back({x1, *r, h});
                auto l = std::upper_bound(left.begin(), left.end(), b.left);
                while (l != left.begin() && *std::prev(l) >= a.left) ring.push_back({x0, *--l, h});
                // A collapsed end yields a triangle. A split end needs a fan
                // even for four vertices when three of them are collinear.
                if (ring.size() == 4 && (a.left == b.left || a.right == b.right)) {
                    if (a.left == b.left) std::rotate(ring.begin(), ring.end() - 1, ring.end());
                }
                model.face(std::move(ring), down);
            };
            if (!s.inside(i, k - 1)) {
                bottom = z[k];
                cap(bottom, true);
            }
            if (!s.inside(i, k + 1)) {
                cap(z[k + 1], false);
                model.wall = std::min(model.wall, z[k + 1] - bottom);
                model.budget.charge(parts.size());
                for (auto& c : parts) collide(c, margin, x0, x1, a, b, bottom, z[k + 1]);
            }
        }
    }
}

Model evaluate(std::vector<Prism>& shapes, std::vector<Component>& parts, const EnclosureCodeOptions& o) {
    if (shapes.empty()) throw Error(1, "Empty program");
    Model m;
    m.budget = {std::min(o.max_work, size_t(60000000)), std::min(o.max_triangles, size_t(150000))};
    std::vector<Segment> edges;
    std::set<double> xs, zs;
    for (size_t i = 0; i < shapes.size(); ++i) {
        auto& p = shapes[i];
        p.z = snap(p.z);
        if (std::min({p.w, p.d, p.h}) < 1e-5) throw Error(p.line, "Feature below model resolution");
        profile(edges, p, i);
        zs.insert(p.z);
        zs.insert(snap(p.z + p.h));
    }
    size_t intersections = 0;
    for (auto& e : edges) {
        xs.insert(e.a.x);
        m.budget.charge(size_t(&e - edges.data()));
        for (auto* f = edges.data(); f != &e; ++f) {
            if (e.owner == f->owner || std::max(e.a.x, e.b.x) <= std::min(f->a.x, f->b.x) ||
                std::max(f->a.x, f->b.x) <= std::min(e.a.x, e.b.x))
                continue;
            auto u = e.b - e.a, v = f->b - f->a;
            double den = cross(u, v);
            if (!den) continue;
            double t = cross(f->a - e.a, v) / den, s = cross(f->a - e.a, u) / den;
            if (t > 0 && t < 1 && s > 0 && s < 1) {
                // Snap each shared intersection once. Evaluating the two
                // slopes independently at a rounded X can reverse their order.
                auto x = snap(e.a.x + t * u.x);
                auto y = snap(e.a.y + t * u.y);
                if (++intersections > 65536)
                    throw Error(shapes[e.owner].line, "Profile intersection budget exhausted");
                xs.insert(x);
                e.crossings[x] = y;
                f->crossings[x] = y;
            }
            if (xs.size() > 32768) throw Error(shapes[e.owner].line, "Profile intersection budget exhausted");
        }
    }
    std::vector<double> x(xs.begin(), xs.end()), z(zs.begin(), zs.end()), left;
    m.layers.resize(z.size() - 1);
    Slab current;
    for (size_t i = 0; i < x.size(); ++i) {
        Slab next;
        if (i + 1 < x.size()) next = classify(x[i], x[i + 1], edges, shapes, z, m.budget);
        auto right = station(m, current, next, x[i], z);
        if (i) emit(m, current, x[i - 1], x[i], left, right, z, parts, o.component_clearance_mm);
        current = std::move(next);
        left = std::move(right);
    }
    m.thickness();
    return m;
}
} // namespace

EnclosureBoardBindings enclosure_board_bindings(const KiCadPcb& board) {
    return bind_board(board, {}).data;
}

EnclosureSolid compile_enclosure_script(const KiCadPcb& pcb, Text program, const EnclosureCodeOptions& options) {
    if (program.size() > std::min(options.max_script_bytes, size_t(65536)))
        throw Error(1, "Script memory budget exhausted");
    for (double x :
         {options.min_wall_mm, options.density_g_cm3, options.wall_mm, options.standoff_mm, options.headroom_mm})
        if (!(x > 0 && x < 1e5)) throw Error(1, "Invalid enclosure options");
    for (double x : {options.clearance_mm, options.component_clearance_mm})
        if (!(x >= 0 && x < 1e5)) throw Error(1, "Invalid clearance");
    auto board = bind_board(pcb, options);
    Interpreter interpreter(board.data, options, program);
    size_t pc = 0;
    interpreter.block(pc);
    if (auto datum = interpreter.vars.find("pcb_bottom"); datum != interpreter.vars.end()) {
        const double offset = datum->second - (options.wall_mm + options.standoff_mm);
        for (auto& part : board.parts) {
            part.low += offset;
            part.high += offset;
        }
    }
    auto m = evaluate(interpreter.solids, board.parts, options);
    EnclosureSolid result;
    auto& body = result.body_;
    body.mesh = std::move(m.mesh);
    body.verification = ParametricEnclosureAuthor::verify(body.mesh);
    if (!body.verification.valid())
        throw Error(interpreter.solids.back().line, "Expected one closed manifold solid");
    body.mass_g = body.verification.volume_mm3 * options.density_g_cm3 / 1000;
    result.faces_ = std::move(m.faces);
    result.wall_ = m.wall;
    result.required_ = options.min_wall_mm;
    for (auto& c : board.parts)
        if (c.overlap > 1e-8) result.collisions_.push_back({c.ref, "solid clearance", c.overlap});
    return result;
}

bool EnclosureSolid::exportable() const {
    return !body_.mesh.empty() && body_.verification.valid() && wall_ + 1e-8 >= required_;
}

std::string generate_starter_enclosure_script(const KiCadPcb& pcb, const EnclosureCodeOptions& o) {
    auto b = enclosure_board_bindings(pcb);
    auto s = output();
    s << std::setprecision(10);
    s << "# Board coordinates in mm. Base exterior at Z = 0.\n"
      << "let wall = " << o.wall_mm << "\nlet gap = " << o.clearance_mm << "\nlet post = " << o.standoff_mm
      << "\nlet head = " << o.headroom_mm << "\n"
      << "let pad = wall + gap\n"
         "let x = board.bounds.x0 - pad\n"
         "let y = board.bounds.y0 - pad\n"
         "let w = board.width + 2*pad\n"
         "let d = board.depth + 2*pad\n"
         "let pcb_bottom = wall + post\n"
         "let top = pcb_bottom + board.thickness\n"
         "let roof = top + head\n"
         "rounded_box(x,y,0,w,d,roof+wall,wall+gap)\n"
         "shell(wall,wall)\n"
         "# Slots through both skins, before adding supports\n";
    int count = std::clamp(int(std::min(6., b.depth / 4)), 1, 6);
    s << "let slots = " << count
      << "\n"
         "let pitch = min(5,board.depth / slots)\n"
         "vent_array(x+pad+board.width*.3,y+d/2-pitch*(slots/"
         "2-.3),-1,board.width*.4,pitch*.4,roof+wall+2,slots,pitch)\n"
         "for h in board.mounting_holes\n"
         "  join cylinder(h.x,h.y,wall,h.drill/2+wall,post)\n"
         "  cut hole(h.x,h.y,wall,h.drill*.4,post+1)\n"
         "end\n"
         "for c in board.connectors\n"
         "  let span = c.width + 1\n"
         "  let dx = span + c.vertical*(2*pad+2-span)\n"
         "  let dy = 2*pad+2 + c.vertical*(span-2*pad-2)\n"
         "  let z = top - c.back*(board.thickness+c.height)\n"
         "  cut box(c.edge_x-dx/2,c.edge_y-dy/2,max(wall,z-.5),dx,dy,min(head,c.height+1))\n"
         "end\n";
    return s.str();
}

namespace {
struct Indexed {
    std::vector<Point> vertices;
    std::vector<std::array<size_t, 3>> triangles;
    explicit Indexed(const EnclosureMesh& mesh) {
        std::map<Point, size_t> ids;
        for (auto& f : mesh) {
            auto& t = triangles.emplace_back();
            for (int i = 0; i < 3; ++i) {
                auto [it, added] = ids.emplace(f[i], ids.size());
                if (added) vertices.push_back(f[i]);
                t[i] = it->second;
            }
        }
    }
};

// Stored ZIP entries, fixed date, no host-dependent metadata.
void word(std::string& s, uint32_t value, int bytes = 2) {
    for (int i = 0; i < bytes; ++i) s.push_back(char((value >> (8 * i)) & 255));
}
struct Package {
    std::string data, directory;
    int count = 0;
    void entry(Text name, Text payload) {
        uint32_t crc = ~0u;
        for (unsigned char b : payload) {
            crc ^= b;
            for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
        }
        std::string h;
        for (int v : {20, 0, 0, 0, 33}) word(h, v);
        word(h, ~crc, 4);
        word(h, static_cast<uint32_t>(payload.size()), 4);
        word(h, static_cast<uint32_t>(payload.size()), 4);
        word(h, static_cast<uint32_t>(name.size()));
        word(h, 0);
        directory += "PK\1\2";
        word(directory, 20);
        directory += h;
        directory.append(10, '\0');
        word(directory, static_cast<uint32_t>(data.size()), 4);
        directory += name;
        data += "PK\3\4";
        data += h;
        data += name;
        data += payload;
        ++count;
    }
    std::string finish() {
        auto offset = data.size();
        data += directory;
        data += "PK\5\6";
        word(data, 0, 4);
        word(data, static_cast<uint32_t>(count));
        word(data, static_cast<uint32_t>(count));
        word(data, static_cast<uint32_t>(directory.size()), 4);
        word(data, static_cast<uint32_t>(offset), 4);
        word(data, 0);
        return std::move(data);
    }
};

std::string three_mf(const Indexed& index) {
    Package zip;
    zip.entry(
        "[Content_Types].xml",
        R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/></Types>)");
    zip.entry(
        "_rels/.rels",
        R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Target="/3D/3dmodel.model" Id="r1" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>)");
    auto xml = output();
    xml << R"(<model unit="millimeter" xml:lang="en-US" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02"><resources><object id="1" type="model"><mesh><vertices>)";
    for (auto p : index.vertices)
        xml << "<vertex x=\"" << p[0] << "\" y=\"" << p[1] << "\" z=\"" << p[2] << "\"/>";
    xml << "</vertices><triangles>";
    for (auto t : index.triangles)
        xml << "<triangle v1=\"" << t[0] << "\" v2=\"" << t[1] << "\" v3=\"" << t[2] << "\"/>";
    xml << R"(</triangles></mesh></object></resources><build><item objectid="1"/></build></model>)";
    zip.entry("3D/3dmodel.model", xml.str());
    return zip.finish();
}

// AP214 advanced B-rep. Adjacent faces share the same EDGE_CURVE and
// traverse it in opposite senses. The support planes use the mesh winding.
std::string step(const Indexed& index) {
    auto out = output();
    out << std::scientific << std::uppercase;
    out << "ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION(('Enclosure'),'2;1');\n"
           "FILE_NAME('enclosure.step','2000-01-01T00:00:00',(''),(''),'','','');\n"
           "FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));\nENDSEC;\nDATA;\n"
           "#1=APPLICATION_CONTEXT('automotive design');\n"
           "#2=APPLICATION_PROTOCOL_DEFINITION('international standard','automotive_design',2000,#1);\n"
           "#3=PRODUCT_CONTEXT('',#1,'mechanical');\n"
           "#4=PRODUCT('1','Enclosure','',(#3));\n"
           "#5=PRODUCT_DEFINITION_FORMATION('','',#4);\n"
           "#6=PRODUCT_DEFINITION_CONTEXT('part definition',#1,'design');\n"
           "#7=PRODUCT_DEFINITION('design','',#5,#6);\n"
           "#8=PRODUCT_DEFINITION_SHAPE('','',#7);\n"
           "#9=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));\n"
           "#10=(NAMED_UNIT(*)PLANE_ANGLE_UNIT()SI_UNIT($,.RADIAN.));\n"
           "#11=(NAMED_UNIT(*)SI_UNIT($,.STERADIAN.)SOLID_ANGLE_UNIT());\n"
           "#12=UNCERTAINTY_MEASURE_WITH_UNIT(LENGTH_MEASURE(1.E-7),#9,'distance_accuracy_value','');\n"
           "#13=(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNCERTAINTY_ASSIGNED_CONTEXT((#12))"
           "GLOBAL_UNIT_ASSIGNED_CONTEXT((#9,#10,#11))REPRESENTATION_CONTEXT('','3D'));\n";
    size_t id = 13;
    auto entity = [&](auto... args) {
        out << "#" << ++id << "=";
        (out << ... << args) << ";\n";
        return id;
    };
    auto direction = [&](Point v) { return entity("DIRECTION('',(", v[0], ",", v[1], ",", v[2], "))"); };
    std::vector<size_t> points, vertices, faces;
    for (auto p : index.vertices) {
        points.push_back(entity("CARTESIAN_POINT('',(", p[0], ",", p[1], ",", p[2], "))"));
        vertices.push_back(entity("VERTEX_POINT('',#", points.back(), ")"));
    }
    std::map<std::pair<size_t, size_t>, size_t> edges;
    for (auto t : index.triangles) {
        std::array<size_t, 3> oriented{};
        Point first{}, second{};
        for (int i = 0; i < 3; ++i) {
            auto a = t[i], b = t[(i + 1) % 3];
            Point d{};
            for (int j = 0; j < 3; ++j) d[j] = index.vertices[b][j] - index.vertices[a][j];
            if (i == 0) first = d;
            if (i == 1) second = d;
            auto [it, added] = edges.emplace(std::minmax(a, b), 0);
            if (added) {
                auto dir = direction(d);
                auto vector = entity("VECTOR('',#", dir, ",1.)");
                auto line = entity("LINE('',#", points[a], ",#", vector, ")");
                it->second = entity("EDGE_CURVE('',#", vertices[a], ",#", vertices[b], ",#", line, ",.T.)");
            }
            oriented[i] = entity("ORIENTED_EDGE('',*,*,#", it->second, added ? ",.T.)" : ",.F.)");
        }
        Point normal{};
        for (int i = 0; i < 3; ++i) {
            int j = (i + 1) % 3, k = (i + 2) % 3;
            normal[i] = first[j] * second[k] - first[k] * second[j];
        }
        auto axis = direction(normal);
        auto ref = direction(first);
        auto frame = entity("AXIS2_PLACEMENT_3D('',#", points[t[0]], ",#", axis, ",#", ref, ")");
        auto plane = entity("PLANE('',#", frame, ")");
        auto loop = entity("EDGE_LOOP('',(#", oriented[0], ",#", oriented[1], ",#", oriented[2], "))");
        auto bound = entity("FACE_OUTER_BOUND('',#", loop, ",.T.)");
        faces.push_back(entity("ADVANCED_FACE('',(#", bound, "),#", plane, ",.T.)"));
    }
    out << "#" << ++id << "=CLOSED_SHELL('',(";
    for (auto f : faces) out << (f == faces.front() ? "#" : ",#") << f;
    out << "));\n";
    auto solid = entity("MANIFOLD_SOLID_BREP('Enclosure',#", id, ")");
    auto representation = entity("ADVANCED_BREP_SHAPE_REPRESENTATION('',(#", solid, "),#13)");
    entity("SHAPE_DEFINITION_REPRESENTATION(#8,#", representation, ")");
    out << "ENDSEC;\nEND-ISO-10303-21;\n";
    return out.str();
}
} // namespace

std::string EnclosureSolid::export_bytes(EnclosureFormat format) const {
    if (!exportable()) throw std::invalid_argument("Export requires a verified solid meeting the minimum wall");
    switch (format) {
    case EnclosureFormat::Step:
        return step(Indexed(body_.mesh));
    case EnclosureFormat::ThreeMF:
        return three_mf(Indexed(body_.mesh));
    case EnclosureFormat::Stl:
        return body_.binary_stl();
    case EnclosureFormat::Obj:
        return body_.obj();
    }
    throw std::invalid_argument("Unknown enclosure format");
}
} // namespace kr

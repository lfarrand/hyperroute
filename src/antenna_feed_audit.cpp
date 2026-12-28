// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/antenna_feed_audit.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "kr/board_audit.hpp"

namespace kr {
namespace {

bool finite(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }
bool named(const std::string& s) { return s.find_first_not_of(" \t\r\n") != std::string::npos; }

// Half of a symmetric microstrip cross section in units of substrate height.
// Place nodes exactly on both copper faces, the strip edge and the dielectric
// boundary. The outer air cells grow quadratically away from the strip.
double capacitance(double half_width, double thickness, double er, int n) {
    std::vector<double> x, y;
    for (int i = 0; i <= n; ++i) {
        const double u = double(i) / n;
        x.push_back(half_width * u * (2 - u));
        y.push_back(u * (2 - u));
    }
    const int metal = n / 6;
    for (int i = 1; i <= metal; ++i) y.push_back(1 + thickness * i / metal);
    for (int i = 1; i <= 2 * n; ++i) {
        const double u = double(i) / (2 * n);
        x.push_back(half_width + 16 * u * u);
        y.push_back(1 + thickness + 16 * u * u);
    }
    const int nx = 3 * n + 1, ny = nx + metal;
    // Ground is at zero volts and the strip at one volt. The free nodes
    // retain row order so that the stiffness matrix has half-bandwidth nx.
    const int strip = -2, plane = -1;
    std::vector<int> id(nx * ny);
    int size = 0;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            const bool copper = i <= n && j >= n && j <= n + metal;
            id[j * nx + i] = !j ? plane : copper ? strip : size++;
        }
    }
    std::vector<double> a(size * (nx + 1)), rhs(size);
    auto row = [&](int i) { return a.data() + i * (nx + 1); };
    double energy = 0;
    // Add g*(Va-Vb)^2 to twice the energy. Each rectangular cell contributes
    // half its flux to each parallel edge. No flux crosses the outer boundary.
    auto edge = [&](int u, int v, double g) {
        if (u < 0) std::swap(u, v);
        if (u < 0) return;  // both endpoints on the same conductor
        row(u)[0] += g;
        if (v >= 0) {
            row(v)[0] += g;
            row(u)[v - u] -= g;
        } else if (v == strip) {
            rhs[u] += g;
            energy += g;
        }
    };
    for (int j = 0; j + 1 < ny; ++j) {
        for (int i = 0; i + 1 < nx; ++i) {
            const double dx = x[i + 1] - x[i], dy = y[j + 1] - y[j];
            const double weight = 0.5 * (j < n ? er : 1);
            const int p = j * nx + i;
            for (int k : {0, 1}) {
                edge(id[p + k * nx], id[p + k * nx + 1], weight * dy / dx);
                edge(id[p + k], id[p + k + nx], weight * dx / dy);
            }
        }
    }
    // Eliminate each potential by completing its square. The remaining
    // constant is the minimum of V' A V - 2 rhs' V + energy, so no back
    // substitution or convergence threshold is needed.
    for (int i = 0; i < size; ++i) {
        const double* r = row(i);
        if (!(r[0] > 0)) return 0;
        energy -= rhs[i] * rhs[i] / r[0];
        const int last = std::min(nx, size - 1 - i);
        for (int j = 1; j <= last; ++j) {
            if (r[j] == 0) continue;
            const double factor = r[j] / r[0];
            rhs[i + j] -= factor * rhs[i];
            double* next = row(i + j);
            for (int k = j; k <= last; ++k) next[k - j] -= factor * r[k];
        }
    }
    // Reflect the half domain. At one volt twice the energy equals C.
    return 2 * 8.8541878128e-12 * energy;
}

void solve_section(const ImpedanceLayerGeometry& g, const KiCadSegment& s, AntennaFeedReport& report) {
    const auto model = solve_impedance(g, s.width_um, std::nullopt);
    if (!model.ok) {
        report.incomplete.push_back(s.net_name + ": " + model.refusal_reason);
        return;
    }
    const double w = 0.5 * s.width_um / g.dielectric_h1_um;
    const double t = g.copper_thickness_um / g.dielectric_h1_um;
    double coarse = 0;
    for (int n : {12, 24}) {
        const double c = capacitance(w, t, g.dielectric_er1, n);
        const double air = capacitance(w, t, 1, n);
        if (!(c > 0 && air > 0)) {
            report.incomplete.push_back(s.net_name + ": invalid electrostatic section");
            return;
        }
        const double z = 1 / (299792458.0 * std::sqrt(c * air));
        if (n == 12) coarse = z;
        else report.sections.push_back({s.layer, s.net_name, g.reference_layers.front(), model.equation_id,
                                        (s.start_um + s.end_um) * 0.5, s.width_um, model.z0_ohm,
                                        coarse, z, z - coarse, c, air});
    }
}

using Fills = std::vector<const KiCadFilledPolygon*>;

// Sweep the rectangle in its own frame. Between consecutive events the order
// of boundary crossings cannot change. Test the union, including slits and
// even-odd cutouts in a KiCad fill, without a sampling pitch.
struct Gap { Vec2 point; bool one_sided; };
std::vector<Gap> gaps(Vec2 origin, Vec2 along, double length, double half, const Fills& fills,
                      bool find_copper = false) {
    const Vec2 normal{-along.y, along.x};
    auto project = [&](Vec2 p) { return Vec2{dot(p - origin, along), dot(p - origin, normal)}; };
    struct Edge { Vec2 a, d; std::size_t polygon; };
    std::vector<Edge> edges;
    std::vector<double> events{0, length};
    auto event = [&](double x) { if (x > 0 && x < length) events.push_back(x); };
    for (std::size_t k = 0; k < fills.size(); ++k) {
        const auto& pts = fills[k]->pts_um;
        Vec2 a = project(pts.back());
        for (auto pt : pts) {
            const Vec2 b = project(pt), d = b - a;
            if (std::max(a.x, b.x) > 0 && std::min(a.x, b.x) < length) {
                event(a.x);
                event(b.x);
                for (double y : {-half, 0.0, half}) {
                    if ((a.y < y) != (b.y < y)) event(a.x + (y - a.y) * d.x / d.y);
                }
                if (std::abs(d.x) > kZeroGap) edges.push_back({a, d, k});
            }
            a = b;
        }
    }
    for (const auto& e : edges) {
        for (const auto& f : edges) {
            if (f.polygon >= e.polygon) break;  // simple rings within one fill
            const double det = cross(e.d, f.d);
            if (det == 0) continue;
            const double t = cross(f.a - e.a, f.d) / det, u = cross(f.a - e.a, e.d) / det;
            if (t > 0 && t < 1 && u > 0 && u < 1) event(e.a.x + t * e.d.x);
        }
    }
    std::sort(events.begin(), events.end());
    std::vector<Gap> result;
    for (std::size_t i = 1; i < events.size(); ++i) {
        if (events[i] - events[i - 1] <= kZeroGap) continue;
        const double x = 0.5 * (events[i] + events[i - 1]);
        std::vector<std::pair<double, std::size_t>> cuts;
        for (const auto& e : edges) {
            const double t = (x - e.a.x) / e.d.x;
            if (t > 0 && t < 1) cuts.emplace_back(e.a.y + t * e.d.y, e.polygon);
        }
        std::sort(cuts.begin(), cuts.end());
        std::vector<bool> inside(fills.size());
        int count = 0;
        double previous = -half;
        const auto first = result.size();
        bool left = false, right = false;
        auto inspect = [&](double y) {
            if ((count != 0) == find_copper && y > previous + kZeroGap) {
                left |= previous < -kZeroGap;
                right |= y > kZeroGap;
                result.push_back({origin + along * x + normal * ((previous + y) * 0.5), false});
            }
            previous = y;
        };
        for (auto [y, k] : cuts) {
            inspect(std::clamp(y, -half, half));
            inside[k] = !inside[k];
            count += inside[k] ? 1 : -1;
        }
        inspect(half);
        for (auto k = first; k < result.size(); ++k) result[k].one_sided = left != right;
    }
    return result;
}

// Use the same intersection predicate to locate a witness within the box.
// An object's centre or first vertex can be far outside the forbidden area.
void check_box(const KiCadPcb& pcb, const Transform& frame, Box box, const std::string& layer,
               AntennaFeedReport& report) {
    auto region = [&](Box b) { return frame.apply(Shape::rect(b.x0, b.y0, b.x1, b.y1)); };
    const Shape area = region(box);
    auto check = [&](const std::string& net, const std::string& name, auto intersects) {
        if (!intersects(area)) return;
        Box b = box;
        for (int i = 0; i < 64; ++i) {
            Box low = b;
            if (i % 2 == 0) low.x1 = (b.x0 + b.x1) * 0.5;
            else low.y1 = (b.y0 + b.y1) * 0.5;
            if (intersects(region(low))) b = low;
            else if (i % 2 == 0) b.x0 = low.x1;
            else b.y0 = low.y1;
        }
        report.findings.push_back({AntennaIssue::ForbiddenCopper, layer, net, name,
                                   frame.apply(Vec2{b.x0, b.y0})});
    };
    auto solid = [&](const std::string& net, const std::string& name, const Shape& s) {
        check(net, name, [&](const Shape& r) { return dist_shape_shape(r, s) <= kZeroGap; });
    };
    for (const auto& fp : pcb.footprints)
        for (const auto& p : fp.pads)
            if (p.on_layer(layer)) solid(p.net_name, fp.reference + "." + p.pad_number, p.copper_shape_world());
    for (const auto& s : pcb.segments)
        if (s.layer == layer) solid(s.net_name, "track " + s.uuid,
                                    Shape::capsule(s.start_um, s.end_um, 0.5 * s.width_um));
    for (const auto& a : pcb.arcs)
        if (a.layer == layer) check(a.net_name, "arc " + a.uuid, [&](const Shape& r) {
            return a.distance_to_shape_um(r) <= 0.5 * a.width_um + kZeroGap;
        });
    for (const auto& v : pcb.vias)
        if (v.spans_layer(layer)) solid(v.net_name, "via " + v.uuid, Shape::circle(v.position_um, 0.5 * v.size_um));
    for (const auto& z : pcb.zones)
        if (!z.is_keepout) for (const auto& f : z.filled_polygons)
            if (f.layer == layer && f.pts_um.size() >= 3)
                solid(z.net_name, "fill " + z.uuid, Shape::polygon(f.pts_um));
}

struct Audit {
    const KiCadPcb& pcb;
    const AntennaFeedRequest& request;
    AntennaFeedReport& report;
    double scale;

    bool ground(const std::string& name) const {
        const auto& nets = request.ground_nets;
        return std::find(nets.begin(), nets.end(), name) != nets.end();
    }

    Fills references(const std::string& layer, bool required = true) const {
        Fills result;
        for (const auto& z : pcb.zones) {
            if (z.is_keepout || !ground(z.net_name)) continue;
            for (const auto& f : z.filled_polygons) {
                if (f.layer == layer && !f.is_island && f.pts_um.size() >= 3) result.push_back(&f);
            }
        }
        if (required && result.empty())
            report.incomplete.push_back(layer + ": no filled reference on the specified ground nets");
        return result;
    }

    void layout(const KiCadPad& pad, const KiCadFootprint& fp) const {
        const auto& rule = *request.rule;
        const Transform frame{pad.position_um, -fp.rotation_deg, fp.layer == "B.Cu"};
        const Vec2 x = rotate({frame.mirror_x ? -1.0 : 1.0, 0}, frame.rot_deg);
        const Vec2 y = rotate({0, 1}, frame.rot_deg);
        const auto& edge = *request.board_edge;
        const Vec2 a = edge.a_um - frame.offset, b = edge.b_um - frame.offset;
        if (std::abs(dot(a - b, y)) > kZeroGap || dot(a, x) * dot(b, x) > kZeroGap) {
            report.incomplete.push_back("board edge must span the pad and run along local X");
        } else {
            const double offset = dot(a, y);
            report.edge_y_um = offset;
            if (std::abs(offset - *rule.edge_y * scale) > rule.tolerance * scale + kZeroGap)
                report.findings.push_back({AntennaIssue::MountingOffset, "Edge.Cuts", pad.net_name,
                                           fp.reference, frame.offset + y * offset});
        }
        const auto layers = pcb.copper_layer_names();
        for (const auto& layer : layers) {
            if (std::none_of(rule.layers.begin(), rule.layers.end(), [&](const auto& r) { return r.layer == layer; }))
                report.incomplete.push_back(layer + ": missing layer rule (give empty regions if unrestricted)");
        }
        bool has_ground = false, has_keepout = false;
        for (const auto& spec : rule.layers) {
            const auto it = std::find(layers.begin(), layers.end(), spec.layer);
            if (it == layers.end()) {
                report.incomplete.push_back("unknown reference layout layer " + spec.layer);
                continue;
            }
            const auto& layer = frame.mirror_x ? layers[layers.size() - 1 - (it - layers.begin())] : *it;
            auto valid = [&](Box r) {
                if (finite({r.x0, r.y0}) && finite({r.x1, r.y1}) && r.x1 > r.x0 && r.y1 > r.y0) return true;
                report.incomplete.push_back(layer + ": invalid reference rectangle");
                return false;
            };
            for (auto r : spec.forbidden_copper) {
                if (!valid(r)) continue;
                has_keepout = true;
                check_box(pcb, frame, {scale * r.x0, scale * r.y0, scale * r.x1, scale * r.y1}, layer, report);
            }
            for (auto r : spec.required_ground) {
                if (!valid(r)) continue;
                has_ground = true;
                const Vec2 origin = frame.apply(Vec2{r.x0, (r.y0 + r.y1) * 0.5} * scale);
                for (auto gap : gaps(origin, x, scale * (r.x1 - r.x0), scale * (r.y1 - r.y0) * 0.5,
                                     references(layer)))
                    report.findings.push_back({AntennaIssue::GroundExtent, layer, {}, fp.reference, gap.point});
            }
        }
        if (!has_ground || !has_keepout)
            report.incomplete.push_back("ground extent and forbidden copper rules required");
    }

    void section(const KiCadSegment& s, bool uniform) const {
        ImpedanceLayerGeometry g;
        std::vector<std::string> missing;
        std::string reason;
        if (!extract_layer_impedance_geometry(pcb.stackup, s.layer, g, missing, reason)) {
            report.incomplete.push_back(s.layer + ": " + reason);
            return;
        }
        const double length = s.length_um();
        if (!(length > kZeroGap) || !std::isfinite(length)) {
            report.incomplete.push_back(s.net_name + ": invalid section length");
            return;
        }
        const Vec2 along = (s.end_um - s.start_um) * (1 / length);
        const double half = s.width_um * 0.5 + request.rule->return_margin * scale;
        for (const auto& layer : g.reference_layers) {
            for (auto gap : gaps(s.start_um, along, length, half, references(layer))) {
                uniform = false;
                report.findings.push_back({AntennaIssue::PlaneGap, layer, s.net_name, s.uuid, gap.point});
                if (gap.one_sided)
                    report.findings.push_back({AntennaIssue::OneSidedGround, layer, s.net_name, s.uuid, gap.point});
            }
        }
        // Nearby coplanar copper invalidates the bare microstrip assumption.
        // Check both sides over the full length, even if the plane is intact.
        const auto nearby = gaps(s.start_um, along, length, half, references(s.layer, false), true);
        for (auto hit : nearby) {
            if (hit.one_sided)
                report.findings.push_back({AntennaIssue::OneSidedGround, s.layer, s.net_name, s.uuid, hit.point});
        }
        if (!nearby.empty()) {
            report.incomplete.push_back(s.layer + ": coplanar ground within the return margin");
            return;
        }
        if (!uniform) return;
        if (g.topology != ImpedanceTopology::Microstrip) {
            report.incomplete.push_back(s.layer + ": section requires an outer microstrip");
            return;
        }
        solve_section(g, s, report);
    }

    // Walk from the specified launch. A common net name alone does not join
    // two pads. Stop at an ambiguous branch instead of picking a path by order.
    void leg(const KiCadPad& from, const KiCadPad& to) const {
        const auto& net = from.net_name;
        if (!named(net) || net != to.net_name || ground(net)) {
            report.incomplete.push_back("missing, mismatched or grounded feed net at " + from.pad_number);
            return;
        }
        struct Step { KiCadSegment s; const KiCadArc* arc; bool uniform = true; };
        std::vector<Step> remaining, path;
        for (const auto& s : pcb.segments) if (s.net_name == net) remaining.push_back({s, nullptr});
        for (const auto& a : pcb.arcs) if (a.net_name == net) remaining.push_back({a, &a});
        auto junction = [&](Vec2 p, const std::string& layer) {
            report.findings.push_back({AntennaIssue::Junction, layer, net, "feed", p});
            report.incomplete.push_back(net + ": branched feed or layer transition");
        };
        const auto start = from.copper_shape_world(), finish = to.copper_shape_world();
        for (;;) {
            auto choice = remaining.end();
            for (auto it = remaining.begin(); it != remaining.end(); ++it) {
                auto& s = it->s;
                auto touches = [&](Vec2 p) {
                    if (path.empty()) return from.on_layer(s.layer) && dist_point_shape(p, start) <= kZeroGap;
                    return path.back().s.layer == s.layer && norm(p - path.back().s.end_um) <= kZeroGap;
                };
                if (!touches(s.start_um)) {
                    if (!touches(s.end_um)) continue;
                    std::swap(s.start_um, s.end_um);
                }
                if (choice != remaining.end()) return junction(s.start_um, s.layer);
                choice = it;
            }
            if (choice == remaining.end() || !(choice->s.length_um() > kZeroGap) ||
                !(choice->s.width_um > 0 && std::isfinite(choice->s.width_um))) {
                report.incomplete.push_back(net + ": no continuous feed between named pads");
                return;
            }
            path.push_back(*choice);
            remaining.erase(choice);
            const auto& s = path.back().s;
            if (to.on_layer(s.layer) && dist_point_shape(s.end_um, finish) <= kZeroGap) break;
        }
        bool branched = false;
        for (std::size_t i = 0; i < path.size(); ++i) {
            auto& step = path[i];
            const auto& s = step.s;
            if (step.arc)
                report.findings.push_back({AntennaIssue::Bend, s.layer, net, s.uuid, step.arc->mid_um});
            if (i) {
                auto& prev = path[i - 1];
                const auto& p = prev.s;
                const Vec2 u = p.end_um - p.start_um, v = s.end_um - s.start_um;
                if (step.arc || prev.arc || dot(u, v) <= 0 || std::abs(cross(u, v)) > kZeroGap * norm(u)) {
                    prev.uniform = step.uniform = false;
                    if (!step.arc && !prev.arc)
                        report.findings.push_back({AntennaIssue::Bend, s.layer, net, s.uuid, s.start_um});
                }
                if (std::abs(p.width_um - s.width_um) > kZeroGap) {
                    prev.uniform = step.uniform = false;
                    report.findings.push_back({AntennaIssue::WidthChange, s.layer, net, s.uuid, s.start_um});
                }
            }
            // The centre of a short launch can still be in the terminal.
            const Vec2 middle = (s.start_um + s.end_um) * 0.5;
            if (dist_point_shape(middle, start) <= kZeroGap || dist_point_shape(middle, finish) <= kZeroGap)
                step.uniform = false;
            const Shape track = Shape::capsule(s.start_um, s.end_um, s.width_um * 0.5);
            auto contact = [&](const Shape& shape, Vec2 pos) {
                if (step.arc ? step.arc->distance_to_shape_um(shape) <= s.width_um * 0.5 + kZeroGap
                             : dist_shape_shape(track, shape) <= kZeroGap) {
                    branched = true;
                    junction(pos, s.layer);
                }
            };
            for (const auto& v : pcb.vias)
                if (v.net_name == net && v.spans_layer(s.layer))
                    contact(Shape::circle(v.position_um, v.size_um * 0.5), v.position_um);
            for (const auto* p : pcb.pads_on_net(net))
                if (p != &from && p != &to && p->on_layer(s.layer)) contact(p->copper_shape_world(), p->position_um);
            for (const auto& z : pcb.zones) {
                if (z.is_keepout || z.net_name != net) continue;
                for (const auto& f : z.filled_polygons)
                    if (f.layer == s.layer && f.pts_um.size() >= 3)
                        contact(Shape::polygon(f.pts_um), (s.start_um + s.end_um) * 0.5);
            }
            auto check_trace = [&](const Step& other) {
                const auto& r = other.s;
                if (r.layer != s.layer) return;
                Vec2 pos = dist_point_shape(r.start_um, track) < dist_point_shape(r.end_um, track)
                                     ? r.start_um : r.end_um;
                const Vec2 u = s.end_um - s.start_um, v = r.end_um - r.start_um;
                if (cross(u, v) != 0 && segments_intersect(s.start_um, s.end_um, r.start_um, r.end_um))
                    pos = s.start_um + u * (cross(r.start_um - s.start_um, v) / cross(u, v));
                if (other.arc) {
                    for (const auto& c : other.arc->chords(true))
                        contact(Shape::capsule(c.start_um, c.end_um, c.width_um * 0.5), c.start_um);
                } else contact(Shape::capsule(r.start_um, r.end_um, r.width_um * 0.5), pos);
            };
            for (const auto& other : remaining) check_trace(other);
            for (std::size_t j = 0; j + 1 < i; ++j) check_trace(path[j]);
        }
        if (!remaining.empty() && !branched) {
            report.incomplete.push_back(net + ": untraced copper on the feed net");
            branched = true;
        }
        for (const auto& step : path) {
            if (step.arc) {
                for (const auto& chord : step.arc->chords()) section(chord, false);
            } else section(step.s, !branched && step.uniform);
        }
    }

    const KiCadPad* pin(const AntennaPin& id) const {
        const auto* pad = pcb.find_pad(id.ref, id.number);
        if (pad && named(id.ref) && named(id.number)) {
            int matches = 0;
            for (const auto& fp : pcb.footprints)
                if (fp.reference == id.ref)
                    for (const auto& p : fp.pads) matches += p.pad_number == id.number;
            if (matches == 1) return pad;
            report.incomplete.push_back("ambiguous feed pad " + id.ref + "." + id.number);
            return nullptr;
        }
        report.incomplete.push_back("missing feed pad " + id.ref + "." + id.number);
        return nullptr;
    }

    void run() const {
        const auto* current = pin(request.antenna);
        if (!current) return;
        const auto& antenna = *pcb.find_footprint(request.antenna.ref);
        if ((antenna.layer != "F.Cu" && antenna.layer != "B.Cu") || !std::isfinite(antenna.rotation_deg) ||
            !finite(current->position_um)) {
            report.incomplete.push_back("antenna footprint needs a valid side, rotation and pad location");
            return;
        }
        layout(*current, antenna);
        for (const auto& m : request.matching) {
            const auto* in = pin({m.ref, m.in});
            const auto* out = pin({m.ref, m.out});
            if (!in || !out) return;
            const auto* fp = pcb.find_footprint(m.ref);
            if (fp->dnp || fp->pads.size() != 2 || in == out || in->net_name == out->net_name) {
                report.incomplete.push_back(m.ref + ": expected a fitted two-pad series matching part");
                return;
            }
            leg(*current, *in);
            current = out;
        }
        if (const auto* end = pin(request.radio)) leg(*current, *end);
    }
};
}  // namespace

AntennaFeedReport audit_antenna_feed(const KiCadPcb& pcb, const AntennaFeedRequest& request) {
    AntennaFeedReport report;
    if (!request.rule || !named(request.rule->source) || !named(request.rule->revision) ||
        (request.rule->units != "um" && request.rule->units != "mm")) {
        report.incomplete.push_back("local data sheet rule, revision and units (mm or um) required");
        return report;
    }
    const auto& rule = *request.rule;
    report.source = rule.source;
    report.revision = rule.revision;
    if (!rule.edge_y || !std::isfinite(*rule.edge_y) || !std::isfinite(rule.tolerance) || rule.tolerance < 0 ||
        !(std::isfinite(rule.return_margin) && rule.return_margin > 0))
        report.incomplete.push_back("mounting offset, tolerance and positive return margin required");
    if (!request.board_edge || !finite(request.board_edge->a_um) || !finite(request.board_edge->b_um) ||
        norm(request.board_edge->a_um - request.board_edge->b_um) <= kZeroGap)
        report.incomplete.push_back("explicit board edge required");
    if (request.ground_nets.empty() || !std::all_of(request.ground_nets.begin(), request.ground_nets.end(), named))
        report.incomplete.push_back("explicit ground nets required");
    if (!report.incomplete.empty()) return report;
    for (const auto& via : pcb.vias)
        if (via.span_layers.empty()) report.incomplete.push_back("missing via span " + via.uuid);
    for (const auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        if (z.filled_polygons.empty()) report.incomplete.push_back("missing zone fill " + z.uuid);
        for (const auto& fill : z.filled_polygons)
            if (fill.pts_um.size() < 3 || !named(fill.layer))
                report.incomplete.push_back("incomplete filled polygon " + z.uuid);
    }
    Audit{pcb, request, report, rule.units == "mm" ? 1000.0 : 1.0}.run();
    if (report.sections.empty()) report.incomplete.push_back("no uniform feed section with a continuous reference");
    return report;
}

}  // namespace kr

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cam_compare_aoi_audit.hpp"

#include "aperture_check.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr::factory {
namespace {
void check(bool ok, const char* reason = "Invalid artwork or inspection geometry") {
    if (!ok) throw std::invalid_argument(reason);
}
bool finite(Vec2 p) { return std::abs(p.x) < 1e9 && std::abs(p.y) < 1e9; }
bool dimension(double d) { return d >= 0 && d < 1e9; }
bool same(Vec2 a, Vec2 b) { return norm(a - b) <= kZeroGap; }
using Kind = Shape::Kind;

bool rectangle(const Shape& s) {
    if (s.kind != Kind::Polygon || s.pts.size() != 4) return false;
    const auto box = s.bbox();
    if (box.x0 >= box.x1 || box.y0 >= box.y1) return false;
    const auto rect = Shape::rect(box.x0, box.y0, box.x1, box.y1);
    for (std::size_t i = 0; i < 4; ++i) {
        const auto a = s.pts[i], b = s.pts[(i + 1) % 4];
        if ((a.x == b.x) == (a.y == b.y) || same(a, s.pts[(i + 2) % 4]) ||
            std::none_of(rect.pts.begin(), rect.pts.end(), [&](Vec2 p) { return same(p, a); })) return false;
    }
    return true;
}

void validate(const Artwork& artwork) {
    std::map<std::string, const Feature*> barrels;
    for (const auto& [id, f] : artwork) {
        const auto& s = f.copper;
        check(!id.empty() && !f.net.empty() && !f.layer.empty() && s.holes.empty() &&
              dimension(f.drill_um) && finite(f.drill_offset) && (!f.rectangular_flash || rectangle(s)) &&
              (!f.max_width_shift_um || (dimension(*f.max_width_shift_um) && s.kind == Kind::Capsule)));
        if (s.kind == Kind::Polygon) {
            check(s.pts.size() >= 3 && std::all_of(s.pts.begin(), s.pts.end(), finite));
        } else {
            check(finite(s.a) && finite(s.b) && dimension(s.r) && s.r > 0);
        }
        if (f.drill_um > 0) {
            check(s.kind == Kind::Circle);
            if (!f.barrel.empty()) {
                const auto& other = *barrels.emplace(f.barrel, &f).first->second;
                check(same(other.copper.a + other.drill_offset, s.a + f.drill_offset) &&
                      other.drill_um == f.drill_um);
            }
        } else check(f.barrel.empty() && same(f.drill_offset, {}));
    }
}

bool same_art(const Shape& a, const Shape& b) {
    if (a.kind != b.kind) return false;
    if (a.kind == Kind::Circle) return same(a.a, b.a);
    if (a.kind == Kind::Capsule)
        return (same(a.a, b.a) && same(a.b, b.b)) || (same(a.a, b.b) && same(a.b, b.a));
    // A region may start at any vertex and either winding is legal.
    const auto n = a.pts.size();
    if (n != b.pts.size()) return false;
    for (std::size_t i = 0; i < n; ++i) {
        bool forward = true, reverse = true;
        for (std::size_t j = 0; j < n && (forward || reverse); ++j) {
            forward &= same(a.pts[j], b.pts[(i + j) % n]);
            reverse &= same(a.pts[j], b.pts[(i + n - j) % n]);
        }
        if (forward || reverse) return true;
    }
    return false;
}

double width_change(const Feature& f, const Feature& g) {
    if (!f.rectangular_flash) return 2 * (g.copper.r - f.copper.r);
    const auto a = f.copper.bbox(), b = g.copper.bbox();
    return (b.x1 - b.x0) - (a.x1 - a.x0);
}

bool same_layout(const Feature& f, const Feature& g) {
    if (f.rectangular_flash != g.rectangular_flash) return false;
    if (!f.rectangular_flash) return same_art(f.copper, g.copper);
    const auto a = f.copper.bbox().inflated(width_change(f, g) / 2), b = g.copper.bbox();
    return same({a.x0, a.y0}, {b.x0, b.y0}) && same({a.x1, a.y1}, {b.x1, b.y1});
}

double median(std::vector<double>& values) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    return (values[(values.size() - 1) / 2] + values[values.size() / 2]) / 2;
}

bool in_bore(const Shape& s, const Feature& pad) {
    if (!pad.drill_um) return false;
    const Vec2 c = pad.copper.a + pad.drill_offset;
    const auto inside = [&](Vec2 p) { return norm(p - c) + s.r <= pad.drill_um / 2; };
    if (s.kind == Kind::Polygon) return std::all_of(s.pts.begin(), s.pts.end(), inside);
    return inside(s.a) && (s.kind == Kind::Circle || inside(s.b));
}

bool touches(const Feature& a, const Feature& b) {
    return a.layer == b.layer && shapes_connect(a.copper, b.copper) &&
           !in_bore(a.copper, b) && !in_bore(b.copper, a);
}

// Compare connected components, so losing a redundant contact is not an open.
struct Connectivity {
    std::map<std::string, std::string> parent;
    std::set<std::pair<std::string, std::string>> shorts;
    std::vector<Delta> slivers;

    std::string root(std::string id) {
        while (parent.at(id) != id) {
            parent.at(id) = parent.at(parent.at(id));
            id = parent.at(id);
        }
        return id;
    }
    explicit Connectivity(const Artwork& art, double clearance = 0, const Artwork* design = nullptr) {
        using It = Artwork::const_iterator;
        struct Entry {
            It feature;
            Box box;
        };
        // A changed return label cannot merge two design nets.
        auto different = [&](It a, It b) {
            return a->second.net != b->second.net ||
                   (design && design->contains(a->first) && design->contains(b->first) &&
                    design->at(a->first).net != design->at(b->first).net);
        };
        auto connect = [&](It a, It b) {
            if (different(a, b)) shorts.emplace(std::minmax(a->first, b->first));
            else parent[root(a->first)] = root(b->first);
        };
        // Join plated barrels first. For planar contacts only visit overlapping
        // boxes on the same layer, then test the actual copper at each candidate.
        std::map<std::string, It> barrels;
        std::map<std::string, std::vector<Entry>> layers;
        for (auto i = art.begin(); i != art.end(); ++i) {
            parent[i->first] = i->first;
            const auto& f = i->second;
            if (!f.barrel.empty()) {
                auto [it, fresh] = barrels.emplace(f.barrel, i);
                if (!fresh) connect(i, it->second);
            }
            layers[f.layer].push_back({i, f.copper.bbox().inflated(kZeroGap + clearance)});
        }
        for (auto& [_, layer] : layers) {
            std::stable_sort(layer.begin(), layer.end(), [](const Entry& a, const Entry& b) {
                return a.box.x0 < b.box.x0;
            });
            for (auto a = layer.begin(); a != layer.end(); ++a) {
                for (auto b = a + 1; b != layer.end() && b->box.x0 <= a->box.x1; ++b) {
                    if (b->box.y0 > a->box.y1 || a->box.y0 > b->box.y1) continue;
                    const auto& f = a->feature->second;
                    const auto& g = b->feature->second;
                    if (touches(f, g)) connect(a->feature, b->feature);
                    else if (clearance > 0 && different(a->feature, b->feature)) {
                        const double gap = dist_shape_shape(f.copper, g.copper);
                        if (gap == 0) connect(a->feature, b->feature);
                        else if (gap < clearance)
                            slivers.push_back({DeltaKind::Sliver, a->feature->first, b->feature->first, gap, clearance});
                    }
                }
            }
        }
    }
};
} // namespace

bool Comparison::pass() const {
    return std::all_of(deltas.begin(), deltas.end(), [](const Delta& d) { return d.benign(); });
}

Comparison compare_cam(const Artwork& design, const Artwork& returned, const Process& process) {
    check(!design.empty() && dimension(process.max_etch_um) && dimension(process.max_drill_resize_um) &&
          dimension(process.residual_um) && dimension(process.min_ring_um) && process.min_ring_um > 0 &&
          dimension(process.min_clearance_um) && process.min_clearance_um > 0, "Missing or invalid CAM process limits");
    validate(design);
    validate(returned);
    std::set<std::string> layers, returned_layers, tracks;
    for (const auto& [_, f] : design) {
        layers.insert(f.layer);
        if (f.copper.kind == Kind::Capsule) tracks.insert(f.net);
    }
    for (const auto& [_, g] : returned) returned_layers.insert(g.layer);
    check(layers == returned_layers, "Copper layers do not match");
    for (const auto& [net, limit] : process.max_width_shift_um) check(tracks.contains(net) && dimension(limit));
    Comparison report;
    std::vector<double> widths, flashes, drills;
    for (const auto& [id, f] : design) {
        if (!returned.contains(id)) continue;
        const auto& g = returned.at(id);
        if (f.layer != g.layer || f.net != g.net || !same_layout(f, g)) continue;
        if (f.copper.kind != Kind::Polygon || f.rectangular_flash)
            (f.copper.kind == Kind::Capsule ? widths : flashes).push_back(width_change(f, g));
        if (f.drill_um && g.drill_um) drills.push_back(g.drill_um - f.drill_um);
    }
    report.etch_um = median(widths);
    report.flash_um = median(flashes);
    report.drill_resize_um = median(drills);
    using D = DeltaKind;
    auto add = [&](D kind, const std::string& id, double value = 0, double limit = 0) {
        report.deltas.push_back({kind, id, {}, value, limit});
    };
    for (const auto& [id, g] : returned) {
        if (g.drill_um) {
            const double ring = g.copper.r - g.drill_um / 2 - norm(g.drill_offset);
            if (ring <= 0 || ring < process.min_ring_um) add(D::Ring, id, ring, process.min_ring_um);
        }
        if (!design.contains(id)) {
            add(D::Added, id);
            continue;
        }
        const auto& f = design.at(id);
        if (f.net != g.net || f.layer != g.layer || f.barrel != g.barrel) add(D::Reassigned, id);
        if (!same_layout(f, g) || !same(f.drill_offset, g.drill_offset)) add(D::Geometry, id);
        if ((f.copper.kind == g.copper.kind && f.copper.kind != Kind::Polygon) ||
            (f.rectangular_flash && g.rectangular_flash)) {
            const double w = width_change(f, g);
            const double shift = f.copper.kind == Kind::Capsule ? report.etch_um : report.flash_um;
            const bool uniform = std::abs(w - shift) <= process.residual_um &&
                                 std::abs(w) <= process.max_etch_um;
            if (w || !uniform) add(uniform ? D::Etch : D::UnexpectedWidth, id, w, process.max_etch_um);
            auto budget = f.max_width_shift_um;
            if (f.copper.kind == Kind::Capsule && process.max_width_shift_um.contains(f.net)) {
                const double net_limit = process.max_width_shift_um.at(f.net);
                budget = std::min(net_limit, budget.value_or(net_limit));
            }
            if (budget && std::abs(w) > *budget) add(D::ImpedanceWidth, id, w, *budget);
        }
        const double d = g.drill_um - f.drill_um;
        if (f.drill_um || g.drill_um) {
            const bool plating = f.drill_um && g.drill_um && std::abs(d) <= process.max_drill_resize_um &&
                                 std::abs(d - report.drill_resize_um) <= process.residual_um;
            if (d || !plating) add(plating ? D::Plating : D::UnexpectedDrill, id, d, process.max_drill_resize_um);
        }
    }
    Connectivity before(design), after(returned, process.min_clearance_um, &design);
    std::map<std::string, std::string> witness;
    std::map<std::string, std::size_t> survivors;
    for (const auto& [id, _] : design)
        if (returned.contains(id)) ++survivors[before.root(id)];
    for (const auto& [id, f] : design) {
        if (!returned.contains(id)) {
            add(D::Removed, id);
            // A lost path can leave fewer than two objects for a group comparison.
            if (f.copper.kind == Kind::Capsule && survivors[before.root(id)] < 2) add(D::Open, id);
            continue;
        }
        const auto& first = witness.emplace(before.root(id), id).first->second;
        if (after.root(id) != after.root(first)) report.deltas.push_back({D::Open, first, id});
    }
    for (const auto& pair : after.shorts) report.deltas.push_back({D::Short, pair.first, pair.second});
    report.deltas.insert(report.deltas.end(), after.slivers.begin(), after.slivers.end());
    for (const auto& delta : report.deltas) {
        for (const auto* id : {&delta.id, &delta.related}) {
            if (design.contains(*id)) report.original.try_emplace(*id, design.at(*id));
            if (returned.contains(*id)) report.returned.try_emplace(*id, returned.at(*id));
        }
    }
    return report;
}

namespace {

std::ostringstream stream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10) << std::boolalpha;
    return out;
}

// Match centre lines and flash centres exactly. Ignore tool numbers and plot order.
std::string location(const std::string& layer, Vec2 a, Vec2 b) {
    auto out = stream();
    out << layer << '/' << a.x << ',' << a.y << '/' << b.x << ',' << b.y;
    return out.str();
}

Artwork read_cam(const CamFiles& files, const Artwork* design, double clearance) {
    check(!files.copper.empty() && files.copper.size() <= 256);
    const int count = static_cast<int>(files.copper.size());
    InputBudget budget;
    Artwork art;
    std::set<int> seen;
    for (const auto& text : files.copper) {
        detail::check_plot_commands(text, budget);
        const auto layer = parse_gerber_layer(text, "copper", budget, false, true);
        const int n = layer.copper_index;
        check(layer.role == GerberFileRole::Copper && n >= 0 && n < count && seen.insert(n).second &&
              !layer.file_polarity_negative && layer.warnings.empty() && !layer.ops.empty() &&
              text.find("TF.FileFunction,") == text.rfind("TF.FileFunction,"), "Invalid copper layer or polarity");
        const auto& function = layer.file_attributes.at(".FileFunction");
        const auto name = std::string("L") + std::to_string(n + 1);
        const auto prefix = "Copper," + name;
        const auto face = prefix + (n == 0 ? ",Top" : n == count - 1 ? ",Bot" : ",Inr");
        check(function == prefix || function == face || function.starts_with(face + ","),
              "Layer number and face disagree");
        for (const auto& op : layer.ops) {
            auto s = op.shape;
            const bool rect = op.is_flash && rectangle(s);
            check(op.polarity == GerberPolarity::Dark && !op.is_region && !op.is_arc && s.holes.empty() &&
                  (op.is_flash ? s.kind == Kind::Circle || rect : s.kind == Kind::Capsule),
                  "Unsupported copper operation");
            if (std::tie(s.a.x, s.a.y) > std::tie(s.b.x, s.b.y)) std::swap(s.a, s.b);
            const auto id = op.is_flash ? location(name, op.anchor_um, op.anchor_um) : location(name, s.a, s.b);
            auto net = op.net_attr;
            if (design && net.empty()) {
                // An unmatched return has no authority to claim a design net.
                net = design->contains(id) ? design->at(id).net : "unassigned/" + id;
            }
            check(!net.empty() && net != "N/C", "Missing copper net");
            check(art.emplace(id, Feature{net, name, s, 0, {}, {}, {}, rect}).second,
                  "Ambiguous copper feature");
        }
    }

    std::vector<Feature*> copper;
    for (auto& [_, f] : art) copper.push_back(&f);
    detail::GerberBoxIndex index(copper.size(), [&](auto i) { return copper[i]->copper.bbox(); });
    for (const auto& text : files.drills) {
        detail::check_drill_commands(text, budget);
        const auto data = parse_excellon_drill(text, "drill", budget);
        check(data.warnings.empty() && !data.holes.empty() && data.cuts.empty());
        for (const auto& hit : data.holes) {
            check(!hit.is_slot && hit.plating == GerberDrillPlating::Plated && hit.span_from >= 0 &&
                  hit.span_from <= hit.span_to && hit.span_to < count, "Invalid drill type or layer span");
            const auto span = std::to_string(hit.span_from) + "-" + std::to_string(hit.span_to);
            const auto barrel = location(span, hit.start_um, hit.start_um);
            const auto bore = hit.shape();
            const auto near = index.query(bore.bbox(), clearance);
            for (int n = hit.span_from; n <= hit.span_to; ++n) {
                const auto name = std::string("L") + std::to_string(n + 1);
                Feature* pad = nullptr;
                bool isolated = true;
                for (auto i : near) {
                    auto& f = *copper[i];
                    if (f.layer != name) continue;
                    if (dist_shape_shape(f.copper, bore) < clearance) isolated = false;
                    if (f.copper.kind != Kind::Circle || !point_in_shape(hit.start_um, f.copper)) continue;
                    check(!pad && !f.drill_um, "Ambiguous drill land");
                    pad = &f;
                }
                // Do not certify a barrel beside unresolved inner copper.
                if (!pad && n != hit.span_from && n != hit.span_to && isolated) continue;
                check(pad && (hit.net_attr.empty() || hit.net_attr == pad->net), "Unresolved drill land");
                pad->drill_um = hit.diameter_um;
                pad->drill_offset = hit.start_um - pad->copper.a;
                pad->barrel = barrel;
            }
        }
    }
    return art;
}

} // namespace

Comparison compare_cam_files(const CamFiles& design, const CamFiles& returned, const Process& process) {
    check(dimension(process.min_clearance_um) && design.copper.size() == returned.copper.size());
    const auto original = read_cam(design, nullptr, process.min_clearance_um);
    return compare_cam(original, read_cam(returned, &original, process.min_clearance_um), process);
}

namespace {
constexpr double rad = std::numbers::pi / 180;
using Vector = std::array<double, 3>;

Vector direction(const Station& s, unsigned i) {
    const double a = std::remainder(s.azimuth_deg, 360.) * rad, e = s.elevation_deg * rad;
    const double t = (i ? s.half_angle_deg : 0) * rad;
    const double phi = i ? 2 * std::numbers::pi * (i - 1) / s.rim_rays : 0;
    // Rotate the ray in a basis of station axis, tangent in azimuth, tangent in elevation.
    const double forward = std::cos(t) * std::cos(e) - std::sin(t) * std::sin(phi) * std::sin(e);
    const double side = std::sin(t) * std::cos(phi);
    Vector d{forward * std::cos(a) - side * std::sin(a), forward * std::sin(a) + side * std::cos(a),
             std::cos(t) * std::sin(e) + std::sin(t) * std::sin(phi) * std::cos(e)};
    for (auto& x : d) if (std::abs(x) < 1e-15) x = 0;
    return d;
}

// Clip each ray against the local body and its two Z planes.
void cast(Access& row, const Station& s, unsigned i, const std::vector<Body>& bodies) {
    const auto& f = row.joint;
    const Vector d = direction(s, i);
    const Vec2 xy{d[0], d[1]};
    const double horizontal = norm(xy);
    Ray ray{s.id, s.modality, i, std::atan2(d[1], d[0]) / rad, std::atan2(d[2], horizontal) / rad};
    const auto first = row.intersections.size();
    for (const auto& b : bodies) {
        if (b.bottom != f.bottom) continue;
        const auto& box = b.bounds;
        const Vec2 centre{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
        const Vec2 p = rotate(f.position - centre, -b.rotation_deg);
        const Vec2 v = rotate(xy, -b.rotation_deg);
        double enter = 0, exit = std::numeric_limits<double>::infinity();
        auto clip = [&](double pos, double velocity, double lo, double hi) {
            if (velocity == 0) return lo - kZeroGap <= pos && pos <= hi + kZeroGap;
            const double a = (lo - pos) / velocity, z = (hi - pos) / velocity;
            enter = std::max(enter, std::min(a, z));
            exit = std::min(exit, std::max(a, z));
            return exit + kZeroGap >= enter;
        };
        const double x = (box.x1 - box.x0) / 2, y = (box.y1 - box.y0) / 2;
        if (b.cylinder) {
            if (horizontal == 0) {
                if (norm(p) > x + kZeroGap) continue;
            } else {
                const double offset = std::abs(cross(p, v)) / horizontal;
                if (offset > x + kZeroGap) continue;
                const double half = std::sqrt(std::max(0., (x - offset) * (x + offset)));
                if (!clip(dot(p, v) / horizontal, horizontal, -half, half)) continue;
            }
        } else if (!clip(p.x, v.x, -x, x) || !clip(p.y, v.y, -y, y)) continue;
        const double near_xy = enter * horizontal;
        if (!clip(f.z_um, d[2], b.base_um, b.top_um) || exit <= 0) continue;
        const bool opaque = s.modality == Modality::Optical || b.xray_opaque;
        row.intersections.push_back({s.id, b.ref, i, ray.elevation_deg, std::atan2(b.top_um - f.z_um, near_xy) / rad,
                                     enter, b.top_um - b.base_um, f.position + xy * enter, f.z_um + d[2] * enter, opaque});
    }
    auto begin = row.intersections.begin() + static_cast<std::ptrdiff_t>(first);
    const auto end = row.intersections.end();
    std::sort(begin, end, [](const Shadow& a, const Shadow& b) {
        return std::tie(a.distance_um, a.blocker, a.height_um, a.horizon_deg, a.opaque) <
               std::tie(b.distance_um, b.blocker, b.height_um, b.horizon_deg, b.opaque);
    });
    if (const auto hit = std::find_if(begin, end, [](const Shadow& h) { return h.opaque; }); hit != end) {
        row.blocked.push_back(*hit);
        ray.blocked = true;
    }
    ray.overlap = s.modality == Modality::Xray && begin != end;
    ray.attenuation_risk = ray.overlap;
    row.rays.push_back(ray);
}
} // namespace

std::vector<Access> inspect(const std::vector<Fillet>& joints, const std::vector<Body>& bodies,
                            const std::vector<Station>& stations) {
    std::map<std::string, const Station*> ordered;
    check(!joints.empty() && !stations.empty(), "Missing joints or viewing cones");
    for (const auto& s : stations) {
        check(!s.id.empty() && ordered.emplace(s.id, &s).second && std::isfinite(s.azimuth_deg) &&
              s.elevation_deg > s.half_angle_deg && s.elevation_deg <= 90 && s.half_angle_deg >= 0 &&
              (s.half_angle_deg == 0 ? s.rim_rays == 0 : s.rim_rays >= 3) && s.rim_rays <= 4096,
              "Invalid or duplicate viewing cone");
    }
    for (const auto& b : bodies)
        check(!b.ref.empty() && finite({b.bounds.x0, b.bounds.y0}) && finite({b.bounds.x1, b.bounds.y1}) &&
              b.bounds.x0 < b.bounds.x1 && b.bounds.y0 < b.bounds.y1 && dimension(b.base_um) &&
              dimension(b.top_um) && b.top_um > b.base_um && std::isfinite(b.rotation_deg) &&
              (!b.cylinder || b.bounds.x1 - b.bounds.x0 == b.bounds.y1 - b.bounds.y0),
              "Missing or invalid body dimensions");
    std::vector<Access> result;
    for (const auto& f : joints) {
        check(!f.ref.empty() && !f.pin.empty() && finite(f.position) && dimension(f.z_um));
        auto& row = result.emplace_back();
        row.joint = f;
        for (const auto& [_, s] : ordered) {
            if (s->bottom != f.bottom) continue;
            for (unsigned i = 0; i <= s->rim_rays; ++i) cast(row, *s, i, bodies);
        }
        check(!row.rays.empty(), "Missing viewing cone on this board face");
        row.visibility = double(row.rays.size() - row.blocked.size()) / row.rays.size();
    }
    return result;
}

namespace {
using detail::plot_json_string;

template<class Range, class Write>
void array(std::ostream& out, const Range& values, Write write) {
    out << '[';
    bool first = true;
    for (const auto& v : values) {
        if (!first) out << ',';
        first = false;
        write(v);
    }
    out << ']';
}

void point(std::ostream& out, Vec2 p) { out << '[' << p.x << ',' << p.y << ']'; }

void objects(std::ostream& out, const Artwork& art) {
    array(out, art, [&](const auto& item) {
        const auto& f = item.second;
        const auto& s = f.copper;
        out << R"({"id":)" << plot_json_string(item.first) << R"(,"layer":)" << plot_json_string(f.layer)
            << R"(,"net":)" << plot_json_string(f.net) << R"(,"barrel":)" << plot_json_string(f.barrel)
            << R"(,"drill_um":)" << f.drill_um << R"(,"offset_um":)";
        point(out, f.drill_offset);
        if (s.kind == Kind::Polygon) {
            out << R"(,"polygon_um":)";
            array(out, s.pts, [&](Vec2 p) { point(out, p); });
        } else {
            out << R"(,"width_um":)" << 2 * s.r << R"(,"a_um":)";
            point(out, s.a);
            if (s.kind == Kind::Capsule) {
                out << R"(,"b_um":)";
                point(out, s.b);
            }
        }
        out << '}';
    });
}
} // namespace

std::string cam_json(const Comparison& report) {
    auto out = stream();
    out << R"({"pass":)" << report.pass() << R"(,"etch_um":)" << report.etch_um
        << R"(,"flash_um":)" << report.flash_um << R"(,"drill_resize_um":)" << report.drill_resize_um
        << R"(,"deltas":)";
    array(out, report.deltas, [&](const Delta& d) {
        constexpr const char* names[] = {"etch", "plating", "unexpected_width", "unexpected_drill",
            "impedance_width", "ring", "open", "short", "added", "removed", "geometry", "reassigned", "sliver"};
        out << R"({"kind":)" << plot_json_string(names[static_cast<unsigned>(d.kind)])
            << R"(,"id":)" << plot_json_string(d.id) << R"(,"related":)" << plot_json_string(d.related)
            << R"(,"value_um":)" << d.value_um << R"(,"limit_um":)" << d.limit_um << '}';
    });
    out << R"(,"original":)";
    objects(out, report.original);
    out << R"(,"returned":)";
    objects(out, report.returned);
    out << '}';
    return out.str();
}

std::string inspection_json(const std::vector<Access>& rows) {
    auto out = stream();
    std::vector<const Access*> sorted;
    for (const auto& row : rows) sorted.push_back(&row);
    auto key = [](const Fillet& f) {
        return std::tie(f.bottom, f.ref, f.pin, f.mount, f.position.x, f.position.y, f.z_um);
    };
    std::sort(sorted.begin(), sorted.end(), [&](auto a, auto b) { return key(a->joint) < key(b->joint); });
    out << R"({"joints":)";
    array(out, sorted, [&](const Access* row) {
        const auto& f = row->joint;
        out << R"({"ref":)" << plot_json_string(f.ref) << R"(,"pin":)" << plot_json_string(f.pin)
            << R"(,"mount":)" << (f.mount == Mount::Surface ? R"("SMD")" : R"("THT")")
            << R"(,"bottom":)" << f.bottom << R"(,"position_um":)";
        point(out, f.position);
        out << R"(,"z_um":)" << f.z_um << R"(,"visibility":)" << row->visibility
            << R"(,"shadowed":)" << (row->visibility == 0) << R"(,"rays":)";
        array(out, row->rays, [&](const Ray& r) {
            out << R"({"station":)" << plot_json_string(r.station) << R"(,"index":)" << r.index
                << R"(,"method":)" << (r.modality == Modality::Optical ? R"("AOI")" : R"("AXI")")
                << R"(,"azimuth_deg":)" << r.azimuth_deg << R"(,"elevation_deg":)" << r.elevation_deg
                << R"(,"blocked":)" << r.blocked << R"(,"overlap":)" << r.overlap
                << R"(,"attenuation_risk":)" << r.attenuation_risk << '}';
        });
        out << R"(,"intersections":)";
        array(out, row->intersections, [&](const Shadow& h) {
            out << R"({"station":)" << plot_json_string(h.station) << R"(,"index":)" << h.ray
                << R"(,"ref":)" << plot_json_string(h.blocker) << R"(,"height_um":)" << h.height_um
                << R"(,"distance_um":)" << h.distance_um << R"(,"clearance_deg":)" << h.horizon_deg
                << R"(,"entry_z_um":)" << h.entry_z_um << R"(,"opaque":)" << h.opaque << R"(,"entry_um":)";
            point(out, h.entry_um);
            out << '}';
        });
        out << '}';
    });
    out << '}';
    return out.str();
}

} // namespace kr::factory

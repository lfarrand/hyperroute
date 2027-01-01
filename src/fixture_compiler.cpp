// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/fixture_compiler.hpp"

#include "gui_runner.hpp"
#include "kr/bus_router.hpp"
#include "kr/copper_connected.hpp"
#include "kr/package_micromech_fem.hpp"
#include "kr/place_route_loop.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>

namespace kr {
namespace {
namespace fs = std::filesystem;

void check(bool ok, const std::string& why) {
    if (!ok) throw std::invalid_argument(why);
}

struct Body {
    Box box;
    std::string ref;
    bool mlcc;
};

struct Dut {
    EnclosureBoardBindings board;
    std::vector<Body> bodies;
    std::vector<FixtureContact> contacts;
    double gap = 4, head = 5;
    bool flip = false;

    bool clear(Vec2 p, double radius) const {
        if (!board.bounds.inflated(-radius - .3).contains(p)) return false;
        for (auto& h : board.mounting_holes)
            if (norm(p - Vec2{h.x, h.y}) <= radius + h.drill / 2 + .6) return false;
        return true;
    }
    bool finger(Vec2 p, double radius) const {
        // Keep both faces clear. This also protects parts below the contact patch.
        if (!clear(p, radius)) return false;
        for (auto& b : bodies)
            if (b.box.inflated(radius + .25).contains(p)) return false;
        return true;
    }
};

Dut inspect(const KiCadPcb& pcb, const FixtureOptions& o) {
    check(o.divisions >= 6 && o.divisions <= 32 && o.max_fingers >= 4 && o.max_fingers <= 64 && o.threads >= 1 &&
              o.threads <= 64 && o.young_mpa >= 100 && o.young_mpa <= 500000 && o.poisson > 0 && o.poisson < .5 &&
              o.spring_n_mm > 0 && o.spring_n_mm <= 20 && o.travel_mm > 0 && o.travel_mm <= 10 &&
              o.min_force_n > 0 && o.min_force_n <= o.spring_n_mm * o.travel_mm && o.finger_radius_mm >= .5 &&
              o.finger_radius_mm <= 3 && o.plate_mm >= 2 && o.plate_mm <= 20,
          "Invalid fixture dimensions, mesh or spring data.");
    Dut d;
    auto& b = d.board;
    b = enclosure_board_bindings(pcb);
    auto placement = extract_placement_board(pcb);
    check(b.outline.size() == 4 && placement.outlines.size() == 1 && placement.cutouts.empty() && b.width >= 15 &&
              b.width <= 300 && b.depth >= 15 && b.depth <= 300 && pcb.stackup.board_thickness_um &&
              b.thickness >= .2 && b.thickness <= 5,
          "Give one rectangular board and its thickness.");
    double area = 0;
    for (size_t i = 0; i < b.outline.size(); ++i) {
        auto p = b.outline[i], q = b.outline[(i + 1) % b.outline.size()];
        check(p.x == q.x || p.y == q.y, "Use a rectangular board.");
        area += cross(p, q);
    }
    check(std::abs(std::abs(area) / 2 - b.width * b.depth) < 1e-6, "Invalid rectangle.");
    check(b.mounting_holes.size() >= 2, "Give at least two tooling holes.");
    std::set<std::string> mounts, refs;
    for (auto& h : b.mounting_holes) {
        check(b.bounds.inflated(-h.drill / 2).contains({h.x, h.y}), "Tooling hole outside the board.");
        mounts.insert(h.ref);
    }
    for (auto& fp : pcb.footprints) {
        auto& ref = fp.reference;
        auto& source = pcb.root.items.at(fp.top_level_index);
        bool marked = false;
        for (auto pad : source.find_all("pad")) {
            auto property = pad->find("property");
            if (property && property->atom_at(1) == "pad_prop_testpoint") marked = true;
        }
        check(!ref.empty() && refs.insert(ref).second && ref.find_first_of("\t\r\n") == std::string::npos,
              "Give each footprint a unique reference.");
        if (mounts.contains(ref)) {
            check(fp.pads.size() == 1 && fp.pads.front().pad_type == "np_thru_hole" &&
                      !fp.pads.front().drill_is_oval,
                  "Use separate round tooling holes.");
            continue;
        }
        if (marked || ref.starts_with("TP") || fp.library_id.starts_with("HyperRoute_TestPoint")) {
            auto part = placement.find_part(ref);
            check(fp.pads.size() == 1 && part && !part->fields.contains("EnclosureBody") &&
                      !part->fields.contains("Height") && !source.find("model"),
                  "Use a bare single-pad test point.");
            auto& p = fp.pads.front();
            bool front = p.on_layer("F.Cu");
            check(front != p.on_layer("B.Cu") && p.pad_type == "smd" && !p.net_name.empty() &&
                      p.net_name.find_first_of("\t\r\n") == std::string::npos &&
                      (p.pad_shape == "circle" || p.pad_shape == "rect") &&
                      std::min(p.size_um.x, p.size_um.y) >= 600 && (d.contacts.empty() || d.flip == front),
                  "Use exposed test pads on one face.");
            auto pad = source.find("pad");
            auto layers = pad ? pad->find("layers") : nullptr;
            check(layers && std::any_of(layers->items.begin(), layers->items.end(),
                                        [&](auto& layer) {
                                            return layer.atom == (front ? "F.Mask" : "B.Mask") ||
                                                   layer.atom == "*.Mask";
                                        }),
                  "Test pad has no mask opening.");
            d.flip = front;
            d.contacts.push_back({ref, p.net_name, p.position_um * .001});
        }
    }
    check(!d.contacts.empty() && d.contacts.size() <= 128, "Give 1 to 128 test points.");
    auto mirror = [&](double x) { return d.flip ? b.bounds.x0 + b.bounds.x1 - x : x; };
    for (auto& h : b.mounting_holes)
        h.x = mirror(h.x);
    for (auto& p : d.contacts) {
        p.mm.x = mirror(p.mm.x);
        check(d.clear(p.mm, .85), "Probe hits the edge or a tooling hole.");
        for (auto& q : d.contacts) {
            if (&p == &q) break;
            check(norm(p.mm - q.mm) >= 2.2, "Probe holes are too close.");
        }
    }
    for (auto& fp : pcb.footprints) {
        auto& ref = fp.reference;
        if (fp.dnp || mounts.contains(ref) ||
            std::any_of(d.contacts.begin(), d.contacts.end(), [&](auto& p) { return p.reference == ref; }))
            continue;
        auto part = placement.find_part(ref);
        check(part != nullptr, "Missing placement for " + ref);
        Box box;
        auto envelope = part->assembly_envelope().bbox_um;
        if (!envelope.empty())
            box = {envelope.x0 * .001, envelope.y0 * .001, envelope.x1 * .001, envelope.y1 * .001};
        auto field = [&](const char* key) {
            auto it = part->fields.find(key);
            std::istringstream s(it == part->fields.end() ? "" : it->second);
            s.imbue(std::locale::classic());
            return s;
        };
        double w, l, height = 0;
        if (part->fields.contains("EnclosureBody")) {
            auto data = field("EnclosureBody");
            check((data >> w >> l >> height) && w > 0 && l > 0 && w <= 300 && l <= 300, "Invalid body " + ref);
            for (double x : {-w / 2, w / 2})
                for (double y : {-l / 2, l / 2})
                    box.add(fp.position_um * .001 + rotate({x, y}, -fp.rotation_deg));
        } else {
            check(!box.empty() && (field("Height") >> height), "Missing body dimensions for " + ref);
        }
        check(height > 0 && height <= 100, "Invalid height for " + ref);
        box = {std::min(mirror(box.x0), mirror(box.x1)), box.y0, std::max(mirror(box.x0), mirror(box.x1)),
               box.y1};
        bool mlcc = ref.starts_with("C") || fp.library_id.find("MLCC") != std::string::npos ||
                    part->fields.contains("MLCC");
        d.bodies.push_back({box, ref, mlcc});
        if ((fp.layer == "F.Cu") == d.flip) {
            d.gap = std::max(d.gap, height + 1);
            for (auto& p : d.contacts)
                check(!box.inflated(.85).contains(p.mm), "Probe hits " + ref);
        } else
            d.head = std::max(d.head, height + 1);
    }
    return d;
}

// Bicubic Hermite plate element. Each corner has w, wx, wy and wxy.
// Derivatives use physical distances. The twist term is 2 wxy.
using Row = std::array<double, 16>;
using Indices = std::array<size_t, 16>;
struct Basis {
    Row w{}, xx{}, yy{}, xy{};
    Basis(double x, double y, double dx, double dy) {
        auto axis = [](double u, double h, int i) {
            double s = i < 2 ? 1 : -1;
            double t = i < 2 ? u : 1 - u;
            if (i % 2)
                return std::array{s * h * t * (1 - t) * (1 - t), 1 - 4 * t + 3 * t * t, s * (6 * t - 4) / h};
            return std::array{1 - 3 * t * t + 2 * t * t * t, s * 6 * t * (t - 1) / h, (12 * t - 6) / (h * h)};
        };
        for (int i = 0; i < 16; ++i) {
            auto a = axis(x, dx, i % 4), b = axis(y, dy, i / 4);
            w[i] = a[0] * b[0];
            xx[i] = a[2] * b[0];
            yy[i] = a[0] * b[2];
            xy[i] = a[1] * b[1];
        }
    }
};

struct LoadPoint {
    Indices id;
    Row w;
    double displacement(const std::vector<double>& u) const {
        double v = 0;
        for (int i = 0; i < 16; ++i)
            v += w[i] * u[id[i]];
        return v;
    }
};

using fem::detail::System;
struct Plate {
    int n;
    double dx, dy, thickness;
    Vec2 origin;
    size_t count, band;
    System elastic, coupled;
    std::vector<double> rhs;
    std::vector<LoadPoint> probes;

    size_t node(int x, int y) const { return size_t(y * (n + 1) + x) * 4; }
    Indices indices(int x, int y) const {
        Indices id{};
        for (int i = 0; i < 16; ++i)
            id[i] = node(x + i % 4 / 2, y + i / 8) + i % 2 + i / 4 % 2 * 2;
        return id;
    }
    Vec2 position(size_t id) const {
        return origin + Vec2{double(id / 4 % (n + 1)) * dx, double(id / 4 / (n + 1)) * dy};
    }
    Plate(const Dut& d, const FixtureOptions& o)
        : n(o.divisions), dx(d.board.width / n), dy(d.board.depth / n), thickness(d.board.thickness),
          origin{d.board.bounds.x0, d.board.bounds.y0}, count(size_t(n + 1) * (n + 1) * 4), band(4 * (n + 2) + 3),
          elastic(count, band), coupled(count, band), rhs(count) {
        // Four Gauss points on each axis integrate the stiffness exactly.
        constexpr double g[] = {.06943184420297371, .33000947820757187, .6699905217924281, .9305681557970262};
        constexpr double weight[] = {.17392742256872693, .32607257743127307, .32607257743127307,
                                     .17392742256872693};
        double nu = o.poisson;
        double rigidity = o.young_mpa * thickness * thickness * thickness / (12 * (1 - nu * nu));
        Row k[16]{};
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                Basis a(g[x], g[y], dx, dy);
                double scale = rigidity * dx * dy * weight[x] * weight[y];
                for (int i = 0; i < 16; ++i)
                    for (int j = i; j < 16; ++j)
                        k[i][j] +=
                            scale * (a.xx[i] * (a.xx[j] + nu * a.yy[j]) + a.yy[i] * (a.yy[j] + nu * a.xx[j]) +
                                     2 * (1 - nu) * a.xy[i] * a.xy[j]);
            }
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                auto id = indices(x, y);
                for (int i = 0; i < 16; ++i)
                    for (int j = i; j < 16; ++j)
                        elastic.at(id[i], id[j]) += k[i][j];
            }
        coupled = elastic;
        for (auto& p : d.contacts) {
            auto r = p.mm - origin;
            int x = std::min(int(r.x / dx), n - 1), y = std::min(int(r.y / dy), n - 1);
            auto id = indices(x, y);
            auto w = Basis(r.x / dx - x, r.y / dy - y, dx, dy).w;
            probes.push_back({id, w});
            for (int i = 0; i < 16; ++i) {
                rhs[id[i]] += w[i] * o.spring_n_mm * o.travel_mm;
                for (int j = i; j < 16; ++j)
                    coupled.at(id[i], id[j]) += o.spring_n_mm * w[i] * w[j];
            }
        }
    }

    // Bound the absolute principal strain on both surfaces. Convert the
    // curvature tensor on the clipped patch to Bernstein coefficients.
    // The spectral norm is convex and the Bernstein weights sum to one.
    double strain(Box box, const std::vector<double>& u) const {
        double peak = -1;
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                auto p = position(node(x, y));
                double x0 = std::max(0., (box.x0 - p.x) / dx), x1 = std::min(1., (box.x1 - p.x) / dx);
                double y0 = std::max(0., (box.y0 - p.y) / dy), y1 = std::min(1., (box.y1 - p.y) / dy);
                if (x0 > x1 || y0 > y1) continue;
                auto id = indices(x, y);
                for (int j = 0; j < 4; ++j)
                    for (int i = 0; i < 4; ++i) {
                        // Evaluate at the two ends and the two interior thirds.
                        // The inverse interpolation matrix maps samples to controls.
                        constexpr double t[4][4] = {
                            {1, 0, 0, 0}, {-5. / 6, 3, -1.5, 1. / 3}, {1. / 3, -1.5, 3, -5. / 6}, {0, 0, 0, 1}};
                        double a = 0, b = 0, c = 0;
                        for (int v = 0; v < 4; ++v)
                            for (int h = 0; h < 4; ++h) {
                                double weight = t[i][h] * t[j][v];
                                if (weight == 0) continue;
                                Basis q(x0 + (x1 - x0) * h / 3, y0 + (y1 - y0) * v / 3, dx, dy);
                                for (int k = 0; k < 16; ++k) {
                                    double f = weight * u[id[k]];
                                    a += q.xx[k] * f;
                                    b += q.yy[k] * f;
                                    c += q.xy[k] * f;
                                }
                            }
                        peak = std::max(peak, (std::abs(a + b) + std::hypot(a - b, 2 * c)) * thickness * 250000);
                    }
            }
        check(peak >= 0 && std::isfinite(peak), "MLCC outside the plate.");
        return peak;
    }
    double compression(size_t i, const System& k, const std::vector<double>& u) const {
        double reaction = rhs[i];
        for (size_t j = i > band ? i - band : 0; j <= std::min(count - 1, i + band); ++j)
            reaction -= k.at(i, j) * u[j];
        return reaction;
    }
};

FixtureLoad optimize(const Dut& d, const FixtureOptions& o) {
    Plate m(d, o);
    FixtureLoad result;
    result.flip_x = d.flip;
    result.contacts = d.contacts;
    std::vector<std::optional<double>> fixed(m.count);
    std::vector<size_t> candidates, pins;
    for (size_t i = 0; i < m.count; i += 4)
        if (d.finger(m.position(i), o.finger_radius_mm)) candidates.push_back(i);
    auto add = [&](size_t i) {
        pins.push_back(i);
        fixed[i] = 0;
        std::erase_if(candidates, [&](size_t j) {
            return norm(m.position(i) - m.position(j)) <= 2 * o.finger_radius_mm + .5;
        });
    };
    if (!o.fixed_fingers.empty()) {
        for (auto p : o.fixed_fingers) {
            auto it = std::find_if(candidates.begin(), candidates.end(),
                                   [&](size_t i) { return norm(m.position(i) - p) < 1e-7; });
            check(it != candidates.end(), "Finger hits a keepout or misses a mesh node.");
            add(*it);
        }
    } else {
        for (auto p : d.board.outline) {
            check(!candidates.empty(), "No clear finger site.");
            add(*std::min_element(candidates.begin(), candidates.end(), [&](size_t i, size_t j) {
                return norm(m.position(i) - p) < norm(m.position(j) - p);
            }));
        }
    }
    check(pins.size() >= 3 && pins.size() <= size_t(o.max_fingers), "Invalid finger count.");
    bool first = true;
    for (int step = 0; step < 128; ++step) {
        auto rated = m.elastic.solve(m.rhs, fixed);
        auto actual = m.coupled.solve(m.rhs, fixed);
        // A top finger cannot pull the board. Release unloaded supports.
        auto pulling = std::find_if(pins.begin(), pins.end(), [&](size_t i) {
            return std::min(m.compression(i, m.elastic, rated), m.compression(i, m.coupled, actual)) < -1e-7;
        });
        if (pulling != pins.end()) {
            check(o.fixed_fingers.empty() && pins.size() > 3, "A finger must pull the board.");
            fixed[*pulling].reset();
            pins.erase(pulling);
            continue;
        }
        result.peak_ue = 0;
        for (auto& b : d.bodies)
            if (b.mlcc) {
                auto peak = std::max(m.strain(b.box, rated), m.strain(b.box, actual));
                result.strain_ue[b.ref] = peak;
                result.peak_ue = std::max(result.peak_ue, peak);
            }
        if (first) result.initial_peak_ue = result.peak_ue;
        first = false;
        result.min_force_n = std::numeric_limits<double>::infinity();
        for (size_t i = 0; i < m.probes.size(); ++i) {
            auto& p = result.contacts[i];
            p.deflection_mm = m.probes[i].displacement(actual);
            p.force_n = o.spring_n_mm * (o.travel_mm - p.deflection_mm);
            result.min_force_n = std::min(result.min_force_n, p.force_n);
        }
        if (result.peak_ue < 500 && result.min_force_n >= o.min_force_n) {
            double balance = 0;
            for (auto& p : result.contacts)
                balance += p.force_n;
            for (auto i : pins) {
                result.fingers.push_back(m.position(i));
                result.reactions_n.push_back(m.compression(i, m.coupled, actual));
                balance -= result.reactions_n.back();
            }
            check(std::abs(balance) < 1e-5, "Unbalanced spring and clamp reactions.");
            return result;
        }
        check(o.fixed_fingers.empty() && pins.size() < size_t(o.max_fingers) && !candidates.empty(),
              "Clamp fails the 500 ue or minimum force limit. Peak ue = " + std::to_string(result.peak_ue));
        add(*std::max_element(candidates.begin(), candidates.end(),
                              [&](size_t i, size_t j) { return rated[i] < rated[j]; }));
    }
    throw std::invalid_argument("No feasible clamp in 128 trials.");
}

FixtureLoad confirm(const Dut& d, const FixtureOptions& o) {
    auto coarse = optimize(d, o);
    if (o.divisions > 16) return coarse;
    FixtureOptions fine = o;
    fine.divisions *= 2;
    fine.fixed_fingers = coarse.fingers;
    auto result = optimize(d, fine);
    result.initial_peak_ue = coarse.initial_peak_ue;
    return result;
}

std::ostringstream stream() {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::fixed << std::setprecision(6);
    return s;
}

EnclosureSolid plate(const Dut& d, const FixtureLoad& a, const FixtureOptions& o, int layer) {
    auto box = d.board.bounds.inflated(3);
    double z = layer == 2 ? d.board.thickness + d.head : -d.gap - o.plate_mm;
    if (layer == 0) z -= o.plate_mm + 2;
    auto s = stream();
    s << "box(" << box.x0 << ',' << box.y0 << ',' << z << ',' << box.x1 - box.x0 << ',' << box.y1 - box.y0 << ','
      << o.plate_mm << ")\n";
    auto hole = [&](double x, double y, double r) {
        s << "hole(" << x << ',' << y << ',' << z - 1 << ',' << r << ',' << o.plate_mm + 2 << ")\n";
    };
    for (auto& h : d.board.mounting_holes)
        hole(h.x, h.y, h.drill / 2 + .08);
    if (layer == 2) {
        for (auto p : a.fingers) {
            check(d.finger(p, o.finger_radius_mm), "Finger hits a body.");
            s << "join cylinder(" << p.x << ',' << p.y << ',' << d.board.thickness << ',' << o.finger_radius_mm
              << ',' << d.head << ")\n";
        }
    } else {
        for (auto& p : a.contacts)
            hole(p.mm.x, p.mm.y, layer == 0 ? .65 : .5);
    }
    // The keepouts above are in fixture coordinates. Use the same frame for the blank.
    auto blank = stream();
    blank << "(kicad_pcb (version 20240108) (gr_rect (start " << box.x0 << ' ' << box.y0 << ") (end " << box.x1
          << ' ' << box.y1 << ") (layer Edge.Cuts)))";
    EnclosureCodeOptions options;
    options.min_wall_mm = .4;
    options.max_work = 60000000;
    auto solid = compile_enclosure_script(read_kicad_pcb(blank.str()), s.str(), options);
    int holes = int(d.board.mounting_holes.size() + (layer == 2 ? 0 : a.contacts.size()));
    auto& verify = solid.body().verification;
    check(solid.exportable() && verify.volume_mm3 > 0 && verify.euler == 2 - 2 * holes,
          "Plate has a missing bore, thin wall or invalid shell.");
    return solid;
}

std::string carrier(const Dut& d, FixtureLoad& a, int threads) {
    auto& b = d.board;
    Vec2 centre{(b.bounds.x0 + b.bounds.x1) / 2, (b.bounds.y0 + b.bounds.y1) / 2};
    std::array<std::vector<size_t>, 4> sides;
    for (size_t i = 0; i < a.contacts.size(); ++i) {
        auto p = a.contacts[i].mm - centre;
        int side = std::abs(p.x) > std::abs(p.y) ? (p.x < 0 ? 0 : 1) : (p.y < 0 ? 2 : 3);
        sides[side].push_back(i);
    }
    auto s = stream();
    s << R"((kicad_pcb (version 20240108) (generator "hyperroute") (general (thickness 1.6))
(layers (0 "F.Cu" signal) (31 "B.Cu" signal) (36 "B.SilkS" user "B.Silkscreen")
 (37 "F.SilkS" user "F.Silkscreen") (38 "B.Mask" user) (39 "F.Mask" user) (44 "Edge.Cuts" user))
)";
    for (size_t i = 1; i <= a.contacts.size(); ++i)
        s << "(net " << i << " \"P" << i << "\")\n";
    auto footprint = [&](std::string name, std::string ref, Vec2 p) {
        s << "(footprint \"" << name << "\" (layer \"F.Cu\") (at " << p.x << ' ' << p.y
          << ") (property \"Reference\" \"" << ref
          << "\" (at 0 0) (layer \"F.SilkS\") (hide yes)) (attr through_hole)\n";
    };
    auto pad = [&](int pin, Vec2 at, size_t net) {
        s << "(pad \"" << pin << "\" thru_hole circle (at " << at.x << ' ' << at.y
          << ") (size 1.6 1.6) (drill 1) (layers \"*.Cu\" \"*.Mask\") (net " << net << " \"P" << net << "\"))\n";
    };
    int mount = 0;
    for (auto& h : b.mounting_holes) {
        footprint("MountingHole", "H" + std::to_string(++mount), {h.x, h.y});
        s << "(pad \"\" np_thru_hole circle (at 0 0) (size " << h.drill << ' ' << h.drill << ") (drill "
          << h.drill << ") (layers \"*.Cu\" \"*.Mask\")))\n";
    }
    for (size_t i = 0; i < a.contacts.size(); ++i) {
        footprint("PogoSocket_1mm", "P" + std::to_string(i + 1), a.contacts[i].mm);
        pad(1, {}, i + 1);
        s << ")\n";
    }
    double rx = b.width / 2 + 7, ry = b.depth / 2 + 7;
    for (int side = 0; side < 4; ++side) {
        auto& half = side < 2 ? ry : rx;
        half = std::max(half, double(sides[side].size()) * 1.27 + 3);
    }
    int header = 0;
    for (int side = 0; side < 4; ++side) {
        auto& group = sides[side];
        Vec2 axis = side < 2 ? Vec2{0, 1} : Vec2{1, 0};
        Vec2 offset = side < 2 ? Vec2{rx, 0} : Vec2{0, ry};
        std::stable_sort(group.begin(), group.end(), [&](size_t i, size_t j) {
            return dot(a.contacts[i].mm, axis) < dot(a.contacts[j].mm, axis);
        });
        for (size_t start = 0; start < group.size(); start += 8) {
            auto length = std::min(size_t(8), group.size() - start);
            auto first =
                centre + offset * (side % 2 ? 1 : -1) + axis * ((double(start) - (group.size() - 1) * .5) * 2.54);
            footprint("PinHeader_1x" + std::to_string(length) + "_P2.54mm", "J" + std::to_string(++header),
                      first);
            for (size_t k = 0; k < length; ++k) {
                auto i = group[start + k];
                a.contacts[i].header = header;
                a.contacts[i].pin = int(k + 1);
                pad(int(k + 1), axis * (2.54 * k), i + 1);
            }
            s << ")\n";
        }
    }
    s << "(gr_rect (start " << centre.x - rx - 3 << ' ' << centre.y - ry - 3 << ") (end " << centre.x + rx + 3
      << ' ' << centre.y + ry + 3 << ") (stroke (width 0.05) (type default)) (layer \"Edge.Cuts\")))\n";
    auto pcb = read_kicad_pcb(s.str());
    auto board = build_router_board_from_kicad_pcb(pcb, extract_placement_board(pcb), nullptr, 200, 220);
    RouterOptions opt;
    opt.threads = threads;
    auto r = route_board(board, opt);
    check(r.nets_complete == int(a.contacts.size()) && r.connections_routed == int(a.contacts.size()) &&
              !r.connections_off_board && verify_routes(board, r, opt).empty(),
          "Carrier has open nets or clearance errors. Routed " + std::to_string(r.connections_routed));
    for (size_t i = 0; i < board.nets.size(); ++i)
        check(copper_connected(board, r, int(i)), "Carrier copper is open.");
    return write_routed_kicad_pcb(board, r, pcb);
}
} // namespace

FixtureLoad solve_fixture(const KiCadPcb& pcb, const FixtureOptions& options) {
    return confirm(inspect(pcb, options), options);
}

FixtureDesign design_fixture(const KiCadPcb& pcb, const FixtureOptions& o) {
    auto d = inspect(pcb, o);
    FixtureDesign result;
    auto& a = result.load;
    a = confirm(d, o);
    result.plates.emplace("probe", plate(d, a, o, 0));
    result.plates.emplace("guide", plate(d, a, o, 1));
    result.plates.emplace("presser", plate(d, a, o, 2));
    result.carrier = carrier(d, a, o.threads);
    auto s = stream();
    s << std::setprecision(12) << "flip_x\t" << a.flip_x << "\nthickness_mm\t" << d.board.thickness
      << "\nyoung_mpa\t" << o.young_mpa << "\npoisson\t" << o.poisson << "\ndivisions\t"
      << (o.divisions <= 16 ? 2 * o.divisions : o.divisions) << "\nspring_n_mm\t" << o.spring_n_mm
      << "\ntravel_mm\t" << o.travel_mm << "\nrequired_n\t" << o.min_force_n << "\ninitial_peak_ue\t"
      << a.initial_peak_ue << "\npeak_ue\t" << a.peak_ue << "\nmin_force_n\t" << a.min_force_n << '\n';
    for (auto& [ref, peak] : a.strain_ue)
        s << "strain_ue\t" << ref << '\t' << peak << '\n';
    s << "finger\tx_mm\ty_mm\treaction_n\n";
    for (size_t i = 0; i < a.fingers.size(); ++i)
        s << "F" << i + 1 << '\t' << a.fingers[i].x << '\t' << a.fingers[i].y << '\t' << a.reactions_n[i] << '\n';
    s << "socket\ttest_point\tnet\tx_mm\ty_mm\tdeflection_mm\tforce_n\theader\tpin\n";
    int id = 0;
    for (auto& p : a.contacts)
        s << 'P' << ++id << '\t' << p.reference << '\t' << p.net << '\t' << p.mm.x << '\t' << p.mm.y << '\t'
          << p.deflection_mm << '\t' << p.force_n << "\tJ" << p.header << '\t' << p.pin << '\n';
    result.proof = s.str();
    return result;
}

void check_fixture_drc(std::string_view json) {
    detail::JsonValue report;
    std::string error;
    check(detail::StrictJsonParser(json).parse(report, error) &&
              report.obj_val.at("source").str_val == "carrier.kicad_pcb" &&
              report.obj_val.at("kicad_version").str_val == "10.0.9",
          "Invalid KiCad 10.0.9 carrier report.");
    auto& included = report.obj_val.at("included_severities").arr_val;
    for (auto severity : {"error", "warning", "exclusion"})
        check(std::any_of(included.begin(), included.end(), [&](auto& v) { return v.str_val == severity; }),
              "Incomplete DRC report.");
    for (auto key : {"violations", "unconnected_items"}) {
        auto& rows = report.obj_val.at(key);
        check(rows.kind == detail::JsonValue::Kind::Array && rows.arr_val.empty(),
              std::string("Carrier failed: ") + key);
    }
}

void compile_fixture(const KiCadPcb& pcb, const fs::path& output, const FixtureOptions& o) {
    check(!output.filename().empty() && !fs::exists(output), "Give a new output directory.");
    auto design = design_fixture(pcb, o);
    auto stage = output;
    stage += ".partial";
    check(fs::create_directory(stage), "Cannot create the fixture directory.");
    try {
        auto write = [&](const std::string& file, const std::string& bytes) {
            std::ofstream out(stage / file, std::ios::binary);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            out << bytes;
            out.close();
        };
        write("carrier.kicad_pcb", design.carrier);
        GuiProcessRunner runner;
        check(runner.start("kicad-cli",
                           {"pcb", "drc", "--severity-all", "--format", "json", "--output", "drc.json",
                            "carrier.kicad_pcb"},
                           gui_path_text(fs::absolute(stage))),
              "Cannot start kicad-cli.");
        while (runner.is_running())
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        auto status = runner.snapshot();
        check(status.status == GuiRunStatus::Finished && status.exit_code == 0, "KiCad DRC failed.");
        std::ifstream in(stage / "drc.json", std::ios::binary);
        check_fixture_drc(std::string(std::istreambuf_iterator<char>(in), {}));
        in.close();
        fs::remove(stage / "carrier.kicad_prl");
        write("proof.tsv", design.proof);
        for (auto& [name, solid] : design.plates) {
            write(name + ".step", solid.export_bytes(EnclosureFormat::Step));
            write(name + ".3mf", solid.export_bytes(EnclosureFormat::ThreeMF));
        }
        check(!fs::exists(output), "Output directory already exists.");
        fs::rename(stage, output);
    } catch (...) {
        std::error_code ec;
        fs::remove_all(stage, ec);
        throw;
    }
}
} // namespace kr

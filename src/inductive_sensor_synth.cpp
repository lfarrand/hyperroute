// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/inductive_sensor_synth.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr::inductive_sensor {
namespace {
constexpr double pi = std::numbers::pi, rad = pi / 180;
using Kind = Copper::Kind;
using Stream = std::ostringstream;

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool positive(double x) {
    return std::isfinite(x) && x > 0;
}

double required(std::optional<double> x, const char* reason) {
    require(x && positive(*x), reason);
    return *x;
}

double grid(double x) {
    return std::round(x * 1e6) / 1e6;
}

Vec2 snap(Vec2 p) {
    return {grid(p.x), grid(p.y)};
}

double mean(const Design& d) {
    return (d.bore_mm + d.tx_inner_mm) / 2;
}

Vec2 position(const Design& d, double radius, double theta) {
    if (d.linear) return snap({(theta - pi) * mean(d), radius - mean(d)});
    return snap({radius * std::cos(theta), radius * std::sin(theta)});
}

void validate(const Design& d) {
    const auto& m = d.minimum;
    for (double x : {m.width_mm, m.clearance_mm, m.drill_mm, m.annular_mm, m.margin_mm, d.trace_mm, d.clearance_mm,
                     d.drill_mm, d.via_mm, d.bore_mm, d.tx_inner_mm, d.tx_outer_mm, d.board_radius_mm})
        require(positive(x) && x <= 500 && grid(x) == x, "invalid dimension or nanometre grid");
    require(d.pole_pairs >= 1 && d.pole_pairs <= 16 && d.turns >= 1 && d.turns <= 32 &&
                d.bore_mm < d.tx_inner_mm && d.tx_inner_mm < d.tx_outer_mm,
            "invalid winding span");
    require(d.trace_mm >= m.width_mm && d.clearance_mm >= m.clearance_mm && d.drill_mm >= m.drill_mm &&
                grid(d.via_mm - d.drill_mm) >= 2 * m.annular_mm && d.via_mm >= d.trace_mm,
            "fabrication minima");
    require(d.tx_layer == "F.Cu" || d.tx_layer == "B.Cu" ||
                (d.inner_rx && (d.tx_layer == "In1.Cu" || d.tx_layer == "In2.Cu")),
            "TX layer");
    require(d.target_material == "copper" || d.target_material == "aluminum", "target material");
}

double half_length(const Design& d) {
    return pi * mean(d) + d.board_radius_mm - d.tx_inner_mm + 2;
}

void check_copper(const Assembly& a) {
    const auto& d = a.design;
    // The vector follows each continuous series path. Ignore only the local
    // bend around a vertex, never a crossing or a close return on a later turn.
    for (std::size_t i = 0; i < a.stator.size(); ++i) {
        const auto& x = a.stator[i];
        for (auto p : {x.a, x.b}) {
            const double edge =
                d.linear ? std::min(half_length(d) - std::abs(p.x), d.board_radius_mm - mean(d) - std::abs(p.y))
                         : d.board_radius_mm - norm(p);
            require(edge >= d.minimum.margin_mm + x.diameter_mm / 2, "board margin");
        }
        double along = 0;
        for (std::size_t j = i; j-- > 0;) {
            const auto& y = a.stator[j];
            const double limit = (x.diameter_mm + y.diameter_mm) / 2 + d.clearance_mm;
            const bool local =
                x.net == y.net && along < 1.5 * limit && (x.kind == Kind::Trace || y.kind == Kind::Trace);
            along += norm(y.b - y.a);
            if (x.layer != "*" && y.layer != "*" && x.layer != y.layer) continue;
            if (std::min(x.a.x, x.b.x) > std::max(y.a.x, y.b.x) + limit ||
                std::min(y.a.x, y.b.x) > std::max(x.a.x, x.b.x) + limit)
                continue;
            const double distance = dist_segment_segment(x.a, x.b, y.a, y.b);
            require(distance >= limit || (local && (distance > 0 || norm(y.b - x.a) == 0)),
                    "copper overlap or clearance");
        }
    }
}

void wind(Assembly& a) {
    const auto& d = a.design;
    auto hole = [&](const std::string& net, Vec2 p, Kind kind) {
        a.stator.push_back({kind, net, "*", p, p, d.via_mm});
    };
    auto trace = [&](const std::string& net, const std::string& layer, Vec2 p, Vec2 q) {
        if (norm(p - q) > 0) a.stator.push_back({Kind::Trace, net, layer, p, q, d.trace_mm});
    };
    // One open excitation coil. The slot in each ring carries the ramp to the next.
    Vec2 last{};
    for (int turn = 0; turn < d.turns; ++turn) {
        const double r = d.tx_inner_mm + turn * (d.tx_outer_mm - d.tx_inner_mm) / std::max(1, d.turns - 1);
        std::vector<Vec2> ring;
        if (d.linear) {
            const double x = pi * mean(d) + r - d.tx_inner_mm + 2, y = r - mean(d);
            ring = {{2, -y}, {x, -y}, {x, y}, {-x, y}, {-x, -y}, {-2, -y}};
        } else {
            const double slot = 2 / r;
            require(slot < pi / 2, "TX slot");
            for (int k = 0; k <= 128; ++k) ring.push_back(position(d, r, slot + (2 * pi - 2 * slot) * k / 128));
        }
        for (auto p : ring) {
            p = snap(p);
            if (a.stator.empty())
                hole("TX", p, Kind::Terminal);
            else
                trace("TX", d.tx_layer, last, p);
            last = p;
        }
    }
    hole("TX", last, Kind::Terminal);

    // Opposite traversal of the +/- sine branches gives signed differential
    // area. Swap both layers twice per cycle. The rotary swaps are at the
    // extrema. Slider COS starts at an extremum, so move its swaps clear of
    // the terminal. A final via folds the outgoing path onto the return.
    const double band = (d.tx_inner_mm - d.bore_mm) / 4;
    const int steps = 64 * d.pole_pairs;
    for (bool cosine : {false, true}) {
        const std::string net = cosine ? "COS" : "SIN";
        const double centre = mean(d) + (cosine ? band : -band);
        const double shift = cosine ? pi / 2 : 0;
        auto point = [&](int k, int sign) {
            const double theta = 2 * pi * k / steps;
            return position(d,
                            centre + sign * 0.62 * band * std::sin(theta * d.pole_pairs + (d.linear ? shift : 0)),
                            theta - (d.linear ? 0 : shift / d.pole_pairs));
        };
        bool back = false;
        auto layer = [&]() -> std::string {
            if (d.inner_rx) return back ? "In2.Cu" : "In1.Cu";
            return back ? "B.Cu" : "F.Cu";
        };
        const int first = d.linear && cosine ? 0 : 4;
        const int swap_at = d.linear && cosine ? 8 : 16;
        last = point(first, 1);
        hole(net, last, Kind::Terminal);
        for (int sign : {1, -1}) {
            const int begin = sign == 1 ? first + 1 : steps;
            const int end = sign == 1 ? steps : first;
            for (int k = begin;; k += sign) {
                const auto p = point(k, sign);
                trace(net, layer(), last, p);
                last = p;
                if (k == end) break;
                if (k % 32 == swap_at) {
                    hole(net, p, Kind::Via);
                    back = !back;
                }
            }
            if (sign == 1) {
                const auto fold = point(steps, 0);
                trace(net, layer(), last, fold);
                hole(net, fold, Kind::Via);
                back = !back;
                last = fold;
            }
        }
        hole(net, last, Kind::Terminal);
    }
    check_copper(a);
    for (int i = 0; i < d.pole_pairs; ++i) {
        std::vector<Vec2> petal;
        for (int side : {1, -1}) {
            for (int k = -16; k <= 16; ++k) {
                const double theta = (2 * pi * (i + 0.5) + side * k * pi / 32) / d.pole_pairs;
                petal.push_back(position(d, mean(d) + side * 2 * band, theta));
            }
        }
        const auto shape = Shape::polygon(petal);
        for (const auto& other : a.petals)
            require(dist_shape_shape(shape, Shape::polygon(other)) >= d.clearance_mm, "petal clearance");
        a.petals.push_back(std::move(petal));
    }
}

Stream stream() {
    Stream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << std::boolalpha;
    return out;
}

std::ostream& operator<<(std::ostream& out, Vec2 p) {
    return out << p.x << ' ' << p.y;
}

std::string board(const Assembly& a, bool target) {
    const auto& d = a.design;
    auto out = stream();
    out << std::fixed << std::setprecision(6)
        << "(kicad_pcb (version 20260206) (generator \"kr\")\n"
           "(general (thickness 1.6)) (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal)";
    const bool inner = d.inner_rx && !target;
    if (inner) out << " (4 \"In1.Cu\" signal) (6 \"In2.Cu\" signal)";
    out << " (25 \"Edge.Cuts\" user))\n(setup (stackup ";
    const int count = inner ? 4 : 2;
    for (int i = 0; i < count; ++i) {
        if (i)
            out << "(layer \"dielectric " << i << "\" (type \"core\") (material \"FR4\") (thickness "
                << (inner ? (i == 2 ? 0.46 : 0.5) : 1.53) << ") (epsilon_r 4.1) (loss_tangent 0.02))";
        out << "(layer \""
            << (i == 0           ? "F"
                : i == count - 1 ? "B"
                : i == 1         ? "In1"
                                 : "In2")
            << ".Cu\" (type \"copper\") (thickness 0.035))";
    }
    out << "))\n";
    if (d.linear) {
        const Vec2 p{half_length(d), d.board_radius_mm - mean(d)};
        out << "(gr_rect (start " << p * (-1) << ") (end " << p;
    } else
        out << "(gr_circle (center 0 0) (end " << d.board_radius_mm << " 0";
    out << ") (stroke (width 0.05) (type default)) (fill no) (layer \"Edge.Cuts\"))\n";
    if (!target) out << "(net 1 \"TX\") (net 2 \"SIN\") (net 3 \"COS\")\n";
    out << "(footprint \"Planar\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"L1\" (hide yes))\n";
    int id = 0;
    if (target) {
        for (const auto& polygon : a.petals) {
            const Vec2 anchor = snap((polygon[16] + polygon[49]) * 0.5);
            out << "(pad \"" << ++id << "\" smd custom (at " << anchor
                << ") (size 0.1 0.1) (layers \"F.Cu\") (options (clearance outline) (anchor circle))"
                   " (primitives (gr_poly (pts";
            for (auto p : polygon) out << " (xy " << p - anchor << ')';
            out << ") (width 0) (fill yes))))\n";
        }
    } else {
        for (const auto& c : a.stator)
            if (c.kind == Kind::Terminal)
                out << "(pad \"" << ++id << "\" thru_hole circle (at " << c.a << ") (size " << d.via_mm << ' '
                    << d.via_mm << ") (drill " << d.drill_mm << ") (layers \"*.Cu\" \"*.Mask\") (net \"" << c.net
                    << "\"))\n";
    }
    out << ")\n";
    if (!target)
        for (const auto& c : a.stator) {
            if (c.kind == Kind::Terminal) continue;
            if (c.kind == Kind::Via)
                out << "(via (at " << c.a << ") (size " << c.diameter_mm << ") (drill " << d.drill_mm
                    << ") (layers \"F.Cu\" \"B.Cu\")";
            else
                out << "(segment (start " << c.a << ") (end " << c.b << ") (width " << c.diameter_mm
                    << ") (layer \"" << c.layer << "\")";
            out << " (net \"" << c.net << "\"))\n";
        }
    out << ")\n";
    return out.str();
}
} // namespace

Assembly synthesize(const Design& d) {
    validate(d);
    Assembly a;
    a.design = d;
    wind(a);
    a.stator_pcb = board(a, false);
    a.target_pcb = board(a, true);
    const auto& m = d.minimum;
    auto out = stream();
    out << std::fixed << std::setprecision(6) << "(version 1)\n(rule \"Planar coil\" (constraint track_width (min "
        << m.width_mm << "mm)) (constraint clearance (min " << d.clearance_mm << "mm)) (constraint hole_size (min "
        << m.drill_mm << "mm)) (constraint annular_width (min " << m.annular_mm
        << "mm)) (constraint edge_clearance (min " << m.margin_mm << "mm)))\n";
    a.design_rules = out.str();
    return a;
}

namespace {
double coordinate(const Pose& p, bool linear) {
    const auto x = linear ? p.linear_offset_mm : p.angle_deg;
    require(x && std::isfinite(*x) && std::abs(*x) <= 1e6 &&
                p.angle_deg.has_value() != p.linear_offset_mm.has_value(),
            "rigid-body transform");
    return *x;
}

void pose_json(Stream& out, const Pose& p) {
    if (p.angle_deg)
        out << "\"angle_deg\":" << *p.angle_deg;
    else
        out << "\"linear_offset_mm\":" << *p.linear_offset_mm;
    out << ",\"air_gap_mm\":" << *p.air_gap_mm;
}

std::string package(const Sweep& s, const Assembly& a) {
    const auto& d = s.design;
    require(s.harmonic_orders >= 1 && s.harmonic_orders <= 64 && s.poses.size() >= 2, "pose count or order");
    require(!s.reduce_rotation || (!d.linear && d.pole_pairs > 1), "invalid symmetry");
    auto out = stream();
    const auto w = std::llround(1e6 * (d.linear ? half_length(d) : d.board_radius_mm));
    const auto h = std::llround(1e6 * (d.linear ? d.board_radius_mm - mean(d) : d.board_radius_mm));
    out << R"({"schema":"kr.em3d.multipose_sweep","schema_version":1,"units":"nm","y_axis":"down")"
        << ",\"clip_nm\":[" << -w << ',' << -h << ',' << w << ',' << h << ']'
        << R"(,"origin_nm":[0,0,0],"positive_rotation":"clockwise","linear_axis":"+x")"
        << ",\"stator_sha256\":\"" << input_sha256(a.stator_pcb) << "\",\"target_sha256\":\""
        << input_sha256(a.target_pcb) << "\",\"target_material\":\"" << d.target_material
        << "\",\"ferrite_backing\":" << d.ferrite_backing << ",\"pole_pairs\":" << d.pole_pairs
        << ",\"turns\":" << d.turns << ",\"tx_layer\":\"" << d.tx_layer << "\",\"inner_rx\":" << d.inner_rx
        << ",\"trace_mm\":" << d.trace_mm << ",\"tx_inner_mm\":" << d.tx_inner_mm << ",\"via_mm\":" << d.via_mm
        << ",\"drill_mm\":" << d.drill_mm << ",\"board_radius_mm\":" << d.board_radius_mm
        << ",\"clearance_mm\":" << d.clearance_mm << ",\"tx_outer_mm\":" << d.tx_outer_mm
        << ",\"bore_mm\":" << d.bore_mm << ",\"frequency_hz\":" << required(s.frequency_hz, "frequency_hz")
        << ",\"conductivity_s_m\":" << required(s.conductivity_s_m, "conductivity_s_m")
        << ",\"tx_current_apk\":" << required(s.tx_current_apk, "tx_current_apk")
        << ",\"harmonic_orders\":" << s.harmonic_orders
        << ",\"rotational_symmetry_reduction\":" << s.reduce_rotation
        << ",\"skips_asymmetric_trace_via_crossings\":" << s.reduce_rotation << ",\"poses\":[";
    std::set<std::pair<double, double>> seen;
    for (const auto& p : s.poses) {
        double x = coordinate(p, d.linear);
        if (!d.linear) x -= 360 * std::floor(x / 360);
        require(seen.emplace(required(p.air_gap_mm, "air_gap_mm"), x).second, "duplicate pose");
        if (seen.size() > 1) out << ',';
        out << '{';
        pose_json(out, p);
        out << '}';
    }
    out << "]}";
    return out.str();
}

// The PCB tessellation can leave long straight spans (notably on sliders).
// Split both paths independently for the Neumann midpoint quadrature.
template <class F> void filaments(Vec2 a, Vec2 b, F visit) {
    const int count = std::max(1, static_cast<int>(std::ceil(norm(b - a))));
    const Vec2 dl = (b - a) * (1.0 / count);
    for (int k = 0; k < count; ++k) visit(a + dl * (k + 0.5), dl);
}

struct Element {
    Vec2 mid, dl;
    double depth;
    int winding;
};

std::vector<Element> elements(const Assembly& a) {
    std::vector<Element> result;
    for (const auto& line : a.stator) {
        if (line.kind != Kind::Trace) continue;
        const double depth = line.layer == "F.Cu"     ? 0
                             : line.layer == "B.Cu"   ? 1.565
                             : line.layer == "In1.Cu" ? 0.535
                                                      : 1.03;
        const int winding = line.net == "TX" ? 0 : line.net == "SIN" ? 1 : 2;
        filaments(line.a, line.b, [&](Vec2 mid, Vec2 dl) { result.push_back({mid, dl, depth, winding}); });
    }
    return result;
}

// Midpoint Neumann quadrature, in mm. Each thin petal is approximated by
// one shorted perimeter filament, 35 um thick and one trace width wide.
// Ignore substrate, ferrite, external leads, inter-petal coupling and skin effect.
Mutual estimate(const Assembly& a, const std::vector<Element>& stator, const Sweep& s, const Pose& p) {
    const double theta = p.angle_deg.value_or(0) * rad;
    const double c = std::cos(theta), t = std::sin(theta);
    const auto move = [&](Vec2 v) -> Vec2 {
        return {c * v.x - t * v.y + p.linear_offset_mm.value_or(0), t * v.x + c * v.y};
    };
    Mutual result{};
    for (const auto& petal : a.petals) {
        double length = 0;
        std::array<double, 3> mutual{};
        Vec2 prev = move(petal.back());
        for (auto vertex : petal) {
            const Vec2 end = move(vertex);
            length += norm(end - prev);
            filaments(prev, end, [&](Vec2 mid, Vec2 dl) {
                for (const auto& line : stator) {
                    const auto delta = mid - line.mid;
                    const double z = *p.air_gap_mm + line.depth + 0.035;
                    mutual[line.winding] += 1e-10 * dot(dl, line.dl) / std::sqrt(dot(delta, delta) + z * z);
                }
            });
            prev = end;
        }
        // Real part of -j*w*Mtx/(R+j*w*L) for a circular loop of equal perimeter.
        const double r = length / (2 * pi), omega = 2 * pi * (*s.frequency_hz);
        const double resistance = length / (*s.conductivity_s_m * s.design.trace_mm * 35e-6);
        const double inductance = 4 * pi * 1e-10 * r * (std::log(16 * r / s.design.trace_mm) - 2);
        require(positive(inductance), "filament approximation");
        const double q = resistance / (omega * inductance);
        const auto [tx, sin, cos] = mutual;
        const double gain = -tx / (inductance * (1 + q * q));
        result.sin_h += gain * sin;
        result.cos_h += gain * cos;
    }
    return result;
}

double wrap(double angle) {
    return std::remainder(angle, 360.0);
}

Spectrum spectrum(const Sweep& s, const std::map<double, Response>& grid) {
    const int n = static_cast<int>(grid.size());
    require(n > 2, "undersampled grid");
    const double period = (s.design.linear ? 2 * pi * mean(s.design) : 360) / s.design.pole_pairs;
    const double first = grid.begin()->first;
    const double span = (grid.rbegin()->first - first) * n / (n - 1.0);
    const int cycles = std::abs(span - period) < 1e-7 ? 1 : s.design.pole_pairs;
    require(s.design.linear || cycles == s.design.pole_pairs || s.reduce_rotation,
            "partial turn skips asymmetric trace/via crossings without disclosure");
    require(n > 2 * cycles * s.harmonic_orders && std::abs(span - period * cycles) < 1e-7,
            "undersampled or incomplete period");
    Spectrum spec{};
    spec.air_gap_mm = *grid.begin()->second.pose.air_gap_mm;
    double peak_sin = 0, peak_cos = 0;
    for (const auto& [x, r] : grid) {
        peak_sin = std::max(peak_sin, std::abs(r.mutual.sin_h));
        peak_cos = std::max(peak_cos, std::abs(r.mutual.cos_h));
    }
    for (int order = 1; order <= s.harmonic_orders; ++order) {
        double ss = 0, sc = 0, cs = 0, cc = 0;
        int i = 0;
        for (const auto& [x, r] : grid) {
            require(std::abs(x - first - span * i++ / n) < 1e-7, "nonuniform grid");
            const double phase = 2 * pi * order * x / period;
            const double u = 2 * std::sin(phase) / n, v = 2 * std::cos(phase) / n;
            ss += u * r.mutual.sin_h;
            sc += v * r.mutual.sin_h;
            cs += u * r.mutual.cos_h;
            cc += v * r.mutual.cos_h;
        }
        const Mutual amplitude{std::hypot(ss, sc), std::hypot(cs, cc)};
        spec.amplitude.push_back(amplitude);
        if (order == 1) {
            require(positive(amplitude.sin_h) && positive(amplitude.cos_h) && amplitude.sin_h > 1e-12 * peak_sin &&
                        amplitude.cos_h > 1e-12 * peak_cos,
                    "no fundamental");
            spec.quadrature_error_deg = wrap((std::atan2(sc, ss) - std::atan2(-cs, cc)) / rad);
        } else {
            spec.sin_thd = std::hypot(spec.sin_thd, amplitude.sin_h / spec.amplitude[0].sin_h);
            spec.cos_thd = std::hypot(spec.cos_thd, amplitude.cos_h / spec.amplitude[0].cos_h);
        }
    }
    require(std::isfinite(spec.sin_thd) && std::isfinite(spec.cos_thd), "invalid THD");
    return spec;
}

bool named(const std::string& id) {
    return id.find_first_not_of(" \t\r\n") != std::string::npos;
}
} // namespace

std::string manifest(const Sweep& s) {
    return package(s, synthesize(s.design));
}

Coupling analyze(const Sweep& s, const std::optional<SolverRun>& run) {
    Coupling out;
    out.method = !run                ? "analytical_prescreen"
                 : run->full_wave_3d ? "supplied_full_wave_3d"
                                     : "supplied_prescreen";
    try {
        const auto a = synthesize(s.design);
        out.manifest = package(s, a);
        if (run) {
            require(run->values.size() == s.poses.size() && named(run->solver) && named(run->run_id) &&
                        run->manifest_sha256 == input_sha256(out.manifest),
                    "solver provenance or pose count");
            out.solver = run->solver;
            out.run_id = run->run_id;
        }
        const auto stator = run ? std::vector<Element>{} : elements(a);
        const double scale = 2000 * pi * (*s.frequency_hz) * (*s.tx_current_apk);
        require(positive(scale), "EMF scale");
        std::map<double, std::map<double, Response>> grids;
        for (std::size_t i = 0; i < s.poses.size(); ++i) {
            const auto& p = s.poses[i];
            const auto m = run ? run->values[i] : estimate(a, stator, s, p);
            Response r{p, m, scale * m.sin_h, scale * m.cos_h};
            require(std::isfinite(r.sin_mvpk) && std::isfinite(r.cos_mvpk), "invalid mutual inductance");
            grids[*p.air_gap_mm].emplace(coordinate(p, s.design.linear), r);
            out.responses.push_back(r);
        }
        const std::map<double, Response>* previous = nullptr;
        for (const auto& [gap, grid] : grids) {
            out.spectra.push_back(spectrum(s, grid));
            if (previous) {
                const auto& before = out.spectra[out.spectra.size() - 2].amplitude.front();
                const auto& after = out.spectra.back().amplitude.front();
                out.gap_decay =
                    out.gap_decay.value_or(true) && after.sin_h < before.sin_h && after.cos_h < before.cos_h;
                require(previous->size() == grid.size(), "unmatched gaps");
                for (const auto& [x, r] : grid) {
                    require(previous->contains(x), "unmatched gaps");
                    const auto& old = previous->at(x);
                    out.gap_decay = out.gap_decay.value_or(true) &&
                                    std::hypot(r.sin_mvpk, r.cos_mvpk) < std::hypot(old.sin_mvpk, old.cos_mvpk);
                }
            }
            previous = &grid;
        }
        const bool verified = run && run->full_wave_3d && !s.reduce_rotation;
        out.verdict = !out.gap_decay.value_or(true) ? "fail"
                      : verified                    ? "full_wave_verified"
                                                    : "analytical_prescreen";
        if (s.reduce_rotation) out.reason = "symmetry skips asymmetric trace/via crossings";
        if (out.verdict == "fail") out.reason += out.reason.empty() ? "gap decay failed" : ", gap decay failed";
    } catch (const std::invalid_argument& e) {
        out.reason = e.what();
        out.gap_decay.reset();
    }
    return out;
}

namespace {
double phase(const Sample& s, const Trim& t) {
    if (s.angle_deg) {
        require(!s.sin_v && !s.cos_v && std::isfinite(*s.angle_deg), "ambiguous or invalid angle");
        return wrap(*s.angle_deg);
    }
    require(s.sin_v && s.cos_v, "missing channels");
    const double y = (*s.sin_v - t.sin_offset_v) * t.sin_gain;
    const double x = (*s.cos_v - t.cos_offset_v) * t.cos_gain;
    require(positive(std::hypot(x, y)), "invalid channel vector");
    return std::atan2(y, x) / rad;
}

double correction(const Trim& t, double angle) {
    double result = t.bias_deg;
    int order = 0;
    for (auto h : t.error) {
        const double a = ++order * angle * rad;
        result += h.sin_deg * std::sin(a) + h.cos_deg * std::cos(a);
    }
    require(std::isfinite(result), "invalid harmonic trim");
    return result;
}

// Least squares with an intercept, so irregular reference spacing and a DC
// offset do not leak into the harmonic coefficients. Reject singular fits.
std::vector<Harmonic> fit(const std::vector<Residual>& samples) {
    constexpr int n = 17;
    if (samples.size() < n) return {};
    double matrix[n][n + 1]{};
    for (const auto& sample : samples) {
        double row[n + 1]{1};
        for (int k = 1; k <= 8; ++k) {
            const double a = k * sample.reference_deg * rad;
            row[2 * k - 1] = std::sin(a);
            row[2 * k] = std::cos(a);
        }
        row[n] = sample.corrected_deg;
        for (int i = 0; i < n; ++i)
            for (int j = 0; j <= n; ++j) matrix[i][j] += row[i] * row[j];
    }
    for (int i = 0; i < n; ++i) {
        int pivot = i;
        for (int j = i + 1; j < n; ++j)
            if (std::abs(matrix[j][i]) > std::abs(matrix[pivot][i])) pivot = j;
        if (std::abs(matrix[pivot][i]) < 1e-10 * samples.size()) return {};
        if (pivot != i) std::swap(matrix[i], matrix[pivot]);
        const double diag = matrix[i][i];
        for (int j = i; j <= n; ++j) matrix[i][j] /= diag;
        for (int k = 0; k < n; ++k)
            if (k != i) {
                const double factor = matrix[k][i];
                for (int j = i; j <= n; ++j) matrix[k][j] -= factor * matrix[i][j];
            }
    }
    std::vector<Harmonic> result;
    for (int k = 1; k <= 8; ++k) result.push_back({matrix[2 * k - 1][n], matrix[2 * k][n]});
    return result;
}

double pickup(const Budget::Pickup& p, double delay) {
    require(positive(p.capacitance_pf) && positive(p.slew_v_per_us) && positive(p.impedance_ohm) &&
                positive(p.settling_us) && positive(p.signal_vpk),
            "pickup inputs");
    const double ratio = p.capacitance_pf * 1e-6 * p.slew_v_per_us * p.impedance_ohm *
                         std::exp(-delay / p.settling_us) / p.signal_vpk;
    require(std::isfinite(ratio), "pickup overflow");
    // Tangent to a circle of possible error vectors. If the origin is inside
    // that circle, even a polarity reversal cannot be excluded.
    return ratio >= 1 ? 180 : std::asin(ratio) / rad;
}
} // namespace

Assessment evaluate(const Budget& b) {
    Assessment out;
    out.input = b;
    try {
        require(named(b.evaluation_id) && !b.evaluation.empty() && b.electrical_cycles_per_turn > 0 &&
                    b.counts_per_turn > 0,
                "missing evaluation or converter scale");
        required(b.receiver_spacing_mm, "receiver spacing");
        const double limit = required(b.electrical_limit_deg, "electrical limit");
        require(limit < 180, "electrical limit");
        const bool voltages = !b.evaluation.front().angle_deg;
        if (voltages || b.trim || !b.calibration.empty() || !b.calibration_id.empty())
            require(b.trim && named(b.calibration_id) && b.calibration_id != b.evaluation_id &&
                        !b.calibration.empty(),
                    "missing or reused calibration");
        const auto trim = b.trim.value_or(Trim{});
        require(positive(trim.sin_gain) && positive(trim.cos_gain) && std::isfinite(trim.sin_offset_v) &&
                    std::isfinite(trim.cos_offset_v),
                "invalid gain or offset");
        const double gap = required(b.evaluation.front().air_gap_mm, "air_gap_mm");
        std::set<std::string> ids;
        // A renamed copy is still training data. Compare the actual raw record
        // as well as the acquisition IDs, before applying any correction.
        std::set<std::array<double, 4>> training_data;
        std::map<double, Delay> groups;
        for (bool training : {true, false}) {
            std::set<std::pair<double, double>> seen;
            for (const auto& s : training ? b.calibration : b.evaluation) {
                require(named(s.id) && ids.insert(s.id).second, "sample reused");
                require(s.air_gap_mm == gap && s.delay_us && std::isfinite(*s.delay_us) && *s.delay_us >= 0 &&
                            s.reference_deg && std::isfinite(*s.reference_deg) &&
                            s.angle_deg.has_value() != voltages,
                        "mixed gaps, channels or incomplete sample");
                double ref = wrap(*s.reference_deg);
                if (ref < 0) ref += 360;
                // Collapse roundoff from wrapping equivalent decimal readings.
                const double key = std::round(ref * 1e10) / 1e10;
                require(seen.emplace(*s.delay_us, key == 360 ? 0 : key).second, "duplicate reference");
                const double measured = phase(s, trim);
                const double raw = wrap(phase(s, Trim{}) - ref);
                const double corrected = wrap(measured - correction(trim, measured) - ref);
                const std::array<double, 4> record{ref, *s.delay_us, s.sin_v.value_or(measured),
                                                   s.cos_v.value_or(0)};
                if (training) {
                    training_data.insert(record);
                    continue;
                }
                require(!training_data.contains(record), "training measurement reused");
                const double mechanical = corrected / b.electrical_cycles_per_turn;
                auto& row = groups[*s.delay_us];
                row.delay_us = *s.delay_us;
                row.samples.push_back(
                    {s.id, ref, raw, corrected, mechanical, mechanical * b.counts_per_turn / 360});
                row.raw_peak_deg = std::max(row.raw_peak_deg, std::abs(raw));
                row.peak_deg = std::max(row.peak_deg, std::abs(corrected));
                row.raw_rms_deg += raw * raw;
                row.rms_deg += corrected * corrected;
            }
        }
        bool pass = true, complete = true;
        for (auto& [delay, row] : groups) {
            row.raw_rms_deg = std::sqrt(row.raw_rms_deg / row.samples.size());
            row.rms_deg = std::sqrt(row.rms_deg / row.samples.size());
            row.mechanical_peak_deg = row.peak_deg / b.electrical_cycles_per_turn;
            row.mechanical_rms_deg = row.rms_deg / b.electrical_cycles_per_turn;
            row.peak_counts = row.mechanical_peak_deg * b.counts_per_turn / 360;
            row.fit = fit(row.samples);
            if (b.pickup) row.pickup_deg = pickup(*b.pickup, delay);
            row.margin_deg = limit - row.peak_deg - row.pickup_deg;
            // Subtraction near 360 degrees can lose several ulps.
            row.pass = row.margin_deg >= -1e-12 && !row.fit.empty();
            complete &= !row.fit.empty();
            pass &= row.pass;
            out.delays.push_back(std::move(row));
        }
        if (complete)
            out.verdict = pass ? "pass" : "fail";
        else
            out.reason = "underdetermined harmonic fit";
    } catch (const std::invalid_argument& e) {
        out.reason = e.what();
        out.delays.clear();
    }
    return out;
}

namespace {
std::string quote(const std::string& s) {
    auto out = stream();
    out << '"' << std::hex << std::setfill('0');
    for (unsigned char c : s) {
        if (c < 32 || c == '<' || c == '>' || c == '&')
            out << "\\u" << std::setw(4) << static_cast<int>(c);
        else {
            if (c == '"' || c == '\\') out << '\\';
            out << static_cast<char>(c);
        }
    }
    out << '"';
    return out.str();
}

template <class Range, class Writer> void array(Stream& out, const Range& range, Writer write) {
    out << '[';
    bool comma = false;
    for (const auto& item : range) {
        if (comma) out << ',';
        write(item);
        comma = true;
    }
    out << ']';
}

void start(Stream& out, const char* name, const std::string& verdict, const std::string& reason) {
    out << "{\"schema\":\"kr.inductive_sensor." << name << "\",\"schema_version\":1,\"verdict\":" << quote(verdict)
        << ",\"reason\":" << quote(reason)
        << R"(,"angle_domain":"electrical_deg","converter_domain":"mechanical_deg")";
}

void optional_number(Stream& out, std::optional<double> v) {
    if (v && std::isfinite(*v))
        out << *v;
    else
        out << "null";
}

std::string html(const char* title, const std::string& verdict, const std::string& table,
                 const std::string& json) {
    return std::string("<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>") + title +
           "</title><style>body{font:16px system-ui;margin:2em}td,th{padding:.4em;text-align:right}"
           "pre{white-space:pre-wrap;overflow-wrap:anywhere}</style><h1>" +
           title + "</h1><p>" + verdict + "</p><table>" + table +
           "</table><details><summary>Inputs, provenance and results</summary><pre>" + json +
           "</pre></details></html>\n";
}
} // namespace

std::string to_json(const Coupling& c) {
    auto out = stream();
    start(out, "coupling", c.verdict, c.reason);
    out << ",\"method\":" << quote(c.method) << ",\"manifest\":" << (c.manifest.empty() ? "null" : c.manifest)
        << ",\"solver\":" << quote(c.solver) << ",\"run_id\":" << quote(c.run_id)
        << ",\"verified\":" << (c.verdict == "full_wave_verified") << ",\"gap_decay\":";
    if (c.gap_decay)
        out << *c.gap_decay;
    else
        out << "null";
    out << ",\"responses\":";
    array(out, c.responses, [&](const auto& r) {
        out << '{';
        pose_json(out, r.pose);
        out << ",\"M_sin_H\":" << r.mutual.sin_h << ",\"M_cos_H\":" << r.mutual.cos_h
            << ",\"sin_mVpk\":" << r.sin_mvpk << ",\"cos_mVpk\":" << r.cos_mvpk << '}';
    });
    out << ",\"spectra\":";
    array(out, c.spectra, [&](const auto& s) {
        out << "{\"air_gap_mm\":" << s.air_gap_mm << ",\"quadrature_error_deg\":" << s.quadrature_error_deg
            << ",\"sin_thd\":" << s.sin_thd << ",\"cos_thd\":" << s.cos_thd << ",\"harmonics\":";
        int order = 0;
        array(out, s.amplitude, [&](auto h) {
            out << "{\"order\":" << ++order << ",\"sin_H\":" << h.sin_h << ",\"cos_H\":" << h.cos_h << '}';
        });
        out << '}';
    });
    out << '}';
    return out.str();
}

std::string to_json(const Assessment& a) {
    const auto& b = a.input;
    auto out = stream();
    start(out, "residual", a.verdict, a.reason);
    out << ",\"verified\":false,\"calibration_id\":" << quote(b.calibration_id)
        << ",\"evaluation_id\":" << quote(b.evaluation_id)
        << ",\"electrical_cycles_per_turn\":" << b.electrical_cycles_per_turn
        << ",\"counts_per_turn\":" << b.counts_per_turn << ",\"receiver_spacing_mm\":";
    optional_number(out, b.receiver_spacing_mm);
    out << ",\"electrical_limit_deg\":";
    optional_number(out, b.electrical_limit_deg);
    auto samples = [&](const auto& set) {
        array(out, set, [&](const auto& s) {
            out << "{\"id\":" << quote(s.id) << ",\"reference_deg\":";
            optional_number(out, s.reference_deg);
            out << ",\"air_gap_mm\":";
            optional_number(out, s.air_gap_mm);
            out << ",\"delay_us\":";
            optional_number(out, s.delay_us);
            out << ",\"angle_deg\":";
            optional_number(out, s.angle_deg);
            out << ",\"sin_v\":";
            optional_number(out, s.sin_v);
            out << ",\"cos_v\":";
            optional_number(out, s.cos_v);
            out << '}';
        });
    };
    out << ",\"calibration\":";
    samples(b.calibration);
    out << ",\"evaluation\":";
    samples(b.evaluation);
    auto harmonics = [&](const auto& values) {
        int order = 0;
        array(out, values, [&](auto h) {
            out << "{\"order\":" << ++order << ",\"sin_deg\":";
            optional_number(out, h.sin_deg);
            out << ",\"cos_deg\":";
            optional_number(out, h.cos_deg);
            out << '}';
        });
    };
    if (b.trim) {
        const auto& t = *b.trim;
        out << ",\"trim\":{\"sin_gain\":";
        optional_number(out, t.sin_gain);
        out << ",\"cos_gain\":";
        optional_number(out, t.cos_gain);
        out << ",\"sin_offset_v\":";
        optional_number(out, t.sin_offset_v);
        out << ",\"cos_offset_v\":";
        optional_number(out, t.cos_offset_v);
        out << ",\"bias_deg\":";
        optional_number(out, t.bias_deg);
        out << ",\"error\":";
        harmonics(t.error);
        out << '}';
    }
    if (b.pickup) {
        const auto& p = *b.pickup;
        out << ",\"pickup\":{\"capacitance_pf\":";
        optional_number(out, p.capacitance_pf);
        out << ",\"slew_v_per_us\":";
        optional_number(out, p.slew_v_per_us);
        out << ",\"impedance_ohm\":";
        optional_number(out, p.impedance_ohm);
        out << ",\"settling_us\":";
        optional_number(out, p.settling_us);
        out << ",\"signal_vpk\":";
        optional_number(out, p.signal_vpk);
        out << '}';
    }
    out << ",\"delays\":";
    array(out, a.delays, [&](const auto& d) {
        out << "{\"delay_us\":" << d.delay_us << ",\"raw_peak_deg\":" << d.raw_peak_deg
            << ",\"raw_rms_deg\":" << d.raw_rms_deg << ",\"peak_deg\":" << d.peak_deg
            << ",\"rms_deg\":" << d.rms_deg << ",\"mechanical_peak_deg\":" << d.mechanical_peak_deg
            << ",\"mechanical_rms_deg\":" << d.mechanical_rms_deg << ",\"peak_counts\":" << d.peak_counts
            << ",\"pickup_deg\":" << d.pickup_deg << ",\"margin_deg\":" << d.margin_deg << ",\"pass\":" << d.pass
            << ",\"fit\":";
        harmonics(d.fit);
        out << ",\"residuals\":";
        array(out, d.samples, [&](const auto& r) {
            out << "{\"id\":" << quote(r.id) << ",\"reference_deg\":" << r.reference_deg
                << ",\"raw_deg\":" << r.raw_deg << ",\"corrected_deg\":" << r.corrected_deg
                << ",\"mechanical_deg\":" << r.mechanical_deg << ",\"counts\":" << r.counts << '}';
        });
        out << '}';
    });
    out << '}';
    return out.str();
}

std::string to_html(const Coupling& c) {
    auto out = stream();
    out << "<tr><th>Gap (mm)</th><th>Quadrature error (electrical_deg)</th><th>SIN THD</th><th>COS THD</th></tr>";
    for (const auto& s : c.spectra)
        out << "<tr><td>" << s.air_gap_mm << "</td><td>" << s.quadrature_error_deg << "</td><td>" << s.sin_thd
            << "</td><td>" << s.cos_thd << "</td></tr>";
    return html("Inductive coupling", c.verdict, out.str(), to_json(c));
}

std::string to_html(const Assessment& a) {
    auto out = stream();
    out << "<tr><th>Delay (us)</th><th>Peak (electrical_deg)</th><th>RMS (electrical_deg)</th>"
           "<th>Peak (mechanical_deg)</th><th>Pickup (deg)</th><th>Margin (deg)</th><th>Pass</th></tr>";
    for (const auto& d : a.delays)
        out << "<tr><td>" << d.delay_us << "</td><td>" << d.peak_deg << "</td><td>" << d.rms_deg << "</td><td>"
            << d.mechanical_peak_deg << "</td><td>" << d.pickup_deg << "</td><td>" << d.margin_deg << "</td><td>"
            << d.pass << "</td></tr>";
    return html("Cyclic sensor residuals", a.verdict, out.str(), to_json(a));
}
} // namespace kr::inductive_sensor

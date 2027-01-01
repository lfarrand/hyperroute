// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_bench_multimodal_diag.hpp"

#include "kr/cascaded_tdr_correlator.hpp"
#include "kr/inductor_stray_nearfield.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr::bench_diag {
namespace {
using Matrix = std::array<double, 9>;
constexpr double infinity = std::numeric_limits<double>::infinity();

bool finite(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

double denominator(const Matrix& h, Vec2 p) { return h[6] * p.x + h[7] * p.y + h[8]; }

Vec2 map_point(const Matrix& h, Vec2 p) {
    const double w = denominator(h, p);
    return {(h[0] * p.x + h[1] * p.y + h[2]) / w, (h[3] * p.x + h[4] * p.y + h[5]) / w};
}

Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix out{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) out[3 * i + j] += a[3 * i + k] * b[3 * k + j];
    return out;
}

// One-sided Jacobi SVD. Rotate A itself, avoiding the squared condition
// number of A^T A. Column order and sweep limit are fixed even for ties.
template <std::size_t N> struct Svd {
    using Row = std::array<double, N>;
    std::vector<Row> a;
    std::array<Row, N> v{};
    Row square{};

    bool solve() {
        for (std::size_t i = 0; i < N; ++i) v[i][i] = 1;
        for (int sweep = 0; sweep < 64; ++sweep) {
            bool changed = false;
            for (std::size_t i = 0; i < N; ++i)
                for (std::size_t j = i + 1; j < N; ++j) {
                    double x = 0, y = 0, z = 0;
                    for (const auto& r : a) {
                        x += r[i] * r[i];
                        y += r[j] * r[j];
                        z += r[i] * r[j];
                    }
                    if (std::abs(z) <= 1e-14 * std::sqrt(x * y) || std::min(x, y) < 1e-30) continue;
                    const double tau = (y - x) / (2 * z);
                    const double t = std::copysign(1.0, tau) / (std::abs(tau) + std::sqrt(1 + tau * tau));
                    const double c = 1 / std::sqrt(1 + t * t), s = c * t;
                    auto rotate = [&](Row& r) {
                        const double u = r[i];
                        r[i] = c * u - s * r[j];
                        r[j] = s * u + c * r[j];
                    };
                    for (auto& r : a) rotate(r);
                    for (auto& r : v) rotate(r);
                    changed = true;
                }
            if (!changed) {
                for (const auto& r : a)
                    for (std::size_t i = 0; i < N; ++i) square[i] += r[i] * r[i];
                return true;
            }
        }
        return false;
    }
};

struct Frame {
    Vec2 center{};
    double scale = 0;

    Vec2 normalize(Vec2 p) const { return (p - center) * scale; }

    Matrix forward() const { return {scale, 0, -center.x * scale, 0, scale, -center.y * scale, 0, 0, 1}; }

    Matrix inverse() const { return {1 / scale, 0, center.x, 0, 1 / scale, center.y, 0, 0, 1}; }
};

Frame frame(std::span<const Fiducial> points, Vec2 Fiducial::* member) {
    Frame f;
    for (const auto& p : points) f.center = f.center + p.*member;
    f.center = f.center * (1.0 / points.size());
    double distance = 0;
    for (const auto& p : points) distance += norm(p.*member - f.center);
    if (distance > 0) f.scale = std::sqrt(2.0) * points.size() / distance;
    return f;
}

// Minimize forward transfer error, fixing the largest coefficient instead
// of assuming h33 != 0. Backtracking never accepts a worse fit.
double error(const Matrix& h, std::span<const Fiducial> points) {
    double sum = 0;
    for (const auto& p : points) {
        const Vec2 d = map_point(h, p.pixel) - p.mm;
        sum += dot(d, d);
    }
    return sum;
}

bool refine(Matrix& h, std::span<const Fiducial> points) {
    const auto pivot =
        std::max_element(h.begin(), h.end(), [](double x, double y) { return std::abs(x) < std::abs(y); });
    std::array<int, 8> free{};
    for (int k = 0, j = 0; k < 9; ++k)
        if (&h[k] != &*pivot) free[j++] = k;
    for (int step = 0; step < 12; ++step) {
        Svd<8> jac;
        std::vector<double> rhs;
        for (const auto& p : points) {
            const auto [x, y] = p.pixel;
            const double w = denominator(h, p.pixel);
            if (std::abs(w) < 1e-10) return false;
            const auto [u, v] = map_point(h, p.pixel);
            auto row = [&](const Matrix& gradient, double d) {
                auto& r = jac.a.emplace_back();
                for (int i = 0; i < 8; ++i) r[i] = gradient[free[i]] / w;
                rhs.push_back(d);
            };
            row({x, y, 1, 0, 0, 0, -u * x, -u * y, -u}, p.mm.x - u);
            row({0, 0, 0, x, y, 1, -v * x, -v * y, -v}, p.mm.y - v);
        }
        if (!jac.solve()) return false;
        const auto [lo, hi] = std::minmax_element(jac.square.begin(), jac.square.end());
        if (!(*lo > 1e-16 * *hi)) return false;
        std::array<double, 8> delta{};
        for (int i = 0; i < 8; ++i) {
            double dot_product = 0;
            for (std::size_t j = 0; j < rhs.size(); ++j) dot_product += jac.a[j][i] * rhs[j];
            for (int k = 0; k < 8; ++k) delta[k] += jac.v[k][i] * (dot_product / jac.square[i]);
        }
        const double before = error(h, points);
        bool improved = false;
        for (double scale = 1; scale >= 1.0 / 128; scale *= 0.5) {
            Matrix candidate = h;
            for (int k = 0; k < 8; ++k) candidate[free[k]] += delta[k] * scale;
            if (error(candidate, points) < before) {
                h = candidate;
                improved = true;
                break;
            }
        }
        if (!improved) break;
    }
    return true;
}
} // namespace

std::optional<Vec2> Registration::project(Vec2 pixel) const {
    if (status != RegistrationStatus::Aligned || !(denominator(h_, pixel) > 0)) return {};
    const Vec2 mm = map_point(h_, pixel);
    if (!finite(mm)) return {};
    return mm;
}

Registration register_image(std::span<const Fiducial> points, double limit) {
    Registration result;
    result.residuals_mm.assign(points.size(), infinity);
    if (points.size() < 4) return result;
    std::set<std::pair<double, double>> image, board;
    for (const auto& p : points)
        if (!finite(p.pixel) || !finite(p.mm) || !image.emplace(p.pixel.x, p.pixel.y).second ||
            !board.emplace(p.mm.x, p.mm.y).second)
            return result;
    const Frame from = frame(points, &Fiducial::pixel), to = frame(points, &Fiducial::mm);
    if (!(from.scale > 0 && to.scale > 0 && std::isfinite(from.scale) && std::isfinite(to.scale)))
        return result;
    Svd<9> dlt;
    std::vector<Fiducial> normalized;
    for (const auto& p : points) {
        const Vec2 a = from.normalize(p.pixel), b = to.normalize(p.mm);
        normalized.push_back({a, b});
        dlt.a.push_back({a.x, a.y, 1, 0, 0, 0, -b.x * a.x, -b.x * a.y, -b.x});
        dlt.a.push_back({0, 0, 0, a.x, a.y, 1, -b.y * a.x, -b.y * a.y, -b.y});
    }
    if (!dlt.solve()) return result;
    auto values = dlt.square;
    const auto axis = std::min_element(values.begin(), values.end()) - values.begin();
    std::sort(values.begin(), values.end());
    // Require eight independent constraints and a separated null direction.
    if (!(values[1] > 1e-16 * values[8] && values[0] < 0.99 * values[1])) return result;
    Matrix h{};
    for (int k = 0; k < 9; ++k) h[k] = dlt.v[k][axis];
    if (!refine(h, normalized)) return result;
    const double det = h[0] * (h[4] * h[8] - h[5] * h[7]) - h[1] * (h[3] * h[8] - h[5] * h[6]) +
                       h[2] * (h[3] * h[7] - h[4] * h[6]);
    if (std::abs(det) < 1e-10) return result;
    if (h[8] < 0)
        for (double& v : h) v = -v;
    result.h_ = multiply(to.inverse(), multiply(h, from.forward()));
    double sum = 0, peak = 0;
    bool same_side = true;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto& p = points[i];
        same_side &= denominator(result.h_, p.pixel) > 1e-10;
        const double d = norm(map_point(result.h_, p.pixel) - p.mm);
        if (!std::isfinite(d)) return result;
        result.residuals_mm[i] = d;
        peak = std::max(peak, d);
        sum += d * d;
    }
    result.max_residual_mm = peak;
    result.rms_residual_mm = std::sqrt(sum / points.size());
    if (same_side && std::isfinite(limit) && peak <= limit) result.status = RegistrationStatus::Aligned;
    return result;
}

namespace {
void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid bench capture or board binding");
}

std::string_view header(Format f) {
    switch (f) {
    case Format::Scope:
        return "time_s,voltage_v";
    case Format::TdrTime:
        return "time_s,z_ohm";
    case Format::TdrDistance:
        return "distance_mm,z_ohm";
    case Format::NearField:
        return "x_mm,y_mm,field_dbuv_m,freq_mhz";
    default:
        throw std::invalid_argument("Expected waveform or field scan");
    }
}
} // namespace

std::vector<Sample> parse_csv(Format format, std::string_view input) {
    std::vector<Sample> rows;
    std::istringstream csv{std::string(input)};
    std::string line;
    require(bool(std::getline(csv, line)));
    auto strip = [](std::string& s) {
        s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == ' ' || c == '\t' || c == '\r'; }),
                s.end());
    };
    strip(line);
    require(line == header(format));
    while (std::getline(csv, line)) {
        if (line.find_first_not_of(" \t\r") == line.npos) continue;
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        Sample s{};
        char comma;
        auto field = [&](double& d) {
            require(bool(row >> comma) && comma == ',' && bool(row >> d) && std::isfinite(d));
        };
        require(bool(row >> s.x) && std::isfinite(s.x));
        field(s.y);
        if (format == Format::NearField) {
            field(s.field_dbuv_m);
            field(s.freq_mhz);
        }
        require((row >> std::ws).eof());
        rows.push_back(s);
    }
    require(!rows.empty());
    return rows;
}

namespace {
bool on_board(const Board& b, Vec2 p) {
    if (!finite(p)) return false;
    bool inside = false;
    for (const auto& poly : b.boundaries)
        if (point_in_polygon(p, poly)) inside = !inside;
    return inside && std::none_of(b.cutouts.begin(), b.cutouts.end(),
                                  [&](const Shape& s) { return point_in_shape(p, s); });
}

const Part* part_for(const Design& d, const std::string& ref) {
    for (const auto& p : d.parts)
        if (p.ref == ref && !ref.empty() && !p.sheet.empty() && !p.symbol.empty()) return &p;
    return nullptr;
}

bool connected(const Board& b, int net) {
    return net >= 0 && static_cast<std::size_t>(net) < b.nets.size() && !b.nets[net].name.empty();
}

Target target(const Board& b, const Part& part, const Pad& pad, int layer, Feature feature,
              std::size_t index) {
    return {feature, index,       layer,      pad.ref,
            pad.pin, part.symbol, part.sheet, connected(b, pad.net) ? b.nets[pad.net].name : ""};
}

double wire_distance(const FixedWire& wire, Vec2 p) {
    double best = infinity;
    for (std::size_t i = 1; i < wire.pts.size(); ++i)
        best = std::min(best, dist_point_segment(p, wire.pts[i - 1], wire.pts[i]));
    return std::max(0.0, best - wire.width / 2);
}

Shape pour(const Plane& plane) { return Shape::polygon(plane.outline, plane.windows); }

// Resolve a copper hit to a real endpoint of that net. For a wire prefer its
// launch pad, so the schematic probe remains stable along the entire path.
std::optional<Target> endpoint(const Design& d, Feature feature, std::size_t index, int layer, int net,
                               Vec2 p) {
    const auto& b = d.board;
    std::optional<Target> result;
    double best = infinity;
    if (connected(b, net))
        for (const auto& pad : b.pads) {
            if (pad.net != net || pad.pin.empty()) continue;
            if (feature == Feature::Wire &&
                std::none_of(pad.copper.begin(), pad.copper.end(), [&](const auto& copper) {
                    return (copper.layer == -1 || copper.layer == layer) && point_in_shape(p, copper.shape);
                }))
                continue;
            const auto* part = part_for(d, pad.ref);
            const double distance = norm(pad.pos - p);
            if (part && distance < best) {
                result = target(b, *part, pad, layer, feature, index);
                best = distance;
            }
        }
    return result;
}

std::optional<Target> locate(const Design& d, const Capture& c, Vec2 p, bool thermal) {
    const Board& b = d.board;
    if (!on_board(b, p)) return {};
    double best = infinity;
    std::optional<Target> hit;
    auto consider = [&](double distance, const std::optional<Target>& candidate) {
        if (candidate && distance <= c.tolerance_mm * 1000 && distance < best) {
            hit = candidate;
            best = distance;
        }
    };
    for (std::size_t i = 0; i < b.pads.size(); ++i) {
        const auto& pad = b.pads[i];
        for (const auto& s : pad.copper) {
            if (s.layer != -1 && s.layer != c.layer) continue;
            const double distance = dist_point_shape(p, s.shape);
            if (distance >= best || distance > c.tolerance_mm * 1000) continue;
            if (const auto* part = part_for(d, pad.ref))
                consider(distance, target(b, *part, pad, c.layer, Feature::Pad, i));
        }
    }
    if (thermal)
        for (std::size_t i = 0; i < d.parts.size(); ++i) {
            const auto& part = d.parts[i];
            if (!part.body_um || part.layer != c.layer) continue;
            const double distance = dist_point_shape(p, *part.body_um);
            if (distance >= best || distance > c.tolerance_mm * 1000 || !part_for(d, part.ref)) continue;
            const Pad* nearest = nullptr;
            for (const auto& pad : b.pads)
                if (pad.ref == part.ref && (!nearest || norm(pad.pos - p) < norm(nearest->pos - p)))
                    nearest = &pad;
            if (nearest) consider(distance, target(b, part, *nearest, c.layer, Feature::Package, i));
        }
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const auto& w = b.fixed_wires[i];
        if (w.layer != c.layer || w.pts.size() < 2) continue;
        const double distance = wire_distance(w, p);
        if (distance < best && distance <= c.tolerance_mm * 1000)
            consider(distance, endpoint(d, Feature::Wire, i, c.layer, w.net, w.pts.front()));
    }
    for (std::size_t i = 0; i < b.planes.size(); ++i) {
        const auto& plane = b.planes[i];
        if (plane.layer == c.layer && point_in_shape(p, pour(plane)))
            consider(0, endpoint(d, Feature::Pour, i, c.layer, plane.net, p));
    }
    return hit;
}

Finding finding(Kind kind, Vec2 mm, const Target& t) {
    Finding f{};
    f.kind = kind;
    f.mm = mm;
    f.target = t;
    return f;
}

void thermal(const Design& d, const Capture& c, Diagnosis& out) {
    require(c.thermal.size() == c.width * c.height && std::isfinite(c.ambient_c) &&
            std::isfinite(c.min_delta_c) && c.min_delta_c >= 0 && std::isfinite(c.c_per_unit) &&
            c.c_per_unit != 0 && std::isfinite(c.offset_c));
    auto temperature = [&](std::size_t i) { return c.thermal[i] * c.c_per_unit + c.offset_c; };
    std::vector<bool> visited(c.thermal.size());
    std::vector<std::size_t> region;
    auto visit = [&](std::size_t i) {
        if (visited[i]) return;
        visited[i] = true;
        if (std::isfinite(temperature(i)) && temperature(i) - c.ambient_c >= c.min_delta_c)
            region.push_back(i);
    };
    for (std::size_t i = 0; i < c.thermal.size(); ++i) {
        region.clear();
        visit(i);
        if (region.empty()) continue;
        std::size_t peak = i;
        for (std::size_t j = 0; j < region.size(); ++j) {
            const auto k = region[j];
            if (temperature(k) > temperature(peak)) peak = k;
            if (k % c.width) visit(k - 1);
            if (k % c.width + 1 < c.width) visit(k + 1);
            if (k >= c.width) visit(k - c.width);
            if (k < c.thermal.size() - c.width) visit(k + c.width);
        }
        auto mm = out.registration->project({double(peak % c.width), double(peak / c.width)});
        if (!mm) continue;
        auto hit = locate(d, c, *mm * 1000, true);
        if (!hit) continue;
        auto f = finding(Kind::HotCopper, *mm, *hit);
        f.pixel = Vec2{double(peak % c.width), double(peak / c.width)};
        f.peak_c = temperature(peak);
        f.delta_T_c = *f.peak_c - c.ambient_c;
        f.region_pixels = region.size();
        if (hit->feature == Feature::Pad || hit->feature == Feature::Package) {
            const auto& part = *part_for(d, hit->ref);
            switch (part.role) {
            case Role::Ldo:
                f.kind = Kind::HotLdo;
                break;
            case Role::Inductor:
                f.kind = Kind::HotInductor;
                break;
            case Role::Shunt:
                f.kind = Kind::HotShunt;
                break;
            default:
                f.kind = Kind::HotPart;
                break;
            }
            if (part.rating_c) f.margin_c = *part.rating_c - *f.peak_c;
        }
        out.findings.push_back(std::move(f));
    }
}

void optical(const Design& d, const Capture& c, Diagnosis& out) {
    require(c.max_bridge_gap_mm >= 0 && std::isfinite(c.max_bridge_gap_mm));
    const auto& b = d.board;
    for (const auto& box : c.defects) {
        const auto [x, y, u, v] = box.pixels;
        if (!(x >= 0 && y >= 0 && x < u && y < v && u <= c.width && v <= c.height)) continue;
        std::vector<Vec2> corners;
        for (Vec2 px : std::array<Vec2, 4>{{{x, y}, {u, y}, {u, v}, {x, v}}})
            if (auto mm = out.registration->project(px)) corners.push_back(*mm * 1000);
        auto center = out.registration->project({(x + u) / 2, (y + v) / 2});
        if (corners.size() != 4 || !center || !on_board(b, *center * 1000)) continue;
        const Shape area = Shape::polygon(corners);

        struct Contact {
            Target hit;
            const Shape* shape;
        };

        std::vector<Contact> pads;
        bool unbound = false;
        for (std::size_t i = 0; i < b.pads.size(); ++i) {
            const Pad& pad = b.pads[i];
            for (const auto& s : pad.copper) {
                if ((s.layer == -1 || s.layer == c.layer) &&
                    dist_shape_shape(area, s.shape) <= 1000 * c.tolerance_mm) {
                    if (const auto* part = part_for(d, pad.ref))
                        pads.push_back({target(b, *part, pad, c.layer, Feature::Pad, i), &s.shape});
                    else
                        unbound = true;
                    break;
                }
            }
        }
        if (unbound) continue;
        const auto at = *center * 1000;
        if (pads.empty()) {
            // A missing large package can leave a pad-free region at its centre.
            if (box.kind == Kind::Missing) {
                auto hit = locate(d, c, at, true);
                if (hit && hit->feature == Feature::Package)
                    out.findings.push_back(finding(box.kind, *center, *hit));
            }
            continue;
        }
        auto f = finding(box.kind, *center, pads.front().hit);
        f.pixel = Vec2{(x + u) / 2, (y + v) / 2};
        const auto& t = f.target;
        if (box.kind == Kind::Bridge) {
            if (pads.size() != 2 || t.net.empty() || pads[1].hit.net.empty() || t.net == pads[1].hit.net)
                continue;
            // A large box that grazes the pads cannot move the marker away from the gap.
            const double gap = dist_shape_shape(*pads[0].shape, *pads[1].shape);
            if (gap > 1000 * c.max_bridge_gap_mm ||
                dist_point_shape(at, *pads[0].shape) + dist_point_shape(at, *pads[1].shape) >
                    gap + 2000 * c.tolerance_mm + kZeroGap)
                continue;
            f.other = pads[1].hit;
        } else {
            if (std::any_of(pads.begin(), pads.end(), [&](const Contact& p) { return p.hit.ref != t.ref; }))
                continue;
            const auto& part = *part_for(d, t.ref);
            if (part.layer != c.layer) continue;
            Box footprint;
            for (const auto& contact : pads) footprint.add(contact.shape->bbox());
            if (!footprint.inflated(1000 * c.tolerance_mm).contains(at) &&
                (!part.body_um || dist_point_shape(at, *part.body_um) > 1000 * c.tolerance_mm))
                continue;
            if (box.kind == Kind::Tombstone) {
                if (part.role != Role::Passive ||
                    std::count_if(b.pads.begin(), b.pads.end(),
                                  [&](const Pad& p) { return p.ref == t.ref; }) != 2)
                    continue;
            } else if (box.kind == Kind::Reversed) {
                if (part.role != Role::Polarized && part.role != Role::Ldo) continue;
                auto pin =
                    std::find_if(pads.begin(), pads.end(), [](const Contact& p) { return p.hit.pin == "1"; });
                if (pin == pads.end()) continue;
                f.target = pin->hit;
            } else if (box.kind != Kind::Missing)
                continue;
        }
        out.findings.push_back(std::move(f));
    }
}

// Distance is measured along the routed polyline, never a straight chord.
std::optional<Vec2> along(const FixedWire& w, double distance_mm) {
    if (!(distance_mm >= 0)) return {};
    double left = distance_mm * 1000;
    for (std::size_t i = 1; i < w.pts.size(); ++i) {
        const Vec2 a = w.pts[i - 1], delta = w.pts[i] - a;
        const double length = norm(delta);
        if (length > 0 && left <= length + kZeroGap)
            return (a + delta * std::min(1.0, left / length)) * 0.001;
        left -= length;
    }
    return {};
}

void scope(const Design& d, const Capture& c, const Target& t, Diagnosis& out) {
    require(c.high_v > c.low_v && std::isfinite(c.high_v - c.low_v) && c.min_overshoot_percent >= 0 &&
            std::isfinite(c.min_overshoot_percent));
    const auto mm = along(d.board.fixed_wires[c.wire], c.probe_distance_mm);
    if (!mm || !on_board(d.board, *mm * 1000)) return;
    const double swing = c.high_v - c.low_v;
    auto crossing = [&](double level) -> std::optional<double> {
        for (std::size_t i = 1; i < c.samples.size(); ++i) {
            const auto a = c.samples[i - 1], b = c.samples[i];
            if (a.y < level && b.y >= level) return a.x + (b.x - a.x) * (level - a.y) / (b.y - a.y);
        }
        return {};
    };
    const auto start = crossing(c.low_v + 0.1 * swing), end = crossing(c.low_v + 0.9 * swing);
    if (!start || !end || *end <= *start) return;
    double peak = c.high_v;
    std::vector<double> maxima;
    for (std::size_t i = 1; i + 1 < c.samples.size(); ++i) {
        const auto s = c.samples[i];
        if (s.x >= *end && s.y > c.high_v && s.y > c.samples[i - 1].y && s.y >= c.samples[i + 1].y) {
            maxima.push_back(s.x);
            peak = std::max(peak, s.y);
        }
    }
    const double overshoot = (peak - c.high_v) / swing * 100;
    if (maxima.empty() || overshoot < c.min_overshoot_percent) return;
    auto f = finding(maxima.size() > 1 ? Kind::Ringing : Kind::Overshoot, *mm, t);
    f.overshoot_percent = overshoot;
    f.rise_time_s = *end - *start;
    if (maxima.size() > 1) f.frequency_hz = (maxima.size() - 1) / (maxima.back() - maxima.front());
    f.distance_mm = c.probe_distance_mm;
    out.findings.push_back(std::move(f));
}

void signals(const Design& d, const Capture& c, Diagnosis& out) {
    const auto& b = d.board;
    require(!c.samples.empty());
    ProbeRegistration probe{};
    probe.offset_mm = c.probe_offset_mm;
    probe.angle_deg = c.probe_angle_deg;
    require(finite(probe.offset_mm) && std::isfinite(probe.angle_deg));
    double last = -infinity;
    for (auto s : c.samples) {
        require(finite({s.x, s.y}));
        if (c.format == Format::NearField) {
            require(std::isfinite(c.min_field_dbuv_m) && std::isfinite(s.field_dbuv_m) && s.freq_mhz > 0 &&
                    std::isfinite(s.freq_mhz * 1e6));
            if (s.field_dbuv_m < c.min_field_dbuv_m) continue;
            const Vec2 mm = probe.board_mm({s.x, s.y});
            auto hit = locate(d, c, mm * 1000, false);
            if (!hit) continue;
            auto f = finding(Kind::Field, mm, *hit);
            f.frequency_hz = s.freq_mhz * 1e6;
            f.field_dbuv_m = s.field_dbuv_m;
            out.findings.push_back(std::move(f));
        } else {
            require(s.x > last);
            last = s.x;
        }
    }
    if (c.format == Format::NearField) return;
    require(c.wire < b.fixed_wires.size());
    const auto& w = b.fixed_wires[c.wire];
    require(w.pts.size() >= 2 && w.width > 0 && w.layer == c.layer);
    auto t = endpoint(d, Feature::Wire, c.wire, w.layer, w.net, w.pts.front());
    if (!t) return;
    if (c.format == Format::Scope) return scope(d, c, *t, out);
    require((c.format == Format::TdrTime || c.format == Format::TdrDistance) && c.nominal_ohm > 0 &&
            std::isfinite(c.nominal_ohm) && c.min_deviation_ohm > 0 && std::isfinite(c.min_deviation_ohm) &&
            c.eps_eff >= 1 && std::isfinite(c.eps_eff));
    std::optional<Shape> reference;
    if (c.reference_plane) {
        require(*c.reference_plane < b.planes.size());
        const auto& plane = b.planes[*c.reference_plane];
        require(plane.layer != w.layer && connected(b, plane.net) && plane.net != w.net);
        reference = pour(plane);
    }
    TdrRoute route{};
    double end_ps = 0;
    if (c.format == Format::TdrTime) {
        require(c.tdr_rise_ps > 0 && std::isfinite(c.tdr_rise_ps));
        route.reference_ohm = route.load_ohm = c.nominal_ohm;
        route.velocity_uncertainty_fraction = 0;
        const auto point = [&](Vec2 p) {
            return TdrPoint{p.x * .001, p.y * .001, b.layers[w.layer].name, std::to_string(c.wire)};
        };
        route.end = point(w.pts.back());
        for (std::size_t i = 1; i < w.pts.size(); ++i) {
            const double length = norm(w.pts[i] - w.pts[i - 1]) * .001;
            if (length > 0) {
                const double ps_mm = std::sqrt(c.eps_eff) / .299792458;
                route.sections.push_back({point(w.pts[i - 1]), length, ps_mm, c.nominal_ohm});
                end_ps += 2 * length * ps_mm;
            }
        }
    }
    // Keep one peak per contiguous impedance excursion of the same sign.
    for (std::size_t i = 0; i < c.samples.size();) {
        const auto first = c.samples[i++];
        const double delta = first.y - c.nominal_ohm;
        if (std::abs(delta) < c.min_deviation_ohm) continue;
        Sample peak = first;
        while (i < c.samples.size()) {
            const double next = c.samples[i].y - c.nominal_ohm;
            if (std::abs(next) < c.min_deviation_ohm || (delta < 0) != (next < 0)) break;
            if (std::abs(next) > std::abs(peak.y - c.nominal_ohm)) peak = c.samples[i];
            ++i;
        }
        double distance = peak.x;
        if (c.format == Format::TdrTime) {
            // Item 802 can snap an echo beyond the end to the last pad for display.
            // A bench observation must lie on the measured path.
            const double time_ps = peak.x * 1e12;
            if (time_ps > end_ps) continue;
            auto echo = locate_echo(route, time_ps, c.tdr_rise_ps);
            if (!echo) continue;
            distance = echo->distance_mm;
        }
        const auto mm = along(w, distance);
        if (!mm || !on_board(b, *mm * 1000)) continue;
        const bool gap = reference && !point_in_shape(*mm * 1000, *reference);
        auto f = finding(gap ? Kind::ReturnGap : Kind::Impedance, *mm, *t);
        f.distance_mm = distance;
        f.z_ohm = peak.y;
        out.findings.push_back(std::move(f));
    }
}

// Model responses can only corroborate a trusted finding. Check identity
// jointly, not as independent lookups in the refdes and net tables.
void corroborate(const Design& d, const Capture& c, const LocalCritique& local, Diagnosis& out) {
    std::optional<std::vector<Claim>> claims;
    try {
        claims = local(c, *out.registration, out.findings);
    } catch (const std::exception&) {
        return; // Worker failure preserves deterministic evidence and proposals.
    }
    if (!claims) return;
    for (const auto& claim : *claims) {
        const auto point = claim.mm * 1000;
        // A tolerated shift must not jump across a copper gap to another object.
        const auto hit = c.format == Format::Thermal ? locate(d, c, point, true) : std::nullopt;
        auto match = std::find_if(out.findings.begin(), out.findings.end(), [&](const Finding& f) {
            const auto& t = f.target;
            return claim.kind == f.kind && t.layer == claim.layer && claim.ref == t.ref &&
                   !claim.net.empty() && claim.net == t.net && norm(claim.mm - f.mm) <= c.tolerance_mm &&
                   on_board(d.board, point) &&
                   (c.format == Format::Optical ? norm(claim.mm - f.mm) <= kZeroGap * .001 :
                    (hit && hit->feature == t.feature && hit->index == t.index && hit->net == t.net));
        });
        if (match == out.findings.end())
            ++out.rejected_ungrounded_vlm_claims;
        else {
            match->corroborated = true;
            out.fallback_mode = FallbackMode::CorroboratedByLocalVision;
        }
    }
}

namespace studio = ai_autofix_studio;
using Discipline = studio::Discipline;

struct Remedy {
    const char* operation;
    Discipline discipline;
    bool schematic = false;
};

Remedy remedy(Kind kind) {
    switch (kind) {
    case Kind::HotLdo:
        return {"extend_regulator_pour_and_add_thermal_vias", Discipline::Thermal};
    case Kind::HotInductor:
        return {"select_higher_saturation_current_inductor", Discipline::Thermal, true};
    case Kind::HotShunt:
        return {"increase_shunt_power_rating", Discipline::Thermal, true};
    case Kind::HotPart:
        return {"add_thermal_via_array", Discipline::Thermal};
    case Kind::HotCopper:
        return {"widen_hot_copper", Discipline::Thermal};
    case Kind::Bridge:
        return {"increase_solder_mask_dam", Discipline::DFM};
    case Kind::Tombstone:
        return {"balance_pad_thermal_reliefs", Discipline::DFM};
    case Kind::Reversed:
        return {"add_pin_1_assembly_marker", Discipline::DFM};
    case Kind::Missing:
        return {"flag_required_population", Discipline::DFM, true};
    case Kind::Ringing:
        return {"insert_series_damping_resistor", Discipline::SI, true};
    case Kind::Overshoot:
        return {"add_rc_snubber", Discipline::SI, true};
    case Kind::Impedance:
        return {"retune_trace_impedance", Discipline::SI};
    case Kind::ReturnGap:
        return {"restore_reference_copper_and_stitch_return", Discipline::SI};
    case Kind::Field:
        return {"add_return_stitching_vias", Discipline::EMC};
    }
    throw std::invalid_argument("Unknown anomaly");
}

std::string quote(std::string_view text) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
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

std::string describe(const Target& t) {
    return "{\"ref\":" + quote(t.ref) + ",\"pin\":" + quote(t.pin) + ",\"net\":" + quote(t.net) +
           ",\"symbol\":" + quote(t.symbol) + ",\"sheet\":" + quote(t.sheet) +
           ",\"layer\":" + std::to_string(t.layer) +
           ",\"feature\":" + std::to_string(static_cast<int>(t.feature)) +
           ",\"index\":" + std::to_string(t.index) + "}";
}

Eco proposal(const Design& d, const Capture& c, const Finding& f) {
    const auto action = remedy(f.kind);
    Eco eco;
    eco.schematic = action.schematic;
    auto& r = eco.request;
    auto& patch = eco.patch;
    r.board_sha256 = patch.base_sha256 = d.sha256;
    r.max_attempts = 1;
    r.scope = {f.target.ref};
    if (!f.target.net.empty()) r.scope.insert(f.target.net);
    if (f.other) {
        r.scope.insert(f.other->ref);
        r.scope.insert(f.other->net);
    }
    if (f.kind == Kind::ReturnGap) {
        const auto& reference = d.board.planes[*c.reference_plane];
        r.scope.insert(d.board.nets[reference.net].name);
    }
    patch.objects = r.scope;
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::setprecision(17) << "{\"revision\":\"B\",\"base_sha256\":" << quote(d.sha256)
         << ",\"domain\":" << quote(eco.schematic ? "Schematic" : "Copper")
         << ",\"op\":" << quote(action.operation) << ",\"x_mm\":" << f.mm.x << ",\"y_mm\":" << f.mm.y
         << ",\"target\":" << describe(f.target);
    if (f.other) json << ",\"other\":" << describe(*f.other);
    if (f.kind == Kind::Ringing) json << ",\"series_ohm\":10";
    if (f.z_ohm) json << ",\"target_ohm\":" << c.nominal_ohm;
    if (f.kind == Kind::ReturnGap) json << ",\"reference_plane\":" << *c.reference_plane;
    json << ",\"require\":{\"private_copy\":true,\"new_drc\":0,\"new_erc\":0,\"improve_target\":true}}";
    patch.operations = json.str();
    const auto um = [](double mm) {
        require(std::abs(mm) <= kMaxLengthUm / 1000);
        return static_cast<int>(std::lround(mm * 1000));
    };
    auto& t = r.target;
    t.discipline = action.discipline;
    t.refdes = f.target.ref;
    t.net = f.target.net;
    t.x_um = um(f.mm.x);
    t.y_um = um(f.mm.y);
    t.message = action.operation;
    t.finding_id = "bench/" + t.message + "/" + t.refdes + "/" + t.net + "/" + std::to_string(t.x_um) + "/" +
                   std::to_string(t.y_um);
    return eco;
}
} // namespace

std::unique_ptr<studio::AutoFix> Eco::preview(studio::Callbacks host) const {
    auto r = request;
    r.active.insert(Discipline::DRC);
    r.active.insert(Discipline::ERC);
    host.propose = [p = patch](const studio::Request&, const studio::Attempt*) { return p; };
    return std::make_unique<studio::AutoFix>(std::move(r), std::move(host));
}

Diagnosis diagnose(const Design& d, const Capture& c, const LocalCritique& local) {
    Diagnosis out;
    require(c.layer >= 0 && static_cast<std::size_t>(c.layer) < d.board.layers.size() &&
            c.tolerance_mm >= 0 && std::isfinite(c.tolerance_mm));
    if (c.format == Format::Thermal || c.format == Format::Optical) {
        out.registration = register_image(c.fiducials, c.max_allowed_residual_mm);
        if (out.registration->status != RegistrationStatus::Aligned) return out;
        require(c.height && c.width && c.width <= std::numeric_limits<std::size_t>::max() / 4 / c.height &&
                (c.rgba.empty() || c.rgba.size() == 4 * c.width * c.height));
        // A projective pole inside the image makes part of the overlay invalid.
        for (Vec2 p : std::array<Vec2, 4>{{{0, 0}, {double(c.width), 0}, {0, double(c.height)},
                                           {double(c.width), double(c.height)}}})
            if (!out.registration->project(p)) {
                out.registration->status = RegistrationStatus::Misaligned;
                return out;
            }
        if (c.format == Format::Thermal)
            thermal(d, c, out);
        else
            optical(d, c, out);
    } else
        signals(d, c, out);
    std::erase_if(out.findings, [](const Finding& f) {
        const auto unbound = [](const Target& t) { return t.pin.empty() || t.net.empty(); };
        return unbound(f.target) || (f.other && unbound(*f.other));
    });
    if (local && out.registration) corroborate(d, c, local, out);
    for (const auto& f : out.findings) out.proposals.push_back(proposal(d, c, f));
    return out;
}
} // namespace kr::bench_diag

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_radiation.hpp"

#include "board_shapes.hpp"
#include "kr/board_input.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numbers>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

constexpr double pi = std::numbers::pi;
constexpr double c = 299792458;
constexpr double z0 = 1.25663706212e-6 * c;
constexpr EmPhasor j{0, 1};
using Json = detail::JsonValue;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument("em.radiation: " + message);
}

void frequencies(const std::vector<double>& hz) {
    require(!hz.empty(), "empty sweep");
    double last = 0;
    for (double f : hz) {
        require(std::isfinite(f) && f > last, "expected increasing positive frequencies");
        last = f;
    }
}

Json parse(std::string_view data) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(data).parse(root, error)) throw std::invalid_argument(error);
    return root;
}

long long nm(double um) {
    require(std::isfinite(um) && std::abs(um) < 9e12, "invalid coordinate");
    return std::llround(1000 * um);
}

void point(std::ostream& out, EmPoint p) {
    out << '[' << nm(p[0]) << ',' << nm(p[1]) << ',' << nm(p[2]) << ']';
}

void grid_size(unsigned nt, unsigned np) {
    require(nt >= 2 && nt <= 65536 && nt % 2 == 0 && np >= 4 && np <= 65536 && np % 4 == 0,
            "need poles, equator and four principal meridians");
}

bool finite(EmPhasor v) { return std::isfinite(std::norm(v)); }

}  // namespace

std::string export_em3d_radiation(std::string_view pcb, const Em3dRadiationScene& scene) {
    frequencies(scene.frequencies_hz);
    require(!scene.feeds.empty() && (scene.boundary == "PML_8" ||
            (scene.boundary == "ABC" && (scene.order == 1 || scene.order == 2))), "boundary or port");
    require(nm(scene.padding_um) >= std::ceil(c * 1e9 / (4 * scene.frequencies_hz.front())) &&
            nm(scene.pitch_um) >= 2 && scene.copper_s_m > 0 && std::isfinite(scene.copper_s_m),
            "need quarter-wave air, finite copper and two mesh levels");
    const auto board = read_kicad_pcb(pcb);
    const auto rings = detail::density_contours(board);
    std::vector<Box> skipped;
    const auto edges = detail::board_edges(board, skipped);
    require(!rings.empty() && skipped.empty() && std::none_of(edges.begin(), edges.end(),
            [](const auto& e) { return e.mid.has_value(); }), "need closed straight board contours");
    Box bounds;
    for (const auto& ring : rings)
        for (auto q : ring) bounds.add(q);
    Em3dCutout request;
    request.box_um = bounds;
    request.boundary_padding_um = scene.padding_um;
    request.plating_um = scene.plating_um;
    for (const auto& feed : scene.feeds) request.ports.push_back(feed.terminals);
    for (const auto& load : scene.loads) request.ports.push_back(load.terminals);
    const auto raw = export_em3d_cutout(pcb, request);
    const auto cut = parse(raw).obj_val;
    require(cut.at("excluded").arr_val.empty(), "clipped conductor or counterpoise");

    std::map<std::string, std::pair<double, double>> layers;
    double depth = 0;
    for (const auto& ply : cut.at("stackup").arr_val) {
        const auto& p = ply.obj_val;
        if (p.contains("copper")) {
            const double end = depth + p.at("thickness_nm").int_val / 1000.0;
            layers.emplace(p.at("copper").str_val, std::pair{depth, end});
            depth = end;
        } else depth += p.at("height_nm").int_val / 1000.0;
    }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17)
        << R"({"schema":"kr.em3d.cutout","schema_version":2,"units":"nm","board":)" << raw
        << R"(,"boundary":")" << scene.boundary << R"(","order":)" << scene.order
        << R"(,"copper_s_m":)" << scene.copper_s_m << R"(,"pitch_nm":[)" << nm(scene.pitch_um)
        << ',' << nm(scene.pitch_um) / 2 << R"(],"origin_nm":)";
    point(out, scene.origin_um);
    out << R"(,"hz":[)";
    for (std::size_t i = 0; i < scene.frequencies_hz.size(); ++i)
        out << (i ? "," : "") << scene.frequencies_hz[i];
    out << R"(],"contours_nm":[)";
    for (std::size_t i = 0; i < rings.size(); ++i) {
        out << (i ? ",[" : "[");
        for (std::size_t k = 0; k < rings[i].size(); ++k) {
            const auto p = rings[i][k];
            out << (k ? ",[" : "[") << nm(p.x) << ',' << nm(p.y) << ']';
        }
        out << ']';
    }
    out << R"(],"mask":[)";
    EmPoint low{bounds.x0, bounds.y0, 0}, high{bounds.x1, bounds.y1, depth};
    for (std::size_t i = 0; i < board.stackup.solder_masks.size(); ++i) {
        const auto& m = board.stackup.solder_masks[i];
        require(m.thickness_um && nm(*m.thickness_um) > 0 && m.epsilon_r && *m.epsilon_r >= 1 &&
                m.loss_tangent && *m.loss_tangent >= 0 && (m.name == "F.Mask" || m.name == "B.Mask"),
                "incomplete mask " + m.name);
        const bool top = m.name == "F.Mask";
        if (top) low[2] -= *m.thickness_um;
        else high[2] += *m.thickness_um;
        out << (i ? "," : "") << R"({"side":")" << m.name << R"(","height_nm":)" << nm(*m.thickness_um)
            << R"(,"dk":)" << *m.epsilon_r << R"(,"df":)" << *m.loss_tangent << '}';
    }
    out << R"(],"objects":[)";
    auto printable = [](std::string_view value) {
        return std::none_of(value.begin(), value.end(), [](unsigned char ch) { return ch < 32; });
    };
    std::set<std::string> names;
    for (const auto& obj : scene.objects) {
        require(!obj.name.empty() && names.insert(obj.name).second &&
                printable(obj.name) && printable(obj.net) &&
                std::isfinite(obj.dk + obj.df + obj.conductivity_s_m) && obj.dk >= 1 && obj.df >= 0 &&
                obj.conductivity_s_m >= 0 && (obj.conductivity_s_m > 0) == !obj.net.empty(),
                "bad object " + obj.name);
        for (int d = 0; d < 3; ++d) {
            require(nm(obj.low_um[d]) < nm(obj.high_um[d]), "empty object " + obj.name);
            low[d] = std::min(low[d], obj.low_um[d]);
            high[d] = std::max(high[d], obj.high_um[d]);
        }
        out << (names.size() > 1 ? "," : "") << R"({"name":)" << std::quoted(obj.name)
            << R"(,"net":)" << std::quoted(obj.net) << R"(,"dk":)" << obj.dk << R"(,"df":)" << obj.df
            << R"(,"conductivity_s_m":)" << obj.conductivity_s_m << R"(,"low_nm":)";
        point(out, obj.low_um);
        out << R"(,"high_nm":)";
        point(out, obj.high_um);
        out << '}';
    }
    for (int d = 0; d < 3; ++d) {
        low[d] -= scene.padding_um;
        high[d] += scene.padding_um;
        require(scene.origin_um[d] > low[d] && scene.origin_um[d] < high[d], "phase origin outside air box");
    }
    out << R"(],"airbox_nm":[)";
    point(out, low);
    out << ',';
    point(out, high);
    out << R"(],"ports":[)";
    for (std::size_t i = 0; i < request.ports.size(); ++i) {
        const bool passive = i >= scene.feeds.size();
        const auto& feed = passive ? scene.loads[i - scene.feeds.size()] : scene.feeds[i];
        const auto& p = feed.terminals;
        const auto& s = p.signal;
        const auto& r = p.return_conductor;
        const bool modal = feed.kind == "coax" || feed.kind == "microstrip";
        require((feed.kind == "lumped" || (!passive && (feed.kind == "balanced" || modal))) &&
                (feed.kind != "coax" || feed.shell_closed) && (modal || feed.offset_um == 0) &&
                s.position_um && r.position_um && std::isfinite(feed.ohm + feed.henry + feed.farad) &&
                feed.henry >= 0 && feed.farad >= 0 && feed.ohm >= 0 &&
                (passive ? (feed.ohm > 0 || feed.henry > 0 || feed.farad > 0)
                         : (feed.ohm > 0 && feed.henry == 0 && feed.farad == 0)) &&
                nm(feed.width_um) > 0 && feed.normal >= -3 && feed.normal <= 3 && feed.normal != 0,
                "invalid mode, shell or plane " + p.name);
        const auto [s0, s1] = layers.at(s.layer);
        const auto [r0, r1] = layers.at(r.layer);
        EmPoint signal{s.position_um->x, s.position_um->y, s0 < r0 ? s1 : s0};
        EmPoint ground{r.position_um->x, r.position_um->y, r0 < s0 ? r1 : r0};
        if (s0 == r0) signal[2] = ground[2] = std::midpoint(s0, s1);
        int axis = -1;
        for (int d = 0; d < 3; ++d)
            if (nm(signal[d]) != nm(ground[d])) {
                require(axis == -1, "oblique gap " + p.name);
                axis = d;
            }
        require(axis >= 0 && axis != std::abs(feed.normal) - 1, "degenerate plane " + p.name);
        out << (i ? "," : "") << R"({"kind":")" << feed.kind << R"(","passive":)" << std::boolalpha << passive
            << R"(,"normal":)" << feed.normal << R"(,"width_nm":)" << nm(feed.width_um)
            << R"(,"ohm":)" << feed.ohm << R"(,"henry":)" << feed.henry << R"(,"farad":)" << feed.farad
            << R"(,"offset_nm":)" << nm(feed.offset_um) << R"(,"signal_nm":)";
        point(out, signal);
        out << R"(,"return_nm":)";
        point(out, ground);
        out << '}';
    }
    out << "]}\n";
    return out.str();
}

FarFieldMetrics far_field_metrics(const FarFieldGrid& g, EmPhasor s11, const RadiationPower& p) {
    const auto nt = g.theta_intervals, np = g.phi_count;
    grid_size(nt, np);
    require(g.fields.size() == (std::size_t(nt) + 1) * np && finite(s11), "incomplete sphere or S11");
    for (double w : {p.incident_w, p.accepted_w, p.resolution_w, p.loss_w.value_or(0), p.flux_w.value_or(0)})
        require(std::isfinite(w) && w >= 0, "invalid power");
    FarFieldMetrics result;
    result.s11 = s11;
    const double rho = std::abs(s11);
    result.s11_db = 20 * std::log10(rho);
    result.vswr = rho < 1 ? (1 + rho) / (1 - rho) : std::numeric_limits<double>::infinity();
    result.sphere.reserve(g.fields.size());
    const double dt = pi / nt, dp = 2 * pi / np;
    long double total = 0;
    for (unsigned t = 0; t <= nt; ++t) {
        const double theta = dt * t;
        // Exact solid angle of this cell including half-caps at the two poles.
        const double solid = dp * (std::cos(std::max(0.0, theta - dt / 2)) -
                                   std::cos(std::min(pi, theta + dt / 2)));
        for (unsigned f = 0; f < np; ++f) {
            const auto index = result.sphere.size();
            const auto [et, ep] = g.fields[index];
            const double intensity = (std::norm(et) + std::norm(ep)) / (2 * z0);
            require(std::isfinite(intensity), "nonfinite field");
            total += intensity * solid;
            auto& sample = result.sphere.emplace_back();
            sample.field = {et, ep};
            sample.theta = theta;
            sample.phi = f * dp;
            sample.watts_per_sr = intensity;
            const double cp = std::cos(sample.phi), sp = std::sin(sample.phi);
            sample.co = et * cp - ep * sp;
            sample.cross = et * sp + ep * cp;
            if (intensity > 0) {
                sample.rhcp = (et + j * ep) / std::sqrt(2.0);
                sample.lhcp = (et - j * ep) / std::sqrt(2.0);
                const double r = std::abs(*sample.rhcp), l = std::abs(*sample.lhcp);
                sample.axial_ratio_db = r == l ? std::numeric_limits<double>::infinity()
                                                : 20 * std::log10((r + l) / std::abs(r - l));
            }
            if (t == nt / 2) result.azimuth.push_back(index);
        }
    }
    auto circle = [&](std::size_t phi, auto& cut) {
        for (unsigned t = 0; t <= nt; ++t) cut.push_back(std::size_t(t) * np + phi);
        for (unsigned t = nt - 1; t > 0; --t) cut.push_back(std::size_t(t) * np + phi + np / 2);
    };
    circle(0, result.e_plane);
    circle(np / 4, result.h_plane);
    result.radiated_w = static_cast<double>(total);
    const double rad = result.radiated_w;
    const double mismatch = 1 - std::norm(s11);
    if (rad > 0)
        for (auto& s : result.sphere) s.directivity = 4 * pi * (s.watts_per_sr / rad);
    if (rho > 1 || p.accepted_w > p.incident_w) {
        result.gain = FdtdGain::invalid_port;
        return result;
    }
    if (p.accepted_w <= p.resolution_w || rad == 0) return result;
    const double budget = p.accepted_w - p.loss_w.value_or(0);
    if (rad > p.accepted_w * (1 + 1e-12) || budget < 0 ||
        std::abs(p.accepted_w - p.incident_w * mismatch) > 0.05 * p.accepted_w ||
        (p.loss_w && std::abs(rad - budget) > 0.05 * budget) ||
        (p.flux_w && std::abs(rad - *p.flux_w) > 0.05 * *p.flux_w)) {
        result.gain = FdtdGain::imbalance;
        return result;
    }
    if (!p.loss_w || !p.calibrated || !p.converged) return result;
    result.gain = FdtdGain::valid;
    result.eta_rad = std::min(1.0, rad / p.accepted_w);
    result.eta_tot = *result.eta_rad * mismatch;
    for (auto& s : result.sphere) {
        s.ieee_gain = *s.directivity * *result.eta_rad;
        s.realized_gain = *s.directivity * *result.eta_tot;
        if (s.rhcp) {
            const double scale = 4 * pi * *result.eta_tot / (2 * z0 * rad);
            s.rhcp_gain = scale * std::norm(*s.rhcp);
            s.lhcp_gain = scale * std::norm(*s.lhcp);
        }
    }
    return result;
}

ImpedanceBands impedance_bands(const std::vector<double>& hz, const std::vector<EmPhasor>& s11) {
    frequencies(hz);
    require(hz.size() == s11.size() && std::all_of(s11.begin(), s11.end(), finite), "bad S11 sweep");
    auto bands = [&](double db) {
        const double limit = std::pow(10.0, db / 20);
        std::vector<ImpedanceBand> result;
        double start = hz.front();
        for (std::size_t i = 1; i < hz.size(); ++i) {
            const double a = std::abs(s11[i-1]), b = std::abs(s11[i]);
            if ((a <= limit) == (b <= limit)) continue;
            const double edge = std::lerp(hz[i-1], hz[i], (limit - a) / (b - a));
            if (b <= limit) start = edge;
            else result.push_back({start, edge});
        }
        if (std::abs(s11.back()) <= limit) result.push_back({start, hz.back()});
        return result;
    };
    return {bands(-10), bands(-6)};
}

UwbResponse uwb_response(const std::vector<double>& hz, const std::vector<EmPhasor>& h,
                         const std::vector<EmPhasor>& pulse) {
    frequencies(hz);
    const auto n = hz.size();
    require(n >= 3 && h.size() == n && pulse.size() == n, "need aligned UWB spectra");
    const double df = hz[1] - hz[0];
    UwbResponse result{};
    double input = 0, output = 0;
    for (std::size_t i = 0; i < n; ++i) {
        require(finite(pulse[i]) && finite(h[i]) && std::norm(h[i]) > 0 &&
                std::abs((hz[i] - hz.front()) - i * df) < 1e-6 * df, "null or uneven transfer");
        input += std::norm(pulse[i]);
        output += std::norm(pulse[i] * h[i]);
        if (i) result.delay_s.push_back(-std::arg(h[i] * std::conj(h[i-1])) / (2 * pi * df));
    }
    require(input > 0 && output > 0 && std::isfinite(input * output), "unresolved pulse");
    const auto [lo, hi] = std::minmax_element(result.delay_s.begin(), result.delay_s.end());
    result.gdv_s = *hi - *lo;
    // Baseband inverse DFT. Parseval gives the normalized correlation at every sample lag.
    for (std::size_t t = 0; t < n; ++t) {
        EmPhasor impulse{}, correlation{};
        for (std::size_t k = 0; k < n; ++k) {
            const auto term = h[k] * std::polar(1.0, 2 * pi * k * t / n);
            impulse += term;
            correlation += term * std::norm(pulse[k]);
        }
        result.impulse.push_back(impulse / static_cast<double>(n));
        result.sff = std::max(result.sff, std::abs(correlation) / std::sqrt(input * output));
    }
    result.sff = std::min(1.0, result.sff);
    return result;
}

std::vector<RadiationBin> read_em3d_far_field(std::string_view json) {
    const auto doc = parse(json);
    const auto& root = doc.obj_val;
    auto number = [](const Json& x) {
        require(x.kind == Json::Kind::Number && std::isfinite(x.num_val), "invalid numeric field");
        return x.num_val;
    };
    auto phasor = [&](const Json& x) {
        require(x.arr_val.size() == 2, "expected real and imaginary parts");
        return EmPhasor{number(x.arr_val[0]), number(x.arr_val[1])};
    };
    auto count = [&](const char* key) {
        const auto& value = root.at(key);
        require(value.is_int && value.int_val > 0 && value.int_val <= 65536, "bad angular count");
        return static_cast<unsigned>(value.int_val);
    };
    const auto nt = count("theta_intervals"), np = count("phi_count");
    grid_size(nt, np);
    const auto& origin = root.at("origin_m").arr_val;
    const auto& source = root.at("source").str_val;
    require(root.at("schema").str_val == "kr.em3d.far_field" && root.at("schema_version").int_val == 1 &&
            root.at("convention").str_val == "exp(+jwt)" && root.at("units").str_val == "peak_rE_V" &&
            origin.size() == 3 && !source.empty(), "unknown field convention");
    std::vector<RadiationBin> result;
    for (const auto& item : root.at("bins").arr_val) {
        const auto& fields = item.obj_val;
        RadiationBin bin;
        bin.source = source;
        for (int d = 0; d < 3; ++d) bin.origin_m[d] = number(origin[d]);
        bin.hz = number(fields.at("hz"));
        require(bin.hz > (result.empty() ? 0 : result.back().hz), "unordered field bins");
        bin.s11 = phasor(fields.at("s11"));
        bin.power.incident_w = number(fields.at("incident_w"));
        bin.power.accepted_w = number(fields.at("accepted_w"));
        if (fields.contains("flux_w")) bin.power.flux_w = number(fields.at("flux_w"));
        bin.grid = {nt, np, {}};
        for (const auto& point : fields.at("fields").arr_val) {
            require(point.arr_val.size() == 2, "need both polarizations");
            bin.grid.fields.push_back({phasor(point.arr_val[0]), phasor(point.arr_val[1])});
        }
        require(bin.grid.fields.size() == (std::size_t(nt) + 1) * np && bin.power.incident_w > 0 &&
                bin.power.accepted_w >= 0, "incomplete sphere or port");
        result.push_back(std::move(bin));
    }
    require(!result.empty(), "no field bins");
    return result;
}

bool radiation_converged(const std::vector<RadiationBin>& a, const std::vector<RadiationBin>& b) {
    if (a.empty() || a.size() != b.size()) return false;
    auto peak = [](const RadiationBin& bin) {
        const auto m = far_field_metrics(bin.grid, bin.s11, bin.power);
        if (m.gain == FdtdGain::imbalance || m.gain == FdtdGain::invalid_port ||
            bin.power.accepted_w <= bin.power.resolution_w) return 0.0;
        double maximum = 0;
        for (const auto& s : m.sphere) maximum = std::max(maximum, s.watts_per_sr);
        return 4 * pi * maximum / bin.power.incident_w;
    };
    auto resonance = [](const auto& sweep) {
        return std::min_element(sweep.begin(), sweep.end(), [](const auto& l, const auto& r) {
            return std::norm(l.s11) < std::norm(r.s11);
        })->hz;
    };
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto& x = a[i];
        const auto& y = b[i];
        if (x.hz != y.hz || x.hz <= (i ? a[i-1].hz : 0) || x.source != y.source ||
            x.origin_m != y.origin_m || x.grid.phi_count != y.grid.phi_count ||
            x.grid.theta_intervals != y.grid.theta_intervals || std::abs(x.s11 - y.s11) > 0.02) return false;
        const double u = peak(x), v = peak(y);
        if (u <= 0 || v <= 0 || std::abs(10 * std::log10(u / v)) > 0.5) return false;
    }
    return std::abs(resonance(a) / resonance(b) - 1) <= 0.01;
}

PolarizedHuygens::PolarizedHuygens(const FieldMesh& mesh, const FdtdRequest& request, FdtdBox box,
                                   double hz, EmPoint origin) : hz_(hz) {
    // Reuse the native mesh, air, absorber and source containment checks. Its
    // scalar pattern cannot supply phase, so accumulate tangential E and H here.
    FdtdHuygens(mesh, request, box, "polarized", {hz});
    const std::array axes{&mesh.x, &mesh.y, &mesh.z};
    for (int d = 0; d < 3; ++d) {
        require(std::isfinite(origin[d]), "invalid phase origin");
        stride_[d] = nodes_;
        nodes_ *= axes[d]->size();
    }
    for (int d = 0; d < 3; ++d) {
        const int u = (d + 1) % 3, v = (d + 2) % 3;
        auto pos = box.low;
        for (auto side : {box.low[d], box.high[d]}) {
            pos[d] = side;
            const auto& line = *axes[d];
            const double weight = (line[side] - line[side-1]) / (line[side+1] - line[side-1]);
            for (pos[u] = box.low[u]; pos[u] < box.high[u]; ++pos[u])
                for (pos[v] = box.low[v]; pos[v] < box.high[v]; ++pos[v]) {
                    Face face{0, d, side == box.low[d] ? -1.0 : 1.0, weight, {}};
                    for (int k = 0; k < 3; ++k) {
                        const auto& axis = *axes[k];
                        const double a = axis[pos[k]], b = axis[pos[k] + (k != d)];
                        face.centre[k] = 1e-6 * std::midpoint(a, b) - origin[k];
                        face.node += stride_[k] * pos[k];
                        if (k != d) face.area *= (b - a) * 1e-6;
                    }
                    faces_.push_back(face);
                }
        }
    }
}

void PolarizedHuygens::sample(const FdtdResult& frame) {
    require(frame.steps == steps_ + 1 && frame.fields.size() == nodes_ && frame.dt > 0 &&
            hz_ * frame.dt < 0.5 && (!steps_ || frame.dt == dt_), "invalid Yee frame");
    steps_ = frame.steps;
    dt_ = frame.dt;
    const double phase = -2 * pi * hz_ * dt_;
    const auto e = std::polar(1.0, steps_ * phase), h = std::polar(1.0, (steps_ - 0.5) * phase);
    const auto& f = frame.fields;
    for (auto& face : faces_) {
        const auto n = face.node;
        for (int i = 0; i < 2; ++i) {
            const int a = (face.normal + 1 + i) % 3, b = (face.normal + 2 - i) % 3;
            auto magnetic = [&](std::size_t q) {
                return std::midpoint(f[q][a+3], f[q + stride_[a]][a+3]);
            };
            face.tangents[i] += e * std::midpoint(f[n][a], f[n + stride_[b]][a]);
            face.tangents[i+2] += h * std::lerp(magnetic(n - stride_[face.normal]), magnetic(n), face.weight);
        }
    }
}

double PolarizedHuygens::flux_w() const {
    require(steps_ != 0, "no surface samples");
    double sum = 0;
    for (const auto& face : faces_) {
        const auto& [eu, ev, hu, hv] = face.tangents;
        sum += face.area * std::real(eu * std::conj(hv) - ev * std::conj(hu));
    }
    require(std::isfinite(sum), "nonfinite flux");
    return 2 * sum / steps_ / steps_;
}

FarFieldGrid PolarizedHuygens::pattern(unsigned nt, unsigned np) const {
    grid_size(nt, np);
    require(steps_ != 0, "no surface samples");
    FarFieldGrid grid{nt, np, {}};
    const double k = 2 * pi * hz_ / c;
    const auto scale = -j * k / (2 * pi * steps_);  // -jk/(4 pi) times peak DFT scale 2/N.
    for (unsigned t = 0; t <= nt; ++t) {
        const double st = std::sin(pi * t / nt), ct = std::cos(pi * t / nt);
        for (unsigned f = 0; f < np; ++f) {
            const double cp = std::cos(2 * pi * f / np), sp = std::sin(2 * pi * f / np);
            const EmPoint r{st * cp, st * sp, ct}, theta{ct * cp, ct * sp, -st}, phi{-sp, cp, 0};
            PolarizedField field{};
            for (const auto& face : faces_) {
                const int u = (face.normal + 1) % 3, v = (face.normal + 2) % 3;
                const double distance = std::inner_product(r.begin(), r.end(), face.centre.begin(), 0.0);
                const auto factor = scale * face.area * std::polar(1.0, k * distance);
                const auto& [eu, ev, hu, hv] = face.tangents;
                // Project J = n x H and M = -n x E directly onto both transverse axes.
                field.e_theta += factor * (z0 * (hu * theta[v] - hv * theta[u]) + ev * phi[u] - eu * phi[v]);
                field.e_phi += factor * (z0 * (hu * phi[v] - hv * phi[u]) - ev * theta[u] + eu * theta[v]);
            }
            require(finite(field.e_theta) && finite(field.e_phi), "nonfinite transform");
            grid.fields.push_back(field);
        }
    }
    return grid;
}

std::vector<RadiationBin> solve_polarized_fdtd(const FieldMesh& mesh, const FdtdRequest& request,
                                               const FdtdPort& port, FdtdBox box, std::string_view source,
                                               EmPoint origin, unsigned nt, unsigned np) {
    grid_size(nt, np);
    frequencies(port.frequencies_hz);
    require(!source.empty(), "missing drive name");
    const bool along_x = port.direction == FdtdDirection::positive_x ||
                         port.direction == FdtdDirection::negative_x;
    for (auto strip : port.strips) {
        for (auto z : {port.signal.z, port.ground.z}) {
            const std::array node{along_x ? port.plane : strip, along_x ? strip : port.plane, z};
            for (int d = 0; d < 3; ++d)
                require(node[d] > box.low[d] && node[d] < box.high[d], "port crosses recording surface");
        }
    }
    std::vector<PolarizedHuygens> surfaces;
    for (double hz : port.frequencies_hz) surfaces.emplace_back(mesh, request, box, hz, origin);
    auto settings = request;
    settings.observe = [&](const FdtdResult& frame) {
        for (auto& surface : surfaces) surface.sample(frame);
        if (request.observe) request.observe(frame);
    };
    const auto reflection = solve_fdtd_port(mesh, settings, port);
    std::vector<RadiationBin> result;
    for (const auto& input : reflection.bins) {
        require(input.state == FdtdBinState::valid && input.s11 && input.incident_w > 0 &&
                input.accepted_w >= 0, "unresolved native port");
        const auto& surface = surfaces.at(result.size());
        auto grid = surface.pattern(nt, np);
        // Divide by the complex incident power wave, preserving phase across drives.
        const auto incident = (input.voltage + port.z0 * input.current) / std::sqrt(8 * port.z0);
        for (auto& field : grid.fields) {
            field.e_theta /= incident;
            field.e_phi /= incident;
        }
        RadiationPower power;
        power.incident_w = 1;
        power.accepted_w = input.accepted_w / input.incident_w;
        power.flux_w = surface.flux_w() / input.incident_w;
        result.push_back({std::string(source), origin, input.hz, *input.s11, std::move(grid), power});
    }
    return result;
}

}  // namespace kr

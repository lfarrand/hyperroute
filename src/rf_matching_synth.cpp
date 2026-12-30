// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rf_matching_synth.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <random>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using C = std::complex<double>;
constexpr double tau = 2 * std::numbers::pi;
constexpr double epsilon = 1e-10;
constexpr double infinity = std::numeric_limits<double>::infinity();

void require(bool condition, const char* message) {
    if (!condition) throw std::invalid_argument(message);
}

bool finite_complex(C z) {
    return std::isfinite(z.real()) && std::isfinite(z.imag());
}

bool positive(double x) {
    return x > 0 && std::isfinite(x);
}

void validate(const VnaSweep& s, bool two) {
    require(!s.port1.empty() && (!s.port2.empty() == two) && positive(s.reference_ohm)
            && !s.bins.empty(), "Invalid VNA plane, reference or port count");
    double previous = 0;
    for (const auto& b : s.bins) {
        require(positive(b.hz) && b.hz > previous, "Expected increasing positive frequencies");
        previous = b.hz;
        // Positive semidefinite I - S* S checks simultaneous drives too.
        const double p = 1 - std::norm(b.s11) - std::norm(b.s21);
        const double q = 1 - std::norm(b.s12) - std::norm(b.s22);
        const C cross = std::conj(b.s11) * b.s12 + std::conj(b.s21) * b.s22;
        require(p >= -epsilon && q >= -epsilon &&
                std::hypot(p - q, 2 * std::abs(cross)) <= p + q + 2 * epsilon,
                "Non-passive VNA data");
    }
}

VnaSweep checked(VnaSweep s) {
    const bool two = !s.port2.empty();
    validate(s, two);
    s.phase_advance = false;
    for (std::size_t i = 1; i < s.bins.size(); ++i) {
        const auto& a = s.bins[i - 1];
        const auto& b = s.bins[i];
        const C step = two ? b.s21 * std::conj(a.s21) : b.s11 * std::conj(a.s11);
        if (std::abs(step) > epsilon && std::arg(step) > 1e-6) s.phase_advance = true;
    }
    return s;
}

void aligned(const VnaSweep& a, const VnaSweep& b, bool two) {
    validate(b, two);
    require(a.port1 == b.port1 && a.reference_ohm == b.reference_ohm &&
            a.bins.size() == b.bins.size(), "Mismatched calibration planes or grid");
    for (std::size_t i = 0; i < a.bins.size(); ++i)
        require(a.bins[i].hz == b.bins[i].hz, "Missing frequency bin");
}

struct Abcd {
    C a, b, c, d;
};

Abcd matrix(const VnaBin& s, double r) {
    require(std::abs(s.s21) > epsilon, "Isolation notch in two-port");
    const C product = s.s12 * s.s21;
    const C scale = 0.5 / s.s21;
    return {scale * ((1. + s.s11) * (1. - s.s22) + product),
            scale * r * ((1. + s.s11) * (1. + s.s22) - product),
            scale / r * ((1. - s.s11) * (1. - s.s22) - product),
            scale * ((1. - s.s11) * (1. + s.s22) + product)};
}

C recover(C delta, C tracking, C mismatch, double noise) {
    const C denominator = tracking + mismatch * delta;
    require(positive(noise) && std::abs(tracking) > noise &&
            std::abs(denominator) > noise && std::norm(denominator) > noise * std::abs(tracking),
            "Ill-conditioned reference-plane transfer");
    return delta / denominator;
}
}  // namespace

VnaSweep VnaDeembedder::read(std::string bytes, std::string port1, std::string port2) {
    VnaSweep s;
    s.port1 = std::move(port1);
    s.port2 = std::move(port2);
    s.raw = std::move(bytes);
    std::istringstream input(s.raw);
    std::string line, format;
    double scale = 0;
    while (std::getline(input, line)) {
        line = line.substr(0, line.find('!'));
        for (char& c : line)
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        if ((row >> std::ws).eof()) continue;
        if (row.peek() == '#') {
            row.get();
            std::string unit, type, r;
            require(!scale && (row >> unit >> type >> format >> r >> s.reference_ohm)
                    && type == "S" && r == "R" && (row >> std::ws).eof()
                    && (format == "RI" || format == "MA" || format == "DB"),
                    "Invalid Touchstone options");
            scale = unit == "HZ" ? 1 : unit == "KHZ" ? 1e3 : unit == "MHZ" ? 1e6 :
                    unit == "GHZ" ? 1e9 : 0;
            require(scale > 0, "Invalid Touchstone units");
            continue;
        }
        double hz = 0;
        require(scale && (row >> hz), "Missing options or frequency");
        auto pair = [&]() -> C {
            double x, y;
            require((row >> x >> y) && (format != "MA" || x >= 0), "Invalid S parameter");
            if (format == "RI") return {x, y};
            return std::polar(format == "DB" ? std::pow(10., x / 20) : x, y * tau / 360);
        };
        VnaBin b{hz * scale, pair()};
        if (!s.port2.empty()) {
            b.s21 = pair();
            b.s12 = pair();
            b.s22 = pair();
        }
        require((row >> std::ws).eof(), "Extra Touchstone fields");
        s.bins.push_back(b);
    }
    return checked(std::move(s));
}

VnaSweep VnaDeembedder::reverse(VnaSweep s) {
    validate(s, true);
    std::swap(s.port1, s.port2);
    for (auto& b : s.bins) {
        std::swap(b.s11, b.s22);
        std::swap(b.s12, b.s21);
    }
    s.raw.clear();
    return checked(std::move(s));
}

std::vector<RfLoad> VnaDeembedder::impedance(const VnaSweep& s) {
    validate(s, false);
    std::vector<RfLoad> loads;
    for (const auto& b : s.bins) {
        if (b.s11 == C(1)) {
            loads.push_back({b.hz, infinity});
        } else {
            require(std::abs(1. - b.s11) > epsilon, "Ill-conditioned impedance conversion");
            loads.push_back({b.hz, s.reference_ohm * (1. + b.s11) / (1. - b.s11)});
        }
    }
    return loads;
}

VnaSweep VnaDeembedder::extend(VnaSweep s, double delay, std::string plane) {
    validate(s, false);
    require(std::isfinite(delay), "Invalid delay");
    for (auto& b : s.bins) b.s11 *= std::polar(1., 2 * tau * b.hz * delay);
    s.port1 = std::move(plane);
    s.raw.clear();
    return checked(std::move(s));
}

VnaSweep VnaDeembedder::embed(VnaSweep s, const VnaSweep& fixture) {
    validate(s, false);
    require(s.port1 == fixture.port2, "Unknown fixture output plane");
    s.port1 = fixture.port1;
    aligned(s, fixture, true);
    for (std::size_t i = 0; i < s.bins.size(); ++i) {
        const auto& f = fixture.bins[i];
        C& g = s.bins[i].s11;
        require(std::abs(1. - f.s22 * g) > epsilon, "Singular termination");
        g = f.s11 + f.s12 * f.s21 * g / (1. - f.s22 * g);
    }
    s.raw.clear();
    return checked(std::move(s));
}

VnaSweep VnaDeembedder::remove(VnaSweep s, const VnaSweep& fixture, double noise) {
    validate(s, false);
    aligned(s, fixture, true);
    for (std::size_t i = 0; i < s.bins.size(); ++i) {
        const auto& f = fixture.bins[i];
        C& g = s.bins[i].s11;
        g = recover(g - f.s11, f.s12 * f.s21, f.s22, noise);
    }
    s.port1 = fixture.port2;
    s.raw.clear();
    return checked(std::move(s));
}

VnaSweep VnaDeembedder::half_thru(VnaSweep thru, std::string midpoint) {
    validate(thru, true);
    const double r = thru.reference_ohm;
    for (auto& s : thru.bins) {
        require(std::abs(s.s12 - s.s21) < epsilon, "Expected reciprocal thru");
        // Cayley-Hamilton, det(M)=1: sqrt(M)=(M+I)/sqrt(trace(M)+2).
        const auto m = matrix(s, r);
        const C root = std::sqrt(m.a + m.d + 2.);
        require(std::abs(root) > 1e-6, "Ambiguous thru split");
        const C den = m.a + m.d + 2. + m.b / r + m.c * r;
        const C t = 2. * root / den;
        s = {s.hz, (m.a - m.d + m.b / r - m.c * r) / den, t, t,
             (m.d - m.a + m.b / r - m.c * r) / den};
    }
    require(!midpoint.empty(), "Missing midpoint");
    thru.port2 = std::move(midpoint);
    thru.raw.clear();
    return checked(std::move(thru));
}

VnaSweep VnaDeembedder::osl(VnaSweep s, const VnaSweep& open, const VnaSweep& shorted,
                             const VnaSweep& load, std::string plane, double noise) {
    validate(s, false);
    for (const auto* standard : {&open, &shorted, &load}) aligned(s, *standard, false);
    for (std::size_t i = 0; i < s.bins.size(); ++i) {
        const C direct = load.bins[i].s11;
        const C o = open.bins[i].s11 - direct, k = shorted.bins[i].s11 - direct;
        require(std::abs(o - k) > noise, "Unresolved OSL standards");
        C& g = s.bins[i].s11;
        g = recover(g - direct, -2. * o * k / (o - k), (o + k) / (o - k), noise);
    }
    s.port1 = std::move(plane);
    s.raw.clear();
    return checked(std::move(s));
}

bool VnaDeembedder::agrees(const VnaSweep& a, const VnaSweep& b, double uncertainty) {
    validate(a, false);
    aligned(a, b, false);
    require(uncertainty >= 0 && std::isfinite(uncertainty), "Invalid repeat uncertainty");
    for (std::size_t i = 0; i < a.bins.size(); ++i)
        if (std::abs(a.bins[i].s11 - b.bins[i].s11) > uncertainty) return false;
    return true;
}

namespace {
double reactance(MatchPartKind kind, double w, double value) {
    return kind == MatchPartKind::inductor ? w * value : -1 / (w * value);
}

// A measured two-port is traversed in full for a series site. At a shunt
// site its second port terminates in the physical return to ground.
Abcd component(const MatchStage& stage, double hz, double offset) {
    const auto& [site, part] = stage;
    const auto& m = part.model;
    const double w = tau * hz;
    const double spread = part.value * m.tolerance + m.absolute_tolerance;
    const double value = part.value + offset * spread;
    require(positive(part.value) && m.tolerance >= 0 && m.absolute_tolerance >= 0 &&
            spread < part.value && m.srf_hz > 0 && hz / 0.7 < m.srf_hz,
            "Invalid tolerance, value or SRF margin");
    require(site.pad_f >= 0 && site.return_h >= 0 && (site.shunt || !site.return_h)
            && !(site.pad_f && m.includes_pads), "Invalid return or duplicate pad capacitance");
    const double x = reactance(part.kind, w, value);
    Abcd branch{1, 0, 0, 1};
    if (m.measured) {
        const auto& sweep = *m.measured;
        const auto it = std::lower_bound(sweep.bins.begin(), sweep.bins.end(), hz,
                                        [](const VnaBin& b, double f) { return b.hz < f; });
        require(it != sweep.bins.end() && it->hz == hz, "Missing component frequency");
        branch = matrix(*it, sweep.reference_ohm);
        // Perturb the nominal measured response by the ideal reactance delta only.
        const C delta(0, x - reactance(part.kind, w, part.value));
        branch.a += delta * branch.c;
        branch.b += delta * branch.d;
    } else {
        require(m.q > 0 && m.esr_ohm >= 0 && m.esl_h >= 0, "Missing or invalid part model");
        const double ws = tau * m.srf_hz;
        C z(m.esr_ohm + std::abs(x) / m.q, x);
        if (part.kind == MatchPartKind::capacitor) {
            const double l = std::max(m.esl_h, 1 / (ws * ws * part.value));
            require(w * w * l * value < 0.49, "Capacitor near series resonance");
            z += C(0, w * l);
        } else {
            const double stray = 1 / (ws * ws * (part.value + m.esl_h));
            require(w * w * stray * (value + m.esl_h) < 0.49, "Inductor near parallel resonance");
            z += C(0, w * m.esl_h);
            z /= 1. + C(0, w * stray) * z;
        }
        branch.b = z;
    }
    if (site.shunt) {
        const C ground(0, w * site.return_h);
        const C v = branch.a * ground + branch.b;
        require(std::abs(v) > epsilon, "Shorted shunt");
        branch = {1, 0, (branch.c * ground + branch.d) / v, 1};
    }
    const C pad(0, w * site.pad_f);
    branch.c += pad * branch.a;
    branch.d += pad * branch.b;
    return branch;
}

void validate_parts(const std::vector<MatchStage>& stages) {
    for (const auto& stage : stages)
        if (const auto& s = stage.part.model.measured) validate(*s, true);
}

struct Power {
    double gamma, gain;
};

// The search evaluates many rejected populations. Only build the complete
// trajectory for the winner or a direct evaluation.
Power calculate(const RfLoad& load, C source, const std::vector<MatchStage>& stages,
                const std::vector<double>& offsets = {}, SmithChartTrace* out = nullptr) {
    const bool open = load.ohm == C(infinity);
    require(positive(load.hz) && (open || finite_complex(load.ohm)) && load.ohm.real() >= 0 &&
            finite_complex(source) && source.real() > 0, "Invalid source or load");
    if (out) out->hz = load.hz;
    // Reference current at the load is 1 A. Propagate (V,I) back to the
    // source so internal open circuits do not require division by current.
    C v = open ? C(1) : load.ohm, i = open ? 0 : 1;
    const double delivered = open ? 0 : load.ohm.real();
    C g;
    auto record = [&] {
        g = (v - std::conj(source) * i) / (v + source * i);
        require(finite_complex(g) && std::norm(g) <= 1 + epsilon, "Non-passive stage");
        if (out) {
            out->gamma.push_back(g);
            out->impedance_ohm.push_back(i == C{} ? C(infinity) : v / i);
        }
    };
    record();
    double power = delivered;
    for (std::size_t k = 0; k < stages.size(); ++k) {
        const auto m = component(stages[k], load.hz, offsets.empty() ? 0 : offsets[k]);
        const C next = m.a * v + m.b * i;
        i = m.c * v + m.d * i;
        v = next;
        record();
        const double input = (v * std::conj(i)).real();
        if (out) out->dissipated.push_back(std::max(0., input - power));
        power = input;
    }
    const double available = std::norm(v + source * i) / (4 * source.real());
    require(positive(available), "Singular network");
    const double gain = std::min(1., delivered / available);
    if (out) {
        for (double& loss : out->dissipated) loss /= available;
        out->transducer_gain = gain;
        out->insertion_loss_db = -10 * std::log10(gain);
    }
    return {std::abs(g), gain};
}

constexpr int e24[] = {100,110,120,130,150,160,180,200,220,240,270,300,
                       330,360,390,430,470,510,560,620,680,750,820,910};
constexpr int e96[] = {
    100,102,105,107,110,113,115,118,121,124,127,130,133,137,140,143,
    147,150,154,158,162,165,169,174,178,182,187,191,196,200,205,210,
    215,221,226,232,237,243,249,255,261,267,274,280,287,294,301,309,
    316,324,332,340,348,357,365,374,383,392,402,412,422,432,442,453,
    464,475,487,499,511,523,536,549,562,576,590,604,619,634,649,665,
    681,698,715,732,750,768,787,806,825,845,866,887,909,931,953,976};

std::array<double, 3> neighbors(double value, RfSeries series) {
    require(positive(value), "Invalid E-series value");
    if (series == RfSeries::continuous) return {value, value, value};
    const bool coarse = series == RfSeries::E24;
    const int* kit = coarse ? e24 : e96;
    const int n = coarse ? std::size(e24) : std::size(e96);
    const double decade = std::pow(10., std::floor(std::log10(value)) - 2);
    auto at = [&](int index) {
        if (index < 0) return kit[n - 1] * decade / 10;
        if (index >= n) return kit[index - n] * decade * 10;
        return kit[index] * decade;
    };
    int i = 0;
    while (i < n && value > (at(i) + at(i + 1)) / 2) ++i;
    return {at(i - 1), at(i), at(i + 1)};
}
}  // namespace

double RfMatchingSynthesizer::snap(double value, RfSeries series) {
    return neighbors(value, series)[1];
}

SmithChartTrace RfMatchingSynthesizer::evaluate(const RfLoad& load, C source,
                                                const std::vector<MatchStage>& stages) {
    validate_parts(stages);
    SmithChartTrace out{};
    calculate(load, source, stages, {}, &out);
    return out;
}

namespace {
double gain_floor(const RfMatchRequest& r) {
    require(!r.loads.empty() && !r.ground.empty() && r.limits.min_gain > 0 &&
            r.limits.min_gain <= 1 && r.limits.max_gamma >= 0 && r.limits.max_gamma <= 1,
            "Invalid matching request");
    // A better return loss bought by reducing worst delivered power is a
    // false win, even if it clears the caller's absolute gain floor.
    double bare = 1;
    for (const auto& load : r.loads)
        bare = std::min(bare, calculate(load, r.source_ohm, {}).gain);
    return std::max(r.limits.min_gain, bare - 1e-14);
}

bool fits(const std::vector<MatchStage>& stages, const RfMatchRequest& r) {
    if (!r.sites.empty() && r.sites.size() != stages.size()) return false;
    bool block = false, esd = false;
    for (std::size_t i = 0; i < stages.size(); ++i) {
        const auto& [site, part] = stages[i];
        if (!r.sites.empty() && site != r.sites[i]) return false;
        if (site.reference.empty() || (site.shunt && site.return_net != r.ground)) return false;
        for (std::size_t j = 0; j < i; ++j)
            if (stages[j].site.reference == site.reference) return false;
        block |= !site.shunt && part.kind == MatchPartKind::capacitor;
        esd |= site.shunt && part.kind == MatchPartKind::inductor;
    }
    return (!r.dc_block || block) && (!r.shunt_inductor || esd);
}

struct Search {
    const RfMatchRequest& r;
    double min_gain;
    std::optional<RfMatch> best;
    double best_score = infinity;

    // Minimize the worst undelivered power plus worst reflected power.
    // Limits remain hard filters even when a continuous seed violates them.
    double score(RfTopology topology, const std::vector<MatchStage>& stages, bool retain) {
        if (!fits(stages, r)) return infinity;
        double peak = 0, gain = 1;
        try {
            validate_parts(stages);
            for (const auto& load : r.loads) {
                const auto t = calculate(load, r.source_ohm, stages);
                peak = std::max(peak, t.gamma);
                gain = std::min(gain, t.gain);
            }
        } catch (const std::invalid_argument&) {
            return infinity;  // Unavailable model, invalid site or unsafe frequency.
        }
        const double violation = std::max(0., peak - r.limits.max_gamma)
                               + std::max(0., min_gain - gain);
        // Near a perfect match, 1-G loses precision before |Gamma|^2.
        const double cost = std::max(0., 1 - gain - 1e-14) + peak * peak + 4 * violation;
        if (retain && !violation && cost < best_score) {
            best_score = cost;
            best = RfMatch{topology, stages, {}, peak, gain};
        }
        return cost;
    }

    void enumerate(RfTopology topology, std::vector<MatchStage>& stages, std::size_t i = 0) {
        if (i == stages.size()) {
            score(topology, stages, true);
            return;
        }
        auto& part = stages[i].part;
        if (!r.stock.empty()) {
            for (const auto& p : r.stock) {
                if (p.id.empty()) continue;
                part = p;
                enumerate(topology, stages, i + 1);
            }
        } else {
            const double original = part.value;
            for (double v : neighbors(original, r.series)) {
                part.value = v;
                enumerate(topology, stages, i + 1);
            }
            part.value = original;
        }
    }

    void refine(RfTopology topology, std::vector<MatchStage> stages) {
        const bool continuous = r.series == RfSeries::continuous;
        double cost = score(topology, stages, continuous);
        if (!std::isfinite(cost)) return;
        if (!continuous) enumerate(topology, stages);
        // Multiplicative pattern search in SI values. Each candidate is
        // evaluated over the entire sweep, including repeated host states.
        double step = 0.5;
        for (int iteration = 0; iteration < 48 && step > 1e-8 && cost > 1e-22; ++iteration) {
            const double before = cost;
            for (auto& stage : stages) {
                const double start = stage.part.value;
                double chosen = start;
                for (double factor : {1 + step, 1 / (1 + step)}) {
                    stage.part.value = start * factor;
                    const double trial = score(topology, stages, continuous);
                    if (trial < cost) {
                        cost = trial;
                        chosen = stage.part.value;
                    }
                }
                stage.part.value = chosen;
            }
            if (cost == before) step *= 0.5;
        }
        if (!continuous) enumerate(topology, stages);
    }

    void seed(RfTopology topology, const std::vector<RfSite>& sites, const RfLoad& load) {
        // In Z for series-first or Y for shunt-first, add jX then
        // invert. Re(1/(R+jX)) = R/(R^2+X^2) fixes both solution signs.
        const bool three = sites.size() == 3;
        const bool dual = sites[sites.size() - 2].shunt;
        const C target = std::conj(r.source_ohm);
        const C end = dual ? target : 1. / target;
        const double w = tau * load.hz;
        auto stage = [&](std::size_t i, double x) {
            const bool inductive = sites[i].shunt ? x < 0 : x > 0;
            const double value = (x > 0 ? x : -1 / x) / w;
            return MatchStage{sites[i], {"", inductive ? MatchPartKind::inductor : MatchPartKind::capacitor,
                                      value, inductive ? r.inductor : r.capacitor}};
        };
        for (double scale : {-4., -2., -1., -0.5, 0.5, 1., 2., 4.}) {
            const double first = scale * std::abs(end);
            C z = dual ? 1. / load.ohm : load.ohm;
            if (three) z = 1. / (1. / z + C(0, first));
            const double square = z.real() / end.real() - z.real() * z.real();
            if (square >= 0) {
                for (double sign : {-1., 1.}) {
                    const double total = sign * std::sqrt(square);
                    const double x = total - z.imag();
                    const double y = end.imag() - (1. / C(z.real(), total)).imag();
                    if (!x || !y) continue;
                    std::vector<MatchStage> stages;
                    if (three) stages.push_back(stage(0, first));
                    stages.push_back(stage(stages.size(), x));
                    stages.push_back(stage(stages.size(), y));
                    refine(topology, std::move(stages));
                }
            }
            if (!three) break;
        }
    }
};
}  // namespace

std::optional<RfMatch> RfMatchingSynthesizer::synthesize(const RfMatchRequest& r) {
    const double min_gain = gain_floor(r);
    require(!r.stock.empty() || (!r.inductor.measured && !r.capacitor.measured),
            "Measured responses require fixed catalog values");
    for (const auto& load : r.loads)
        if (!positive(load.ohm.real())) return std::nullopt;
    Search search{r, min_gain, {}};
    for (auto topology : r.topologies) {
        for (bool shunt : {false, true}) {
            if (topology != RfTopology::L && shunt != (topology == RfTopology::Pi)) continue;
            const std::size_t count = topology == RfTopology::L ? 2 : 3;
            if (!r.sites.empty() && r.sites.size() != count) continue;
            std::vector<RfSite> sites;
            for (std::size_t i = 0; i < count; ++i) {
                const bool parallel = shunt != (i % 2 != 0);
                if (!r.sites.empty() && r.sites[i].shunt != parallel) break;
                sites.push_back(r.sites.empty() ?
                    RfSite{"M" + std::to_string(i + 1), parallel, 0, 0, r.ground} : r.sites[i]);
            }
            if (sites.size() != count) continue;
            if (!r.stock.empty()) {
                std::vector<MatchStage> stages(count);
                for (std::size_t i = 0; i < count; ++i) stages[i].site = sites[i];
                search.enumerate(topology, stages);
            } else {
                // Bound the number of starting points for dense wideband sweeps.
                // Refinement and final acceptance still use every sample.
                const auto last = r.loads.size() - 1;
                const auto intervals = std::min<std::size_t>(last, 8);
                for (std::size_t i = 0; i <= intervals; ++i) {
                    const auto& load = r.loads[intervals ? i * last / intervals : 0];
                    search.seed(topology, sites, load);
                }
            }
        }
    }
    if (search.best) {
        auto& best = *search.best;
        best.traces.resize(r.loads.size());
        for (std::size_t i = 0; i < r.loads.size(); ++i)
            calculate(r.loads[i], r.source_ohm, best.stages, {}, &best.traces[i]);
    }
    return search.best;
}

RfSensitivity RfMatchingSynthesizer::sensitivity(const RfMatchRequest& r,
        const std::vector<MatchStage>& stages, std::size_t trials, std::uint64_t seed) {
    const double min_gain = gain_floor(r);
    require(trials && !stages.empty() && stages.size() <= 3 && fits(stages, r),
            "Expected a feasible ladder and a positive trial count");
    validate_parts(stages);
    std::vector<std::size_t> index;
    std::size_t groups = 0;
    for (std::size_t i = 0; i < stages.size(); ++i) {
        const auto& group = stages[i].part.model.tolerance_group;
        std::size_t j = 0;
        while (j < i && (group.empty() || group != stages[j].part.model.tolerance_group)) ++j;
        index.push_back(j == i ? groups++ : index[j]);
    }
    RfSensitivity result;
    std::vector<double> draw(groups), offsets(stages.size());
    auto run = [&] {
        for (std::size_t i = 0; i < stages.size(); ++i) offsets[i] = draw[index[i]];
        bool pass = true;
        for (const auto& load : r.loads) {
            const auto t = calculate(load, r.source_ohm, stages, offsets);
            result.worst_gamma = std::max(result.worst_gamma, t.gamma);
            result.worst_loss_db = std::max(result.worst_loss_db, -10 * std::log10(t.gain));
            pass &= t.gamma <= r.limits.max_gamma && t.gain >= min_gain;
        }
        return pass;
    };
    run();
    result.corners = std::size_t{1} << groups;
    for (std::size_t mask = 0; mask < result.corners; ++mask) {
        for (std::size_t j = 0; j < groups; ++j) draw[j] = (mask >> j) & 1 ? 1 : -1;
        if (!run()) ++result.failed_corners;
    }
    std::mt19937_64 generator(seed);
    result.samples = trials;
    for (std::size_t i = 0; i < trials; ++i) {
        for (double& x : draw) x = static_cast<double>(generator() >> 11) * 0x1p-52 - 1;
        if (run()) ++result.passed;
    }
    result.yield = static_cast<double>(result.passed) / static_cast<double>(trials);
    return result;
}

std::string RfMatch::patch_json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    auto quote = [&](const std::string& s) {
        for (unsigned char c : s) require(c >= 32, "Control character in patch identifier");
        out << std::quoted(s);
    };
    out << R"({"schema":"kr.rf_matching.v1","topology":")"
        << (topology == RfTopology::L ? "L" : topology == RfTopology::Pi ? "Pi" : "T")
        << R"(","order":"antenna_to_source","edits":[)";
    bool first = true;
    for (const auto& [site, part] : stages) {
        require(positive(part.value), "Invalid patch value");
        if (!first) out << ',';
        first = false;
        out << R"({"reference":)";
        quote(site.reference);
        out << R"(,"schematic":{"kind":")" << (part.kind == MatchPartKind::inductor ? "L" : "C")
            << R"(","value_si":)" << part.value << R"(},"pcb":{"connection":")"
            << (site.shunt ? "shunt" : "series") << '"';
        if (site.shunt) {
            out << R"(,"return":)";
            quote(site.return_net);
        }
        out << R"(},"bom":{"part":)";
        quote(part.id);
        out << R"(,"value_si":)" << part.value << R"(,"fitted":true}})";
    }
    out << "]}";
    return out.str();
}

}  // namespace kr

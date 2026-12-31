// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_materials.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <set>
#include <stdexcept>
#include <tuple>
#include <type_traits>

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace kr {
namespace {
using Complex = std::complex<double>;
using Index = std::array<std::size_t, 3>;
using detail::Difference;
using detail::MaterialPole;
using detail::MaterialSite;
constexpr double turn = 2 * std::numbers::pi, mu = 1.25663706212e-6, c = 299792458.0, eps = 1 / (mu * c * c);

void check(bool ok, const char* why) {
    if (!ok) throw std::invalid_argument(why);
}
bool positive(double v) { return v > 0 && std::isfinite(v); }
bool nonnegative(double v) { return v >= 0 && std::isfinite(v); }
void validate(const FdtdDebye& p) { check(nonnegative(p.delta) && positive(p.tau_s), "Invalid relaxation"); }
void validate(const FdtdFoil& f) {
    check(positive(f.sigma_s_m) && positive(f.thickness_m) && nonnegative(f.mu_r - 1), "Invalid foil");
}
} // namespace

Complex FdtdMedium::at(double hz) const {
    check(nonnegative(hz) && nonnegative(infinity - 1), "Invalid frequency or medium");
    Complex s(0, turn * hz), result = infinity;
    for (auto p : debye) {
        validate(p);
        result += p.delta / (1.0 + s * p.tau_s);
    }
    for (auto p : lorentz) {
        check(nonnegative(p.delta) && positive(p.omega_rad_s) && positive(p.gamma_per_s), "Invalid resonance");
        result += p.delta / (1.0 + (s + 2 * p.gamma_per_s) * s / (p.omega_rad_s * p.omega_rad_s));
    }
    return result;
}

FdtdMedium fit_djordjevic_sarkar(double er, double loss, double ref, double low, double high, unsigned count) {
    check(count >= 4 && count <= 8 && positive(low) && low < high && positive(high) && ref >= low && ref <= high &&
              nonnegative(er - 1) && nonnegative(loss),
          "Invalid dielectric band");
    FdtdMedium fit{er};
    if (!loss) return fit;
    double width = std::log(high / low) / count;
    for (unsigned i = 0; i < count; ++i) fit.debye.push_back({1, 1 / (turn * low * std::exp((i + 0.5) * width))});
    auto sum = fit.at(ref) - er;
    double weight = er * loss / -sum.imag();
    fit.infinity = er - weight * sum.real();
    check(nonnegative(fit.infinity - 1) && positive(weight), "Unphysical high-frequency permittivity");
    for (auto& p : fit.debye) p.delta = weight;
    return fit;
}

namespace {
struct SheetLoss {
    Complex smooth;
    double excess;
};
SheetLoss copper_loss(const FdtdCopper& cu, double hz) {
    check(positive(hz) && nonnegative(cu.rms_m), "Invalid copper frequency or roughness");
    auto skin = [&](FdtdFoil f) {
        validate(f);
        return 1 / std::sqrt(std::numbers::pi * hz * mu * f.mu_r * f.sigma_s_m);
    };
    double depth = skin(cu.foil);
    constexpr Complex unit(1, 1);
    Complex z = unit / (depth * cu.foil.sigma_s_m) / std::tanh(unit * (cu.foil.thickness_m / depth));
    for (auto f : cu.plating) {
        depth = skin(f);
        auto characteristic = unit / (depth * f.sigma_s_m);
        auto t = std::tanh(unit * (f.thickness_m / depth));
        z = characteristic * (z + characteristic * t) / (characteristic + z * t);
    }
    double k = 0, r = cu.rms_m / depth;
    switch (cu.roughness) {
    case FdtdRoughness::Smooth:
        break;
    case FdtdRoughness::HammerstadJensen:
        k += 4 / turn * std::atan(1.4 * r * r);
        break;
    case FdtdRoughness::Groisse:
        if (r) k += std::exp(-std::pow(0.5 / r, 1.6));
        break;
    case FdtdRoughness::HuraySnowball:
        for (auto [radius, ratio] : cu.snowballs) {
            check(positive(radius) && nonnegative(ratio), "Invalid snowball");
            double u = depth / radius;
            k += 1.5 * ratio / (1 + u + 0.5 * u * u);
        }
        break;
    default:
        throw std::invalid_argument("Invalid roughness model");
    }
    return {z, z.real() * k};
}
} // namespace

Complex FdtdCopper::target(double hz) const {
    auto [smooth, excess] = copper_loss(*this, hz);
    if (roughness == FdtdRoughness::Smooth) return smooth;
    // Kramers-Kronig for exp(+jwt), applied only to the added resistance.
    // Pair frequencies f*exp(±u) about the principal value singularity.
    // X = integral_0^inf [R(f*exp(u))-R(f*exp(-u))] / (pi*sinh(u)) du.
    // The high-frequency resistance grows as sqrt(f), so the tail falls
    // as exp(-u/2). Midpoints avoid subtracting at u = 0.
    constexpr double step = 0.125;
    double x = 0;
    for (double u = step / 2; u < 48; u += step) {
        double ratio = std::exp(u);
        x += (copper_loss(*this, hz * ratio).excess - copper_loss(*this, hz / ratio).excess) / std::sinh(u);
    }
    return smooth + Complex(excess, x * step / std::numbers::pi);
}

Complex FdtdSurface::at(double hz) const {
    check(nonnegative(hz) && nonnegative(dc) && nonnegative(inductance_h), "Invalid sheet");
    Complex z(dc, turn * hz * inductance_h);
    for (auto p : branches) {
        validate(p);
        Complex t(0, turn * hz * p.tau_s);
        z += p.delta * t / (1.0 + t);
    }
    return z;
}

FdtdSurface fit_fdtd_surface(const FdtdCopper& foil, double low, double high, unsigned count) {
    check(positive(low) && positive(high) && high > low && count >= 2 && count <= 64, "Invalid sheet band");
    // Pin R0 to the exact DC sheet resistance. Fit both components with
    // equal relative weight, including an inductor for the high pole tail.
    constexpr unsigned samples = 97;
    using Column = std::array<double, 2 * samples>;
    std::vector<Column> basis(count + 1);
    Column target{};
    double conductance = foil.foil.sigma_s_m * foil.foil.thickness_m;
    for (auto layer : foil.plating) conductance += layer.sigma_s_m * layer.thickness_m;
    FdtdSurface fit{1 / conductance};
    check(positive(fit.dc), "Invalid sheet conductance");
    for (unsigned j = 0; j < count; ++j) {
        double tau = 10 / (turn * low * std::pow(100 * high / low, double(j) / (count - 1)));
        check(positive(tau), "Invalid sheet pole");
        fit.branches.push_back({0, tau});
    }
    for (unsigned i = 0; i < samples; ++i) {
        double f = low * std::pow(high / low, double(i) / (samples - 1));
        auto z = foil.target(f);
        check(positive(z.real()) && positive(z.imag()), "Invalid surface impedance");
        target[2 * i] = 1 - fit.dc / z.real();
        target[2 * i + 1] = 1;
        for (unsigned j = 0; j < count; ++j) {
            Complex t(0, turn * f * fit.branches[j].tau_s);
            auto branch = t / (1.0 + t);
            basis[j][2 * i] = branch.real() / z.real();
            basis[j][2 * i + 1] = branch.imag() / z.imag();
        }
        basis.back()[2 * i + 1] = turn * f / z.imag();
    }
    // Cyclic nonnegative least squares. Precompute the inner products so
    // each coordinate projection costs one short row of the Gram matrix.
    auto dot = [](const auto& a, const auto& b) { return std::inner_product(a.begin(), a.end(), b.begin(), 0.0); };
    std::vector<double> weights(count + 1), rhs(count + 1);
    std::vector<std::vector<double>> gram(count + 1, weights);
    for (unsigned j = 0; j <= count; ++j) {
        rhs[j] = dot(basis[j], target);
        for (unsigned k = 0; k <= j; ++k) gram[j][k] = gram[k][j] = dot(basis[j], basis[k]);
        check(positive(gram[j][j]) && std::isfinite(rhs[j]), "Invalid sheet basis");
    }
    for (unsigned sweep = 0; sweep < 12000; ++sweep) {
        for (unsigned j = 0; j <= count; ++j) {
            double change = (rhs[j] - dot(gram[j], weights)) / gram[j][j];
            weights[j] = std::max(0.0, weights[j] + change);
        }
    }
    for (unsigned j = 0; j < count; ++j) fit.branches[j].delta = weights[j];
    fit.inductance_h = weights.back();
    return fit;
}

namespace {
enum Kind { Dielectric, Magnetic, Conductor };
struct Weight {
    double volume, change, dc_sheet, inductance;
};
struct Geometry {
    const FieldMesh& mesh;
    std::array<const std::vector<double>*, 3> axes{&mesh.x, &mesh.y, &mesh.z};
    double length(const Index& p, int d) const { return ((*axes[d])[p[d] + 1] - (*axes[d])[p[d]]) * 1e-6; }
    double dual(Index p, int d) const {
        double h = p[d] + 1 < axes[d]->size() ? length(p, d) : 0;
        if (p[d]) {
            --p[d];
            h += length(p, d);
        }
        return h / 2;
    }
    double base_er(Index p, bool driven) const {
        auto centre = [&](int d) { return std::midpoint((*axes[d])[p[d]], (*axes[d])[p[d] + 1]); };
        Vec2 q{centre(0), centre(1)};
        double z = centre(2), er = 1, loss = 0;
        if ((mesh.outlines.empty() || std::any_of(mesh.outlines.begin(), mesh.outlines.end(),
                                                  [&](auto& ring) { return point_in_polygon(q, ring); })) &&
            std::none_of(mesh.cutouts.begin(), mesh.cutouts.end(),
                         [&](auto& hole) { return point_in_shape(q, hole); }))
            for (auto& layer : mesh.layers)
                if (layer.epsilon_r && z >= layer.top && z < layer.bottom) {
                    er = layer.epsilon_r;
                    loss = layer.loss_tangent;
                }
        for (auto& body : mesh.bodies)
            if (body.bounds.contains(q) && z >= body.top && z < body.bottom) {
                er = body.epsilon_r;
                loss = 0;
            }
        check(!driven || !loss, "Port drive and electric override would both model layer loss");
        return er;
    }
};

// Each H component adjacent to a foil gets the share of the metal face
// intersecting its dual volume. Opposite sides carry independent currents.
using SheetKey = std::pair<Index, int>;
struct Sheet {
    const FdtdSurface* surface;
    double area;
};

struct Solver final : detail::FieldKernel, detail::FdtdCoupling {
    Geometry grid;
    const FdtdMaterials& materials;
    FdtdMaterialBudget budget;
    std::map<SheetKey, std::vector<Sheet>> sheets;
    std::vector<MaterialSite> sites;
    std::vector<MaterialPole> poles;
    std::vector<Kind> kinds;
    std::vector<Weight> weights;
    std::vector<double> fields;
    std::vector<detail::Phasors> bins;
    const FdtdPort* port = nullptr;
    struct Channel {
        std::size_t index;
        bool branch;
        Kind kind;
        double conductance;
        std::vector<Complex> transform;
    };
    std::vector<Channel> channels;
    std::size_t samples = 0;
    bool monitor = false;
    struct InitialStop {
        FdtdResult result;
    };
    FdtdRequest* settings = nullptr;
    double energy_limit = 0;
    std::size_t nodes = 0, electric = 0;
    double dt = 0, extra = 0;
#ifdef KR_FDTD_METAL
    std::unique_ptr<detail::MaterialDevice> device;
#endif

    Solver(const FieldMesh& mesh, const FdtdMaterials& m) : grid{mesh}, materials(m) {
        for (auto& r : m.regions) {
            for (int d = 0; d < 3; ++d)
                check(r.first[d] < r.end[d] && r.end[d] < grid.axes[d]->size(), "Invalid material region");
            r.magnetic.at(0);
            if (r.electric) r.electric->at(0);
            check(nonnegative(r.magnetic_conductivity), "Invalid magnetic conductivity");
            for (auto& other : m.regions) {
                if (&other == &r) break;
                bool overlap = true;
                for (int d = 0; d < 3; ++d) overlap &= r.first[d] < other.end[d] && other.first[d] < r.end[d];
                check(!overlap, "Overlapping regions");
            }
        }
        for (auto& [id, z] : m.surfaces) z.at(0);
        nodes = mesh.x.size() * mesh.y.size() * mesh.z.size();
    }

    void map_sheets() {
        if (materials.surfaces.empty()) return;
        std::set<Index> solids;
        for (auto cell : grid.mesh.copper)
            if (cell.vertical) solids.insert({cell.x, cell.y, cell.z});

        // A link spans one cell in z. Its exposed sides are impedance
        // boundaries too. Skip internal faces, including those between links.
        std::set<std::tuple<Index, int, bool>> mapped;
        auto add = [&](Index p, int normal, bool high, const FdtdSurface& surface) {
            if (!high) {
                if (!p[normal]) return;
                --p[normal];
            }
            if (p[normal] + 1 >= grid.axes[normal]->size() || solids.contains(p) ||
                !mapped.emplace(p, normal, high).second)
                return;
            int a = (normal + 1) % 3, b = (normal + 2) % 3;
            double area = grid.length(p, a) * grid.length(p, b) / 2;
            for (int d : {a, b})
                for (unsigned i : {0, 1}) {
                    Index face = p;
                    face[d] += i;
                    sheets[{face, d}].push_back({&surface, area});
                }
        };
        for (auto cell : grid.mesh.copper) {
            auto it = materials.surfaces.find(cell.conductor);
            if (it == materials.surfaces.end()) continue;
            Index p{cell.x, cell.y, cell.z};
            for (bool high : {false, true}) {
                add(p, 2, high, it->second);
                if (cell.vertical) {
                    for (int d : {0, 1}) {
                        Index wall = p;
                        wall[d] += high;
                        add(wall, d, high, it->second);
                    }
                }
            }
        }
    }

    // The port kernel has its own coupling. The grid always calls add after
    // validation, so defer geometry access until then.
    void edge(FdtdSite, double&, double, double, double, double) override {}
    void prepare(double step) override { dt = step; }
    double after_curl(std::size_t) override { return extra; }

    void branch(Kind kind, double strength, double a, double b, double x, double loss) {
        if (!strength) return;
        check(positive(strength) && positive(a) && positive(loss), "Invalid ADE scale");
        poles.push_back({strength, a, b, x, loss});
        kinds.push_back(kind);
    }
    void relax(Kind kind, double strength, double tau) {
        branch(kind, strength, dt / (tau + dt / 2), 0, 0, tau / dt);
    }
    void medium(const FdtdMedium& m, Kind kind, double scale) {
        for (auto p : m.debye) relax(kind, scale * p.delta, p.tau_s);
        for (auto p : m.lorentz) {
            double x = p.omega_rad_s * dt / 2, g = p.gamma_per_s * dt;
            double b = 2 * x / (1 + g + x * x);
            branch(kind, scale * p.delta, x * b, b, x, 2 * g);
        }
    }
    void add(std::size_t index, double scale, Difference u, Difference v) override {
        // The port drive owns prepare(dt), so defer coefficient assembly
        // until prepare(result) supplies the exact Courant step.
        sites.push_back({index, 0, 0, u, v, scale, 0, 0});
    }

    void assemble(MaterialSite& site) {
        auto n = site.index % nodes;
        int component = static_cast<int>(site.index / nodes);
        bool e = component < 3;
        int d = component % 3, a = (d + 1) % 3, b = (d + 2) % 3;
        Index p{n % grid.mesh.x.size(), n / grid.mesh.x.size() % grid.mesh.y.size(),
                n / (grid.mesh.x.size() * grid.mesh.y.size())};
        double volume = e ? grid.length(p, d) * grid.dual(p, a) * grid.dual(p, b)
                          : grid.dual(p, d) * grid.length(p, a) * grid.length(p, b);
        double change = 0, sheet_loss = 0, conductivity = 0, inductance = 0;
        site.begin = poles.size();
        for (auto& r : materials.regions) {
            if (e && !r.electric) continue;
            double fraction = 0;
            // Four incident cells on an E edge, two on an H face.
            for (int i = 0; i < (e ? 4 : 2); ++i) {
                Index q = p;
                if (i & 1) --q[e ? a : d];
                if (i & 2) --q[b];
                bool inside = true;
                for (int j = 0; j < 3; ++j) inside &= q[j] >= r.first[j] && q[j] < r.end[j];
                if (!inside) continue;
                double weight = e ? grid.length(q, a) * grid.length(q, b) / (4 * grid.dual(p, a) * grid.dual(p, b))
                                  : grid.length(q, d) / (2 * grid.dual(p, d));
                fraction += weight;
                if (e) change += weight * eps * (r.electric->infinity - grid.base_er(q, port != nullptr));
            }
            if (!fraction) continue;
            if (e) {
                if (port && component == FdtdSite::Ez && p[2] >= port->signal.z && p[2] < port->ground.z) {
                    bool x = port->direction == FdtdDirection::positive_x ||
                             port->direction == FdtdDirection::negative_x;
                    check(p[x ? 0 : 1] != port->plane || std::find(port->strips.begin(), port->strips.end(),
                                                                   p[x ? 1 : 0]) == port->strips.end(),
                          "Electric override intersects port gap");
                }
                medium(*r.electric, Dielectric, fraction * eps);
            } else {
                change += fraction * mu * (r.magnetic.infinity - 1);
                conductivity += fraction * r.magnetic_conductivity;
                medium(r.magnetic, Magnetic, fraction * mu);
            }
        }
        if (!e) {
            auto it = sheets.find({p, d});
            if (it != sheets.end())
                for (auto [surface, area] : it->second) {
                    // The ideal series inductor adds H-field storage
                    // directly to the mass, with no ADE pole or heat.
                    inductance += surface->inductance_h * area / volume;
                    sheet_loss += surface->dc * area / volume;
                    for (auto pole : surface->branches)
                        relax(Conductor, pole.delta * pole.tau_s * area / volume, pole.tau_s);
                }
        }
        site.end = poles.size();
        site.damping = (conductivity + sheet_loss) * dt;
        double mass = std::abs(dt / site.drive) + change + inductance;
        check(positive(mass), "Invalid constitutive coefficient");
        double denominator = mass + site.damping / 2;
        for (auto i = site.begin; i < site.end; ++i) denominator += poles[i].strength * poles[i].a / 2;
        check(positive(denominator) && positive(1 / denominator), "Invalid material update");
        site.inverse = 1 / denominator;
        site.drive = e ? dt : -dt;
        if (monitor) {
            auto channel = [&](std::size_t index, bool branch, Kind kind, double g) {
                if (g > 0)
                    channels.push_back(
                        {index, branch, kind, g * volume, std::vector<Complex>(port->frequencies_hz.size())});
            };
            channel(weights.size(), false, Conductor, sheet_loss);
            channel(weights.size(), false, Magnetic, conductivity);
            for (auto j = site.begin; j < site.end; ++j)
                channel(j, true, kinds[j], poles[j].strength * poles[j].loss / dt);
        }
        weights.push_back({volume, change, sheet_loss, inductance});
        electric += e;
    }

    void prepare(FdtdResult& result, std::size_t count) override {
        dt = result.dt;
        bins.resize(count);
        map_sheets();
        for (auto& s : sites) assemble(s);
        fields.resize(6 * nodes);
        for (std::size_t i = 0; i < sites.size(); ++i) {
            auto index = sites[i].index;
            auto value = result.fields[index % nodes][index / nodes];
            result.energy.front().joules +=
                0.5 * weights[i].volume * (weights[i].change + weights[i].inductance) * value * value;
        }
        if (settings) {
            settings->energy_limit_j = energy_limit;
            if (result.energy.front().joules > energy_limit) {
                result.stop = FdtdStop::energy_limit;
                throw InitialStop{std::move(result)};
            }
        }
#ifdef KR_FDTD_METAL
        if (materials.backend == FdtdBackend::metal)
            device = detail::open_material_device(nodes, electric, sites.size(), poles.size(), budget.device);
#endif
    }

    double derivative(std::size_t n, Difference diff, double& psi) {
        auto read = [&](auto offset) { return offset == Difference::zero ? 0.0 : fields[n + offset]; };
        auto value = (read(diff.hi) - read(diff.lo)) / diff.spacing;
        if (diff.a == 0) return value;
        psi = diff.b * psi + diff.a * value;
        return value + psi;
    }

    // Crank-Nicolson eliminates all branch currents before the field solve.
    // dq = a*(field_mid-q) + b*p. For a resonator dq = 2*x*p_mid.
    // Two adjacent sites can share a vector loop even with different media.
    template <class T> void update(MaterialSite* pair) {
        constexpr bool scalar = std::is_same_v<T, double>;
        auto read = [&](auto get) -> T {
            if constexpr (scalar)
                return get(pair[0]);
            else
                return T{get(pair[0]), get(pair[1])};
        };
        auto store = [&](auto ref, T value) {
            if constexpr (scalar)
                ref(pair[0]) = value;
            else {
                ref(pair[0]) = value[0];
                ref(pair[1]) = value[1];
            }
        };
        auto field = [&](auto& s) -> double& { return fields[s.index]; };
        T old = read(field);
        T curl = read([&](auto& s) {
            auto n = s.index % nodes;
            return derivative(n, s.u, s.psi_u) - derivative(n, s.v, s.psi_v);
        });
        T rhs = read([](auto& s) { return s.drive; }) * curl - read([](auto& s) { return s.damping; }) * old;
        auto count = pair->end - pair->begin;
        auto pole = [&](auto i, auto member) {
            return [&, i, member](auto& site) -> double& { return poles[site.begin + i].*member; };
        };
        for (std::size_t i = 0; i < count; ++i) {
            T free = read(pole(i, &MaterialPole::a)) * (old - read(pole(i, &MaterialPole::q))) +
                     read(pole(i, &MaterialPole::b)) * read(pole(i, &MaterialPole::p));
            rhs = rhs - read(pole(i, &MaterialPole::strength)) * free;
        }
        T delta = rhs * read([](auto& s) { return s.inverse; });
        T mid = old + delta * 0.5;
        store(field, old + delta);
        store([](auto& site) -> double& { return site.mid; }, mid);
        for (std::size_t i = 0; i < count; ++i) {
            T q = read(pole(i, &MaterialPole::q)), p = read(pole(i, &MaterialPole::p));
            T dq = read(pole(i, &MaterialPole::a)) * (mid - q) + read(pole(i, &MaterialPole::b)) * p;
            store(pole(i, &MaterialPole::q), q + dq);
            if (poles[pair->begin + i].x) {
                T rate = dq / (read(pole(i, &MaterialPole::x)) * 2.0);
                store(pole(i, &MaterialPole::p), rate * 2.0 - p);
                store(pole(i, &MaterialPole::rate), rate);
            } else
                store(pole(i, &MaterialPole::rate), dq);
        }
    }

    void half(std::size_t first, std::size_t end) {
        for (auto i = first; i < end; ++i) {
#if defined(__aarch64__) && defined(__ARM_NEON)
            if (materials.backend == FdtdBackend::planes && i + 1 < end) {
                auto& a = sites[i];
                auto& b = sites[i + 1];
                bool match = a.end - a.begin == b.end - b.begin;
                for (auto j = a.begin; match && j < a.end; ++j)
                    match = (poles[j].x == 0) == (poles[b.begin + (j - a.begin)].x == 0);
                if (match) {
                    update<float64x2_t>(&a);
                    ++budget.vector_pairs;
                    ++i;
                    continue;
                }
            }
#endif
            update<double>(&sites[i]);
        }
    }

    void account() {
        double sheet = 0, magnetic = 0, dielectric = 0;
        extra = 0;
        budget.internal_j = budget.polarization_j = budget.magnetization_j = 0;
        for (std::size_t i = 0; i < sites.size(); ++i) {
            const auto& s = sites[i];
            auto [volume, change, dc, inductance] = weights[i];
            double f = fields[s.index];
            extra += 0.5 * change * volume * f * f;
            budget.internal_j += 0.5 * inductance * volume * f * f;
            double surface = dc * dt;
            sheet += surface * volume * s.mid * s.mid;
            magnetic += (s.damping - surface) * volume * s.mid * s.mid;
            for (auto j = s.begin; j < s.end; ++j) {
                const auto& p = poles[j];
                double energy = 0.5 * volume * p.strength * (p.q * p.q + p.p * p.p);
                double loss = volume * p.strength * p.loss * p.rate * p.rate;
                switch (kinds[j]) {
                case Conductor:
                    sheet += loss;
                    budget.internal_j += energy;
                    break;
                case Magnetic:
                    magnetic += loss;
                    budget.magnetization_j += energy;
                    break;
                case Dielectric:
                    dielectric += loss;
                    budget.polarization_j += energy;
                    break;
                }
            }
        }
        extra += budget.internal_j + budget.polarization_j + budget.magnetization_j;
        budget.magnetic_j += magnetic;
        budget.dielectric_j += dielectric;
        budget.conductor_j += sheet;
        budget.conductor_w = sheet / dt;
    }

    void advance(FdtdResult& r) override {
        // A port owns the grid coupling. Fold the previous material sample
        // into its energy history before the drive assesses the tail.
        if (port && r.steps) r.energy.back().joules += extra;
        for (auto& s : sites) fields[s.index] = r.fields[s.index % nodes][s.index / nodes];
#ifdef KR_FDTD_METAL
        if (device) {
            device->step(fields, sites, poles);
            ++budget.metal_steps;
        } else
#endif
        {
            half(electric, sites.size());
            half(0, electric);
        }
        for (auto& s : sites) r.fields[s.index % nodes][s.index / nodes] = fields[s.index];
        account();
        ++samples;
        if (monitor) {
            for (std::size_t i = 0; i < port->frequencies_hz.size(); ++i) {
                auto phase = std::polar(1.0, -turn * port->frequencies_hz[i] * dt * r.steps);
                for (auto& ch : channels) {
                    double value = ch.branch ? poles[ch.index].rate : sites[ch.index].mid;
                    ch.transform[i] += value * phase;
                }
            }
        }
    }

    void finish_port(FdtdReflection& result) {
        // The last sample has no subsequent advance. Bound the residual
        // conservatively by adding its positive correction to the tail max.
        result.residual_j += std::max(0.0, extra);
        if (result.converged && result.residual_j > 1e-12 * result.peak_j) {
            result.converged = false;
            for (auto& bin : result.bins) {
                bin.state = FdtdBinState::truncated;
                bin.s11.reset();
            }
        }
        if (!monitor || !samples) return;
        double scale = 2.0 / samples;
        for (std::size_t i = 0; i < port->frequencies_hz.size(); ++i) {
            FdtdMaterialPower power{port->frequencies_hz[i]};
            for (auto& ch : channels) {
                double watts = 0.5 * ch.conductance * std::norm(ch.transform[i] * scale);
                switch (ch.kind) {
                case Magnetic:
                    power.magnetic_w += watts;
                    break;
                case Dielectric:
                    power.dielectric_w += watts;
                    break;
                case Conductor:
                    power.conductor_w += watts;
                    break;
                }
            }
            budget.spectrum.push_back(power);
        }
    }

    void accumulate(std::span<detail::Phasors> terms) override {
        for (std::size_t i = 0; i < terms.size(); ++i)
            for (std::size_t j = 0; j < 4; ++j) {
                bins[i][j] += terms[i][j];
                terms[i][j] = bins[i][j];
            }
    }
};

bool legacy(const FdtdMaterials& m) {
    bool valid = m.backend == FdtdBackend::reference || m.backend == FdtdBackend::planes;
#ifdef KR_FDTD_METAL
    valid |= m.backend == FdtdBackend::metal;
#endif
    check(valid, "Unsupported material backend");
    for (auto& [id, z] : m.surfaces)
        if (z.dc || z.inductance_h || !z.branches.empty()) return false;
    for (auto& r : m.regions)
        if (r.magnetic.infinity != 1 || r.magnetic_conductivity || !r.magnetic.debye.empty() ||
            !r.magnetic.lorentz.empty() || r.electric)
            return false;
    return true;
}
} // namespace

FdtdMaterialResult solve_fdtd_materials(const FieldMesh& mesh, const FdtdRequest& request,
                                        const FdtdMaterials& materials) {
    Solver solver(mesh, materials);
    if (legacy(materials)) return {solve_fdtd_cpu(mesh, request), {}};
    // The pinned grid samples seed energy before describing the kernel.
    // Delay its limit test until the corrected mass is available, then
    // restore the ordinary grid guard for every subsequent sample.
    auto settings = request;
    if (positive(request.energy_limit_j) && !request.initial.empty()) {
        solver.settings = &settings;
        solver.energy_limit = request.energy_limit_j;
        settings.energy_limit_j = 0;
    }
    try {
        auto run = detail::solve_kernel(mesh, settings, &solver, &solver, 0);
        return {std::move(run), std::move(solver.budget)};
    } catch (Solver::InitialStop& stop) {
        return {std::move(stop.result), {}};
    }
}

FdtdReflection solve_fdtd_material_port(const FieldMesh& mesh, const FdtdRequest& request, const FdtdPort& port,
                                        const FdtdMaterials& materials, FdtdMaterialBudget* budget) {
    Solver solver(mesh, materials);
    if (legacy(materials)) {
        if (budget) *budget = {};
        return solve_fdtd_port(mesh, request, port);
    }
    solver.port = &port;
    solver.monitor = budget != nullptr;
    auto result = detail::port_kernel(mesh, request, port, &solver);
    solver.finish_port(result);
    if (budget) *budget = std::move(solver.budget);
    return result;
}
} // namespace kr

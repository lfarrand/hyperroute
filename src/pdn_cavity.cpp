// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pdn_cavity.hpp"
#include "kr/mlcc_impedance.hpp"
#include "kr/pex_extract.hpp"
#include "kr/spice_sim.hpp"
#include "pdn_ports.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <iomanip>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
using Complex = std::complex<double>;
using Vector = std::vector<double>;
using Matrix = std::vector<Vector>;
using Row = std::vector<Complex>;
constexpr double pi = std::numbers::pi;
constexpr double c0 = 299792458;
constexpr double mu0 = 4e-7 * pi;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

struct Port {
    std::string name;
    Vec2 position;
    double r, l, c;
};

struct Mode {
    std::string name;
    double k2;
    Vector phi;  // Mode shape at each port, normalized to unit area mean square.
};

struct Plane {
    double area, h, er, df, sheet_r;
    std::vector<Mode> modes;
};

struct Fill {
    Box box;
    std::vector<std::pair<const KiCadZone*, const KiCadFilledPolygon*>> polygons;

    Fill(const KiCadPcb& pcb, const std::string& net, const std::string& layer) {
        for (const auto& z : pcb.zones) {
            if (z.net_name != net || z.is_keepout) continue;
            for (const auto& f : z.filled_polygons) {
                if (f.layer != layer || f.pts_um.size() < 3) continue;
                polygons.emplace_back(&z, &f);
                for (Vec2 p : f.pts_um) box.add(p);
            }
        }
    }

    bool contains(Vec2 p) const {
        for (const auto& [z, f] : polygons)
            if (z->contains(p) && point_in_polygon(p, f->pts_um)) return true;
        return false;
    }

    bool rectangle() const {
        if (polygons.size() != 1 || !polygons.front().first->cutouts_um.empty()) return false;
        const auto& pts = polygons.front().second->pts_um;
        if (pts.size() != 4) return false;
        Vec2 prev = pts.back();
        for (Vec2 p : pts) {
            if ((p.x != box.x0 && p.x != box.x1) || (p.y != box.y0 && p.y != box.y1) ||
                ((p.x == prev.x) == (p.y == prev.y))) return false;
            prev = p;
        }
        return true;
    }
};

// Cyclic symmetric Jacobi rotations. A fixed pair order also fixes the basis
// in a repeated eigenspace. The mesh has at most 16 x 16 cells.
Matrix eigenvectors(Matrix& a) {
    const auto n = a.size();
    Matrix v(n, Vector(n));
    double scale = 0;
    for (std::size_t i = 0; i < n; ++i) {
        v[i][i] = 1;
        scale = std::max(scale, a[i][i]);
    }
    for (int sweep = 0; sweep < 64; ++sweep) {
        bool changed = false;
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = i + 1; j < n; ++j) {
                if (std::abs(a[i][j]) <= 1e-13 * scale) continue;
                changed = true;
                const double q = (a[j][j] - a[i][i]) / (2 * a[i][j]);
                const double t = std::copysign(1.0, q) / (std::abs(q) + std::hypot(q, 1.0));
                const double c = 1 / std::sqrt(1 + t*t), s = c*t;
                a[i][i] -= t*a[i][j];
                a[j][j] += t*a[i][j];
                a[i][j] = a[j][i] = 0;
                for (std::size_t k = 0; k < n; ++k) {
                    if (k != i && k != j) {
                        const double x = a[k][i], y = a[k][j];
                        a[k][i] = a[i][k] = c*x - s*y;
                        a[k][j] = a[j][k] = s*x + c*y;
                    }
                    const double x = v[k][i], y = v[k][j];
                    v[k][i] = c*x - s*y;
                    v[k][j] = s*x + c*y;
                }
            }
        }
        if (!changed) return v;
    }
    throw std::runtime_error("The plane mesh did not converge.");
}

Plane cavity(const KiCadPcb& pcb, const PdnRailImpedanceReport& rail, const std::vector<Port>& ports,
             double fmax, PdnCavityAc& result) {
    const auto& pair = rail.plane_pair;
    result.supply_layer = pair.supply_layer;
    result.return_layer = pair.return_layer;
    const auto* a = pcb.stackup.find_copper(pair.supply_layer);
    const auto* b = pcb.stackup.find_copper(pair.return_layer);
    const auto plies = pcb.stackup.dielectrics_between(pair.supply_layer, pair.return_layer);
    require(a && b && std::abs(a->copper_order - b->copper_order) == 1 && !plies.empty() &&
            a->thickness_um.value_or(0) > 0 && b->thickness_um.value_or(0) > 0,
            "Specify adjacent planes and both copper thicknesses.");
    Plane plane{};
    double series = 0, loss = 0;
    for (const auto* ply : plies) {
        require(ply->thickness_um.value_or(0) > 0 && ply->epsilon_r.value_or(0) >= 1 &&
                ply->loss_tangent.value_or(-1) >= 0, "Specify dielectric thickness, Dk and Df.");
        const double h = *ply->thickness_um * 1e-6;
        plane.h += h;
        series += h / *ply->epsilon_r;
        loss += h * *ply->loss_tangent / *ply->epsilon_r;
    }
    plane.er = plane.h / series;
    plane.df = loss / series;
    plane.sheet_r = (1 / *a->thickness_um + 1 / *b->thickness_um) * 1e6 / PexOptions{}.copper_conductivity_s_m;
    const Fill power(pcb, rail.rail_net, pair.supply_layer), ground(pcb, rail.return_net, pair.return_layer);
    const double x0 = std::max(power.box.x0, ground.box.x0), y0 = std::max(power.box.y0, ground.box.y0);
    const double w = (std::min(power.box.x1, ground.box.x1) - x0) * 1e-6;
    const double h = (std::min(power.box.y1, ground.box.y1) - y0) * 1e-6;
    require(w > 0 && h > 0 && std::isfinite(w*h), "The plane bounds are invalid.");
    auto inside = [&](Vec2 p) { return power.contains(p) && ground.contains(p); };
    for (const auto& port : ports)
        require(inside(port.position), "Port outside the common fill: " + port.name);
    const double wavelength = c0 / (std::sqrt(plane.er)*fmax);
    if (power.rectangle() && ground.rectangle()) {
        result.method = "rectangle";
        require(std::max(w,h) <= 6*wavelength, "The frequency exceeds the rectangle mode limit.");
        plane.area = w*h;
        for (int m = 0; m <= 16; ++m) {
            for (int n = 0; n <= 16; ++n) {
                if (m == 0 && n == 0) continue;
                Mode mode{std::to_string(m) + "," + std::to_string(n),
                          pi*pi*(m*m/(w*w) + n*n/(h*h)), {}};
                for (const auto& p : ports) {
                    const double x = (p.position.x - x0)*1e-6 / w;
                    const double y = (p.position.y - y0)*1e-6 / h;
                    mode.phi.push_back(std::sqrt((m ? 2.0 : 1.0)*(n ? 2.0 : 1.0)) *
                                       std::cos(m*pi*x)*std::cos(n*pi*y));
                }
                plane.modes.push_back(std::move(mode));
            }
        }
    } else {
        result.method = "mesh";
        const double pitch = std::max(w,h) / 16;
        const int nx = std::max(1, static_cast<int>(std::round(w/pitch)));
        const int ny = std::max(1, static_cast<int>(std::round(h/pitch)));
        const double dx = w/nx, dy = h/ny;
        require(std::max(dx,dy) <= wavelength/8, "The plane mesh needs eight cells per wavelength.");
        std::vector<int> cells(nx*ny, -1);
        int count = 0;
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x)
                if (inside({x0 + (x+0.5)*dx*1e6, y0 + (y+0.5)*dy*1e6})) cells[y*nx+x] = count++;
        require(count >= 2, "The overlap is too small for the mesh.");
        plane.area = count*dx*dy;
        std::vector<int> indices;
        for (const auto& p : ports) {
            const int x = std::clamp(static_cast<int>((p.position.x-x0)*1e-6/dx), 0, nx-1);
            const int y = std::clamp(static_cast<int>((p.position.y-y0)*1e-6/dy), 0, ny-1);
            require(cells[y*nx+x] >= 0, "The mesh cannot resolve port " + p.name);
            indices.push_back(cells[y*nx+x]);
        }
        // PEEC cells have C = epsilon dx dy / gap and one series sheet
        // branch per shared edge. An exposed edge carries no normal current.
        Matrix lap(count, Vector(count));
        auto edge = [&](int i, int j, double d) {
            if (i < 0 || j < 0) return;
            const double g = 1/(d*d);
            lap[i][i] += g;
            lap[j][j] += g;
            lap[i][j] -= g;
            lap[j][i] -= g;
        };
        for (int i = 0; i < nx*ny; ++i) {
            if (i % nx) edge(cells[i], cells[i-1], dx);
            if (i >= nx) edge(cells[i], cells[i-nx], dy);
        }
        const Matrix v = eigenvectors(lap);
        for (int i = 0; i < count; ++i) {
            if (lap[i][i] < 1e-8 / (pitch*pitch)) continue;
            Mode mode{"", lap[i][i], {}};
            for (int k : indices) mode.phi.push_back(std::sqrt(count)*v[k][i]);
            plane.modes.push_back(std::move(mode));
        }
        require(plane.modes.size()+1 == static_cast<std::size_t>(count), "The mesh has disconnected islands.");
    }
    std::stable_sort(plane.modes.begin(), plane.modes.end(),
                     [](const Mode& x, const Mode& y) { return x.k2 < y.k2; });
    int index = 0;
    for (auto& mode : plane.modes) {
        if (mode.name.empty()) mode.name = "mesh " + std::to_string(++index);
        const double hz = c0 * std::sqrt(mode.k2 / plane.er) / (2*pi);
        if (hz <= fmax) result.modes.emplace_back(mode.name, hz);
    }
    return plane;
}

Row solve(std::vector<Row>& a) {
    const auto n = a.size();
    for (std::size_t i = 0; i < n; ++i) {
        auto pivot = i;
        for (auto k = i+1; k < n; ++k)
            if (std::abs(a[k][i]) > std::abs(a[pivot][i])) pivot = k;
        std::swap(a[i], a[pivot]);
        require(std::abs(a[i][i]) > 0, "The port matrix is singular.");
        for (auto j = n; j > i; --j) a[i][j] /= a[i][i];
        for (std::size_t k = 0; k < n; ++k) {
            if (k == i) continue;
            for (auto j = i+1; j <= n; ++j) a[k][j] -= a[k][i]*a[i][j];
        }
    }
    Row x;
    for (const auto& r : a) x.push_back(r.back());
    return x;
}

// Inject 1 A at port 0. Unknowns are the uniform plane voltage (index
// zero) and currents into the VRM and capacitors. Keeping the uniform
// mode in KCL avoids subtracting two unbounded impedances near DC.
PdnCavitySample sample(const Plane& plane, const std::vector<Port>& ports, double hz,
                       PdnCavityPeak* peak = nullptr, std::size_t changed = 0,
                       Complex mounted = {}, detail::MlccSolution* measured = nullptr) {
    const auto n = ports.size();
    const double w = 2*pi*hz;
    const Complex sheet(plane.sheet_r, w*mu0*plane.h);
    const Complex shunt = Complex(plane.df, 1) * (w*plane.er*plane.area/(mu0*c0*c0*plane.h));
    std::vector<Row> g(n, Row(n));
    auto impedance = [&](const Mode& m) { return 1.0 / (shunt + plane.area*m.k2/sheet); };
    for (const auto& m : plane.modes) {
        const auto z = impedance(m);
        for (std::size_t i = 0; i < n; ++i) {
            const Complex zi = z*m.phi[i];
            for (std::size_t j = 0; j < n; ++j) g[i][j] += zi*m.phi[j];
        }
    }
    std::vector<Row> a(n, Row(n+1));
    a[0][0] = shunt;
    a[0][n] = 1;
    for (std::size_t i = 1; i < n; ++i) {
        const auto& p = ports[i];
        if (p.c > 0 && hz == 0) {
            a[i][i] = 1;
            continue;
        }
        a[0][i] = 1;
        a[i][0] = -1;
        a[i][n] = g[i][0];
        for (std::size_t j = 1; j < n; ++j) a[i][j] = g[i][j];
        a[i][i] += i == changed ? mounted : Complex(p.r, w*p.l - (p.c > 0 ? 1/(w*p.c) : 0));
    }
    if (measured) {
        auto unit = a;
        for (std::size_t i = 0; i < n; ++i) unit[i][n] = i == changed ? 1 : 0;
        measured->inverse_diagonal = solve(unit)[changed];
    }
    const Row x = solve(a);
    if (measured) {
        for (std::size_t i = 2; i < n; ++i) measured->point.currents_a.emplace(ports[i].name, x[i]);
    }
    auto voltage = [&](std::size_t i) {
        auto v = x[0] + g[i][0];
        for (std::size_t j = 1; j < n; ++j) v -= g[i][j]*x[j];
        return v;
    };
    const auto z11 = voltage(0) + Complex(ports[0].r, w*ports[0].l);
    const auto z21 = voltage(1);  // VRM contact on the plane, before its series escape path.
    require(std::isfinite(std::abs(z11)) && std::isfinite(std::abs(z21)), "Invalid port impedance.");
    if (peak) {
        *peak = {hz, std::abs(z11), "uniform", "VRM"};
        double best = std::abs(x[0]);
        for (const auto& m : plane.modes) {
            Complex drive = m.phi[0];
            for (std::size_t i = 1; i < n; ++i) drive -= m.phi[i]*x[i];
            const double term = std::abs(impedance(m)*drive*m.phi[0]);
            if (term > best) {
                best = term;
                peak->mode = m.name;
            }
        }
        best = 0;
        for (std::size_t i = 2; i < n; ++i) {
            if (std::abs(x[i]) > best) {
                best = std::abs(x[i]);
                peak->branch = ports[i].name;
            }
        }
    }
    return {hz, z11, z21};
}

const KiCadPad& pad(const KiCadPcb& pcb, const std::string& net, const std::string& key, bool capacitor) {
    const KiCadPad* hit = nullptr;
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (p.net_name != net || (capacitor ? fp.reference : fp.reference+"."+p.pad_number) != key) continue;
            require(!hit, "Ambiguous rail port: " + key);
            hit = &p;
        }
    }
    require(hit, "Missing rail port: " + key);
    return *hit;
}

std::vector<Port> ac_ports(const KiCadPcb& pcb, const PdnCavityRequest& q,
                           const PdnRailImpedanceReport& rail) {
    require(rail.capacitors.size() <= 32, "The cavity supports up to 32 capacitors.");
    require(rail.plane_pair.present, "Supply and return fills have no common area.");
    std::vector<const KiCadPad*> pads{&pad(pcb, q.net, q.load, false), &pad(pcb, q.net, q.vrm, false)};
    for (const auto& cap : rail.capacitors) pads.push_back(&pad(pcb, q.net, cap.reference, true));
    const auto contacts = detail::pdn_plane_contacts(pcb, rail, pads);
    std::vector<Port> ports{{q.load, contacts[0].position_um, contacts[0].r_ohm, contacts[0].l_h, 0},
                            {q.vrm, contacts[1].position_um, rail.vrm.r_ohm + contacts[1].r_ohm,
                             rail.vrm.l_h + contacts[1].l_h, 0}};
    for (const auto& cap : rail.capacitors) {
        ports.push_back({cap.reference, contacts[ports.size()].position_um, cap.esr_ohm + cap.mount_r_ohm,
                         cap.esl_h + cap.mount_l_h, cap.effective_capacitance_f});
    }
    return ports;
}

PdnCavityAc ac_analysis(const KiCadPcb& pcb, const PdnCavityRequest& q,
                        const PdnRailImpedanceReport& rail) {
    const auto ports = ac_ports(pcb, q, rail);
    PdnCavityAc result;
    result.target_ohm = rail.target_impedance_ohm;
    const auto plane = cavity(pcb, rail, ports, q.f_max_hz, result);
    std::set<double> frequencies{0, q.f_max_hz};
    for (int i = 0; i < 720; ++i)
        frequencies.insert(q.f_max_hz*std::pow(10.0, (i-720)/80.0));
    for (const auto& mode : result.modes) {
        for (int k = -10; k <= 10; ++k) {
            const double hz = mode.second*(1 + k*0.002);
            if (hz <= q.f_max_hz) frequencies.insert(hz);
        }
    }
    for (double hz : frequencies) {
        auto& sweep = result.sweep;
        sweep.push_back(sample(plane, ports, hz));
        if (result.target_ohm && std::abs(sweep.back().z11) > *result.target_ohm) ++result.above_target;
        const auto n = sweep.size();
        if (n < 3) continue;
        const auto& mid = sweep[n-2];
        if (std::abs(mid.z11) > std::abs(sweep[n-3].z11) && std::abs(mid.z11) > std::abs(sweep.back().z11) &&
            std::abs(mid.z11) > 1.000001*std::min(std::abs(sweep[n-3].z11), std::abs(sweep.back().z11)))
            sample(plane, ports, mid.hz, &result.peaks.emplace_back());
    }
    return result;
}

PdnCavityStep transient(const KiCadPcb& pcb, const PdnCavityRequest& q,
                        const PdnRailImpedanceReport& rail) {
    require(rail.target_voltage_v.value_or(0) > 0 && rail.target_current_step_a.value_or(0) > 0 &&
            q.rise_s > 0 && q.hold_s > 0, "Specify nominal voltage, current step, rise time and hold time.");
    const double nominal = *rail.target_voltage_v;
    require(q.v_min < nominal && nominal < q.v_max, "The voltage limits must bracket the nominal voltage.");
    const double release = 2*q.rise_s + q.hold_s;
    // Reserve a second observation interval to check for a later excursion.
    const double stop = release + 10*(q.hold_s + q.rise_s);
    const double dt = q.rise_s/1000;
    require(std::isfinite(stop) && dt > 0 && stop/dt < 100000,
            "The initial pulse grid exceeds the sample limit.");
    PexOptions opt;
    opt.include_nets = {q.net};
    opt.reference_nets = {rail.return_net};
    // The AC sweep endpoint must not change the circuit under test.
    // Keep the PEX default as a floor and resolve at least 1/rise.
    opt.f_max_hz = std::max(opt.f_max_hz, 1/q.rise_s);
    opt.skin_effect = false;
    const auto pex = extract_pex(pcb, opt);
    require(pex.ok, pex.error);
    require(pex.stackup_complete && pex.warnings.empty(),
            pex.warnings.empty() ? "Incomplete PEX stackup." : pex.warnings.front());
    require(pex.nets.size() == 1 && pex.nets[0].net_name == q.net, "PEX needs one exact rail name.");
    std::map<std::string, std::string> names{{"0", "0"}};
    auto node = [&](const std::string& id) {
        return names.try_emplace(id, "p"+std::to_string(names.size())).first->second;
    };
    auto port = [&](const std::string& key, bool cap) {
        const auto& p = pad(pcb, q.net, key, cap);
        for (const auto& candidate : pex.ports)
            if (candidate.footprint_ref == p.footprint_ref && candidate.pad_number == p.pad_number)
                return node(candidate.port_name);
        throw std::runtime_error("No PEX port for " + key);
    };
    const auto load = port(q.load, false), source = port(q.vrm, false);
    require(load != source, "The PEX ports coincide.");
    std::map<std::string, std::vector<std::string>> links;
    auto connect = [&](const auto& part) {
        const auto a = node(part.node_a), b = node(part.node_b);
        links[a].push_back(b);
        links[b].push_back(a);
    };
    for (const auto& r : pex.resistors) connect(r);
    for (const auto& l : pex.inductors) connect(l);
    std::set<std::string> reached{source};
    std::vector<std::string> queue{source};
    for (std::size_t i = 0; i < queue.size(); ++i) {
        for (const auto& next : links[queue[i]])
            if (reached.insert(next).second) queue.push_back(next);
    }
    require(reached.contains(load), "PEX has no DC path from the VRM to the load.");
    for (const auto& cap : rail.capacitors)
        require(reached.contains(port(cap.reference, true)), "PEX has no DC path to " + cap.reference);
    std::ostringstream deck;
    deck.imbue(std::locale::classic());
    deck << std::setprecision(17) << "* HyperRoute PDN step\n";
    // Keep all extracted rail branches. Only numeric IDs enter the deck.
    auto emit = [&](const auto& part, double value) {
        deck << part.name << ' ' << node(part.node_a) << ' ' << node(part.node_b) << ' ' << value << '\n';
    };
    for (const auto& r : pex.resistors) emit(r, r.r_ohm);
    for (const auto& l : pex.inductors) emit(l, l.l_h);
    for (const auto& c : pex.capacitors) emit(c, c.c_f);
    for (const auto& k : pex.mutual_inductances)
        deck << k.name << ' ' << k.inductor_a << ' ' << k.inductor_b << ' ' << k.k << '\n';

    // PEX already contains the supply tracks and vias. Add only the
    // component parasitics, with the return plane as the ideal reference.
    auto series = [&](const std::string& id, std::string from, double r, double l) {
        if (r > 0) {
            deck << "Rx" << id << ' ' << from << " r" << id << ' ' << r << '\n';
            from = "r"+id;
        }
        if (l > 0) {
            deck << "Lx" << id << ' ' << from << " l" << id << ' ' << l << '\n';
            from = "l"+id;
        }
        return from;
    };
    const auto supply = series("src", source, rail.vrm.r_ohm, rail.vrm.l_h);
    deck << "Vsrc " << supply << " 0 " << nominal << '\n';
    int seq = 0;
    for (const auto& cap : rail.capacitors) {
        const auto id = std::to_string(++seq);
        const auto end = series(id, port(cap.reference, true), cap.esr_ohm, cap.esl_h);
        deck << "Cx" << id << ' ' << end << " 0 " << cap.effective_capacitance_f << '\n';
    }
    deck << "Istep " << load << " 0 PULSE(0 " << *rail.target_current_step_a << " 0 " << q.rise_s
         << ' ' << q.rise_s << ' ' << q.hold_s << ' ' << 2*stop << ")\n.tran " << dt << ' ' << stop
         << "\n.probe " << load << "\n.end\n";
    PdnCavityStep result{};
    result.deck = deck.str();
    const auto sim = simulate_spice_pulse(result.deck, q.v_min, q.v_max);
    result.pex_hz = opt.f_max_hz;
    result.stop_s = stop;
    result.max_step_s = sim.max_step_s;
    result.refinement_error_v = sim.error_v;
    result.confirmation_s = sim.guard_s;
    result.settling_s = sim.settling_s;
    result.settling_reason = sim.reason;
    result.dv_min = sim.minimum - nominal;
    result.dv_max = sim.maximum - nominal;
    result.lower_margin_v = sim.minimum - q.v_min;
    result.upper_margin_v = q.v_max - sim.maximum;
    return result;
}
}  // namespace

PdnCavityRequest parse_pdn_cavity(std::string_view spec) {
    const std::invalid_argument bad("Use --pdn-cavity NET=LOAD:VRM[:FMAX_MHZ[:RISE_NS:HOLD_NS:VMIN:VMAX]].");
    const auto eq = spec.find('=');
    if (eq == 0 || eq == spec.npos) throw bad;
    PdnCavityRequest q;
    q.net = spec.substr(0, eq);
    spec.remove_prefix(eq+1);
    std::vector<std::string_view> parts;
    for (;;) {
        const auto sep = spec.find(':');
        parts.push_back(spec.substr(0, sep));
        if (sep == spec.npos) break;
        spec.remove_prefix(sep+1);
    }
    if (parts.size() != 2 && parts.size() != 3 && parts.size() != 7) throw bad;
    q.load = parts[0];
    q.vrm = parts[1];
    auto valid = [](std::string_view key) {
        const auto dot = key.rfind('.');
        return dot != key.npos && dot > 0 && dot+1 < key.size();
    };
    if (q.load == q.vrm || !valid(q.load) || !valid(q.vrm)) throw bad;
    auto number = [&](int i, double scale) {
        double value = 0;
        const auto end = parts[i].data()+parts[i].size();
        const auto [ptr, ec] = kr::from_chars_double(parts[i].data(), end, value);
        if (ec != std::errc{} || ptr != end || !std::isfinite(value*scale) || value*scale <= 0) throw bad;
        return value*scale;
    };
    if (parts.size() >= 3) q.f_max_hz = number(2, 1e6);
    if (parts.size() == 7) {
        q.rise_s = number(3, 1e-9);
        q.hold_s = number(4, 1e-9);
        q.v_min = number(5, 1);
        q.v_max = number(6, 1);
        if (q.v_min >= q.v_max) throw bad;
    }
    return q;
}

MlccSweep sweep_mlcc_cavity(const KiCadPcb& pcb, const PdnCavityRequest& q,
                            const PdnRailImpedanceReport& rail, const MlccTable& table,
                            const MlccAcRequest& request) {
    require(q.net == rail.rail_net && q.load != q.vrm && !rail.skipped_unknown_capacitor_count &&
            request.max_hz <= q.f_max_hz && std::isfinite(q.f_max_hz), "Invalid AC rail or ports.");
    require(!rail.rail_voltage_v || *rail.rail_voltage_v == request.condition.bias_v,
            "The rail voltage and the test bias do not agree.");
    const auto ports = ac_ports(pcb, q, rail);
    PdnCavityAc ac;
    const auto plane = cavity(pcb, rail, ports, q.f_max_hz, ac);
    Vector frequencies;
    for (const auto& mode : ac.modes)
        for (int k = -10; k <= 10; ++k) frequencies.push_back(mode.second*(1 + k*0.002));
    const auto it = std::find_if(ports.begin()+2, ports.end(),
                                 [&](const Port& p) { return p.name == request.reference; });
    const auto index = static_cast<std::size_t>(it-ports.begin());
    auto sweep = request;
    if (!sweep.target_ohm) sweep.target_ohm = rail.target_impedance_ohm;
    return detail::sweep_mlcc(rail.capacitors, table, sweep, frequencies, [&](double hz, Complex mounted) {
        detail::MlccSolution result;
        PdnCavityPeak peak;
        const auto ac_point = sample(plane, ports, hz, &peak, index, mounted, &result);
        result.point.z = ac_point.z11;
        result.point.z21 = ac_point.z21;
        result.point.mode = peak.mode;
        result.point.rlc_z = sample(plane, ports, hz).z11;
        return result;
    });
}

PdnCavityReport audit_pdn_cavity(const KiCadPcb& pcb, const PdnCavityRequest& q,
                                 const PdnImpedanceOptions& options, const PdnImpedanceReport& impedance) {
    PdnCavityReport result;
    result.request = q;
    if (!std::isfinite(q.f_max_hz) || q.f_max_hz <= 0 || q.load == q.vrm)
        throw std::invalid_argument("Specify a positive maximum frequency and two different ports.");
    const auto target = std::find_if(options.rail_targets.rbegin(), options.rail_targets.rend(),
                                     [&](const auto& t) { return t.net_name == q.net; });
    const auto rail = std::find_if(impedance.rails.begin(), impedance.rails.end(),
                                   [&](const auto& r) { return r.rail_net == q.net; });
    if (target == options.rail_targets.rend() || !target->vrm_r_ohm || !target->vrm_l_h ||
        !std::isfinite(*target->vrm_r_ohm) || *target->vrm_r_ohm < 0 ||
        !std::isfinite(*target->vrm_l_h) || *target->vrm_l_h < 0 ||
        rail == impedance.rails.end()) {
        result.ac_reason = result.step_reason = "Specify both VRM resistance and inductance in pdn_rails.";
    } else if (rail->skipped_unknown_capacitor_count) {
        result.ac_reason = result.step_reason = "A fitted capacitor has no capacitance value.";
    } else {
        try {
            result.ac = ac_analysis(pcb, q, *rail);
        } catch (const std::runtime_error& e) {
            result.ac_reason = e.what();
        }
        try {
            result.step = transient(pcb, q, *rail);
        } catch (const std::runtime_error& e) {
            result.step_reason = e.what();
        }
    }
    return result;
}
}  // namespace kr

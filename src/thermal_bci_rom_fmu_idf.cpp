// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_bci_rom_fmu_idf.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <tuple>

namespace kr::thermal_exchange {
namespace {
void require(bool ok, const char *message) {
    if (!ok)
        throw std::invalid_argument(message);
}
bool positive(double x) {
    return std::isfinite(x) && x > 0;
}
bool nonnegative(double x) {
    return std::isfinite(x) && x >= 0;
}
std::ostringstream stream() {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(std::numeric_limits<double>::max_digits10);
    return s;
}
} // namespace

Rom::Rom(const Network &net, std::vector<size_t> groups) : group_(std::move(groups)) {
    const auto count = net.nodes.size();
    if (group_.empty()) {
        group_.resize(count);
        std::iota(group_.begin(), group_.end(), size_t{});
    }
    require(count && count == group_.size(), "invalid thermal partition");
    auto max = *std::max_element(group_.begin(), group_.end());
    require(max < count && max < 2048, "invalid or oversized dense ROM");
    size_t n = max + 1;
    c_.resize(n);
    p_.resize(n);
    area_.resize(n);
    g_.resize(n * n);
    for (size_t i = 0; i < count; ++i) {
        auto [c, a, p] = net.nodes[i];
        require(positive(c) && nonnegative(a) && nonnegative(p), "invalid thermal node");
        size_t j = group_[i];
        c_[j] += c;
        area_[j] += a;
        p_[j] += p;
    }
    require(std::all_of(c_.begin(), c_.end(), positive), "empty thermal group");
    for (auto [u, v, g] : net.links) {
        require(u < count && v < count && u != v && positive(g), "invalid thermal link");
        auto a = group_[u], b = group_[v];
        if (a == b)
            continue;
        g_[a * n + a] += g;
        g_[b * n + b] += g;
        g_[a * n + b] -= g;
        g_[b * n + a] -= g;
    }
}

Rom Rom::reduce(const Network &net) {
    // Nodes in one group must have the same load, storage, film area and
    // coupling to each other group. Internal links carry no heat at equal T.
    using Signature = std::tuple<size_t, double, double, double, std::map<size_t, double>>;
    const size_t count = net.nodes.size();
    std::vector<size_t> group(count);
    size_t order = 1;
    for (;;) {
        std::vector<Signature> keys;
        keys.reserve(count);
        for (auto [c, area, power] : net.nodes) {
            require(positive(c) && nonnegative(area) && nonnegative(power), "invalid thermal node");
            keys.emplace_back(group[keys.size()], c, area, power, std::map<size_t, double>{});
        }
        for (auto [u, v, g] : net.links) {
            require(u < count && v < count && positive(g), "invalid thermal link");
            if (group[u] != group[v]) {
                std::get<4>(keys[u])[group[v]] += g;
                std::get<4>(keys[v])[group[u]] += g;
            }
        }
        std::map<Signature, size_t> ids;
        for (size_t i = 0; i < count; ++i)
            group[i] = ids.try_emplace(std::move(keys[i]), ids.size()).first->second;
        require(!ids.empty() && ids.size() <= 2048, "empty or oversized reduced network");
        if (order == ids.size())
            return Rom(net, std::move(group));
        order = ids.size();
    }
}

Vector Rom::expand(const Vector &x) const {
    require(x.size() == c_.size(), "wrong ROM state");
    Vector result;
    for (auto i : group_)
        result.push_back(x[i]);
    return result;
}
Vector Rom::steady(double h, double ambient, double load) const {
    return solve({}, 0, h, ambient, load);
}
Vector Rom::step(const Vector &prev, double dt, double h, double ambient, double load) const {
    require(prev.size() == c_.size() && positive(dt), "invalid step");
    return solve(prev, 1 / dt, h, ambient, load);
}
Vector Rom::solve(const Vector &prev, double rate, double h, double ambient, double load) const {
    require(nonnegative(h) && (rate || h) && std::isfinite(ambient) && nonnegative(load), "invalid boundary");
    auto a = g_;
    size_t n = c_.size();
    Vector b(n);
    for (size_t i = 0; i < n; ++i) {
        double storage = c_[i] * rate, film = h * area_[i];
        a[i * n + i] += storage + film;
        b[i] = p_[i] * load + film * ambient + (rate ? storage * prev[i] : 0);
    }
    // Elimination without pivoting on the grounded positive-definite network.
    for (size_t i = 0; i < n; ++i) {
        require(positive(a[i * n + i]), "ungrounded thermal network");
        for (size_t row = i + 1; row < n; ++row) {
            double f = a[row * n + i] / a[i * n + i];
            for (size_t j = i + 1; j < n; ++j)
                a[row * n + j] -= f * a[i * n + j];
            b[row] -= f * b[i];
        }
    }
    for (size_t i = n; i-- > 0;) {
        for (size_t j = i + 1; j < n; ++j)
            b[i] -= a[i * n + j] * b[j];
        b[i] /= a[i * n + i];
        require(std::isfinite(b[i]), "nonfinite temperature");
    }
    return b;
}

namespace {
double area(Rect r) {
    return std::max(0., r.x1 - r.x0) * std::max(0., r.y1 - r.y0);
}
Rect clip(Rect a, Rect b) {
    return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}
// Sweep clipped rectangle edges so overlapping copper is counted once.
double coverage(Rect cell, const std::vector<Rect> &copper) {
    Vector cuts;
    std::vector<Rect> pieces;
    for (auto r : copper) {
        auto p = clip(r, cell);
        if (area(p) == 0)
            continue;
        cuts.push_back(p.x0);
        cuts.push_back(p.x1);
        pieces.push_back(p);
    }
    std::sort(cuts.begin(), cuts.end());
    double sum = 0;
    for (size_t i = 1; i < cuts.size(); ++i) {
        std::vector<std::pair<double, double>> spans;
        for (auto p : pieces)
            if (p.x0 < cuts[i] && p.x1 >= cuts[i])
                spans.emplace_back(p.y0, p.y1);
        std::sort(spans.begin(), spans.end());
        double top = cell.y0;
        for (auto [lo, hi] : spans) {
            sum += (cuts[i] - cuts[i - 1]) * std::max(0., hi - std::max(lo, top));
            top = std::max(top, hi);
        }
    }
    return std::min(1., sum / area(cell));
}

void serialize(Spatial &out, const Grid &grid) {
    auto json = stream(), xml = stream(), vtk = stream();
    const auto &[nx, ny, dx, dy, layers, base, cu] = grid;
    const std::array names{"copper_fraction", "k_xy",    "k_z",         "cte_ppm_k",
                           "modulus_gpa",     "joule_w", "component_w", "density_w_m3"};
    constexpr std::array fields{&Cell::fraction,    &Cell::k_xy,    &Cell::k_z,         &Cell::cte_ppm_k,
                                &Cell::modulus_gpa, &Cell::joule_w, &Cell::component_w, &Cell::density_w_m3};
    json << "{\"nx\":" << nx << ",\"ny\":" << ny << ",\"dx_m\":" << dx << ",\"dy_m\":" << dy
         << ",\"layers\":[";
    // Use neutralXML orthotropic materials and powered solid blocks.
    // A processing instruction preserves the extra mechanical/loss fields.
    auto xyz = [&](const char *tag, double x, double y, double z) {
        xml << '<' << tag << "><x>" << x << "</x><y>" << y << "</y><z>" << z << "</z></" << tag << '>';
    };
    double thickness = 0;
    for (const auto &l : layers)
        thickness += l.thickness_m;
    require(positive(thickness), "nonfinite stack height");
    xml << R"(<?xml version="1.0" encoding="UTF-8"?><neutralXML><name>Board grid</name><producer>Thermal</producer><solutionDomain>)";
    xyz("location", 0, 0, 0);
    xyz("size", nx * dx, ny * dy, thickness);
    xml << "</solutionDomain><materials>";
    std::map<double, size_t> materials;
    for (const auto &cell : out.cells) {
        auto [it, inserted] = materials.emplace(cell.fraction, materials.size());
        if (inserted) {
            xml << "<material><name>Mix" << it->second << "</name><thermalConductivity>";
            xyz("orthotropic", cell.k_xy, cell.k_xy, cell.k_z);
            xml << "</thermalConductivity></material>";
        }
    }
    xml << "</materials><geometry>";
    vtk << "# vtk DataFile Version 3.0\nThermal grid\nASCII\nDATASET RECTILINEAR_GRID\nDIMENSIONS " << nx + 1
        << ' ' << ny + 1 << ' ' << layers.size() + 1;
    vtk << "\nX_COORDINATES " << nx + 1 << " double\n";
    for (int i = 0; i <= nx; ++i)
        vtk << i * dx << ' ';
    vtk << "\nY_COORDINATES " << ny + 1 << " double\n";
    for (int i = 0; i <= ny; ++i)
        vtk << i * dy << ' ';
    vtk << "\nZ_COORDINATES " << layers.size() + 1 << " double\n0 ";
    double z = 0;
    size_t index = 0;
    for (const auto &l : layers) {
        const double bottom = z;
        z += l.thickness_m;
        vtk << z << ' ';
        if (index)
            json << ',';
        json << "{\"thickness_m\":" << l.thickness_m << ",\"cells\":[";
        for (int k = 0; k < nx * ny; ++k) {
            if (k)
                json << ',';
            json << '{';
            const auto &cell = out.cells[index];
            xml << "<solid3dBlock><name>Cell" << index << "</name><active>true</active>";
            xyz("location", (k % nx) * dx, (k / nx) * dy, bottom);
            xyz("size", dx, dy, l.thickness_m);
            xml << "<material>Mix" << materials.at(cell.fraction) << "</material><powerDissipation>"
                << cell.joule_w + cell.component_w << "</powerDissipation><?kr-cell";
            for (size_t i = 0; i < names.size(); ++i) {
                double value = out.cells[index].*fields[i];
                require(std::isfinite(value), "invalid material or loss density");
                if (i)
                    json << ',';
                json << '"' << names[i] << "\":" << value;
                xml << ' ' << names[i] << "=\"" << value << '"';
            }
            ++index;
            json << '}';
            xml << "?></solid3dBlock>";
        }
        json << "]}";
    }
    vtk << "\nCELL_DATA " << index << '\n';
    for (size_t i = 0; i < names.size(); ++i) {
        vtk << "SCALARS " << names[i] << " double 1\nLOOKUP_TABLE default\n";
        for (const auto &cell : out.cells)
            vtk << cell.*fields[i] << '\n';
    }
    out.json = json.str() + "]}";
    xml << "</geometry></neutralXML>";
    out.ecxml = std::move(xml).str();
    out.vtk = vtk.str();
}
} // namespace

Spatial rasterize(const Grid &grid) {
    const auto &[nx, ny, dx, dy, layers, b, c] = grid;
    require(nx > 0 && ny > 0 && !layers.empty() &&
                1LL * nx * ny <= 1000000LL / static_cast<long long>(layers.size()) && positive(dx * nx) &&
                positive(dy * ny) && positive(dx * dy),
            "invalid grid");
    for (auto m : {b, c})
        require(positive(m.k_w_mk) && positive(m.modulus_gpa) && std::isfinite(m.cte_ppm_k),
                "invalid material");
    auto check = [&](Rect r) {
        require(r.x0 >= 0 && r.y0 >= 0 && r.x1 <= dx * nx && r.y1 <= dy * ny && positive(area(r)),
                "invalid or clipped region");
    };
    Spatial out;
    const double kz_cu = c.k_z_w_mk == 0 ? c.k_w_mk : c.k_z_w_mk;
    const double kz_base = b.k_z_w_mk == 0 ? b.k_w_mk : b.k_z_w_mk;
    require(positive(kz_cu) && positive(kz_base), "invalid through-plane conductivity");
    for (const auto &layer : layers) {
        const double volume = dx * dy * layer.thickness_m;
        require(positive(volume), "invalid cell volume");
        const auto count = static_cast<size_t>(nx * ny);
        const bool native = !layer.samples.empty();
        require(!native || (layer.samples.size() == count && layer.copper.empty() && layer.losses.empty()),
                "inconsistent native cell data");
        for (auto r : layer.copper)
            check(r);
        double expected_joule = 0, expected_parts = 0;
        for (auto loss : layer.losses) {
            check(loss.region);
            require(nonnegative(loss.joule_w) && nonnegative(loss.component_w), "invalid loss");
            expected_joule += loss.joule_w;
            expected_parts += loss.component_w;
        }
        const size_t first = out.cells.size();
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) {
                Rect r{x * dx, y * dy, (x + 1) * dx, (y + 1) * dy};
                auto [f, joule, component] = native ? layer.samples[y * nx + x]
                                                    : Sample{coverage(r, layer.copper), 0, 0};
                require(nonnegative(f) && f <= 1 && nonnegative(joule) && nonnegative(component),
                        "invalid cell sample");
                double modulus = f * c.modulus_gpa + (1 - f) * b.modulus_gpa;
                double cte =
                    (f * c.cte_ppm_k * c.modulus_gpa + (1 - f) * b.cte_ppm_k * b.modulus_gpa) / modulus;
                for (auto loss : layer.losses) {
                    double share = area(clip(r, loss.region)) / area(loss.region);
                    joule += share * loss.joule_w;
                    component += share * loss.component_w;
                }
                out.cells.push_back({f, f * c.k_w_mk + (1 - f) * b.k_w_mk,
                                     1 / (f / kz_cu + (1 - f) / kz_base), cte, modulus, joule, component, 0});
            }
        // Keep the two budgets independent. Put the rounding residual in
        // the last powered cell, never in an empty or unrelated cell.
        auto conserve = [&](double Cell::*field, double expected) {
            size_t last = first + count;
            while (last > first && out.cells[last - 1].*field == 0)
                --last;
            double sum = 0;
            for (size_t i = first; i < last; ++i) {
                auto &watts = out.cells[i].*field;
                if (i + 1 == last) {
                    const double remainder = expected - sum;
                    const double tolerance = 8 * count * std::numeric_limits<double>::epsilon() * expected;
                    require(std::abs(remainder - watts) <= tolerance, "loss map power imbalance");
                    watts = std::max(0., remainder);
                }
                sum += watts;
            }
            require(nonnegative(sum) && sum == expected, "loss map power imbalance");
        };
        if (!native) {
            conserve(&Cell::joule_w, expected_joule);
            conserve(&Cell::component_w, expected_parts);
        }
        for (size_t i = first; i < out.cells.size(); ++i) {
            auto &cell = out.cells[i];
            cell.density_w_m3 = (cell.joule_w + cell.component_w) / volume;
        }
    }
    serialize(out, grid);
    return out;
}

namespace {
// Classic ZIP, stored entries with a fixed DOS epoch. Paths and sizes are
// bounded by the source package generator.
std::string archive(const std::map<std::string, std::string> &files) {
    auto little = [](std::uint32_t n, int bytes = 4) {
        std::string data;
        for (int i = 0; i < bytes; ++i)
            data += static_cast<char>((n >> (8 * i)) & 255);
        return data;
    };
    std::string local, central;
    for (const auto &[path, bytes] : files) {
        std::uint32_t crc = 0xffffffffu;
        for (unsigned char c : bytes) {
            crc ^= c;
            for (int i = 0; i < 8; i++)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
        }
        auto fields = little(20, 2) + little(0) + little(0x00210000) + little(~crc) +
                      little(static_cast<unsigned>(bytes.size())) +
                      little(static_cast<unsigned>(bytes.size())) +
                      little(static_cast<unsigned>(path.size()), 2) + little(0, 2);
        central += little(0x02014b50) + little(20, 2) + fields + std::string(10, 0) +
                   little(static_cast<unsigned>(local.size())) + path;
        local += little(0x04034b50) + fields + path + bytes;
    }
    auto count = little(static_cast<unsigned>(files.size()), 2);
    return local + central + little(0x06054b50) + little(0) + count + count +
           little(static_cast<unsigned>(central.size())) + little(static_cast<unsigned>(local.size())) +
           little(0, 2);
}

// Backward Euler is affine at a fixed step. Work in rises above ambient,
// forming the transition columns once so the FMU needs no matrix library.
std::string solver(const Rom &rom, double dt, double h, double ambient, size_t port) {
    size_t n = rom.capacity().size();
    require(port < n && n <= 64 && std::isfinite(ambient), "invalid FMU port, order or ambient");
    auto s = stream();
    s << "#include <stdlib.h>\n#include <stdint.h>\n#include <math.h>\n#include <string.h>\n"
         "#include <stdbool.h>\n#define N "
      << n << "\n#define PORT " << port
      << "\n"
         "static const double ambient="
      << ambient << ", dt=" << dt
      << ";\n"
         "static const double drive[N]={";
    for (auto v : rom.step(Vector(n), dt, h, 0))
        s << v << ',';
    s << "};\nstatic const double transition[N][N]={\n";
    for (size_t j = 0; j < n; ++j) {
        Vector basis(n);
        basis[j] = 1;
        s << "{";
        for (auto v : rom.step(basis, dt, h, 0, 0))
            s << v << ',';
        s << "},\n";
    }
    s << R"C(};
typedef struct { double rise[N], time, current; int32_t channels; bool enabled; } State;
static int reset(State *m) {
    if (!m) return 3;
    *m=(State){.channels=1,.enabled=true};
    return 0;
}
static int advance(State *m,double t,double step) {
    if (!m || !isfinite(t+step) || step<=0 || fabs(step-dt)>dt*1e-10 ||
        fabs(m->time-t)>1e-9*(1+fabs(t))) return 3;
    double next[N], load=m->enabled ? m->current*m->current*m->channels : 0;
    for(int i=0;i<N;i++) {
        next[i]=drive[i]*load;
        for(int j=0;j<N;j++) next[i]+=transition[j][i]*m->rise[j];
        if(!isfinite(next[i])) return 3;
    }
    memcpy(m->rise,next,sizeof next);
    m->time=t+step;
    return 0;
}
)C";
    return s.str();
}

// Some importers resolve the complete function table before they inspect
// capability flags. Export typed error returns for unsupported operations.
void unsupported(std::ostream &s, bool three) {
    const auto prefix = three ? "fmi3" : "fmi2";
    auto stub = [&](const std::string &name, std::initializer_list<std::string> types = {}) {
        s << "int " << prefix << name << "(void *instance";
        size_t i = 0;
        for (const auto &type : types)
            s << ',' << type << " arg" << i++;
        s << "){(void)instance;";
        for (i = 0; i < types.size(); ++i)
            s << "(void)arg" << i << ';';
        s << "return 3;}\n";
    };
    const std::string state = three ? "FMUState" : "FMUstate";
    const std::string bytes = three ? "uint8_t*" : "char*";
    stub("Get" + state, {"void**"});
    stub("Set" + state, {"void*"});
    stub("Free" + state, {"void**"});
    stub("Serialized" + state + "Size", {"void*", "size_t*"});
    stub("Serialize" + state, {"void*", bytes, "size_t"});
    stub((three ? "Deserialize" : "DeSerialize") + state, {"const " + bytes, "size_t", "void**"});
    const std::string vr = "const uint32_t*";
    if (!three) {
        stub("GetString", {vr, "size_t", "const char**"});
        stub("SetString", {vr, "size_t", "const char*const*"});
        stub("GetDirectionalDerivative", {vr, "size_t", vr, "size_t", "const double*", "double*"});
        stub("GetRealOutputDerivatives", {vr, "size_t", "const int*", "double*"});
        stub("SetRealInputDerivatives", {vr, "size_t", "const int*", "const double*"});
        stub("CancelStep");
        for (auto name : {"GetStatus", "GetIntegerStatus", "GetBooleanStatus"})
            stub(name, {"int", "int*"});
        stub("GetRealStatus", {"int", "double*"});
        stub("GetStringStatus", {"int", "const char**"});
        return;
    }
    s << R"C(
typedef const char *String;
typedef void (*ClockUpdate)(void*);
typedef void (*Preemption)(void);
void *fmi3InstantiateModelExchange(String n,String id,String path,bool v,bool l,void *env,Log log){
    (void)n;(void)id;(void)path;(void)v;(void)l;(void)env;(void)log;return NULL;
}
void *fmi3InstantiateScheduledExecution(String n,String id,String path,bool v,bool l,void *env,
    Log log,ClockUpdate update,Preemption lock,Preemption unlock){
    (void)update;(void)lock;(void)unlock;
    return fmi3InstantiateModelExchange(n,id,path,v,l,env,log);
}
)C";
    for (auto [name, type] : std::array<std::pair<std::string, std::string>, 9>{{
             {"Float32", "float"}, {"Int8", "int8_t"}, {"UInt8", "uint8_t"}, {"Int16", "int16_t"},
             {"UInt16", "uint16_t"}, {"UInt32", "uint32_t"}, {"Int64", "int64_t"},
             {"UInt64", "uint64_t"}, {"String", "String"}}}) {
        stub("Get" + name, {vr, "size_t", type + "*", "size_t"});
        stub("Set" + name, {vr, "size_t", "const " + type + "*", "size_t"});
    }
    stub("GetClock", {vr, "size_t", "bool*"});
    stub("SetClock", {vr, "size_t", "const bool*"});
    stub("GetBinary", {vr, "size_t", "size_t*", "const uint8_t**", "size_t"});
    stub("SetBinary", {vr, "size_t", "const size_t*", "const uint8_t*const*", "size_t"});
    stub("GetNumberOfVariableDependencies", {"uint32_t", "size_t*"});
    stub("GetVariableDependencies", {"uint32_t", "size_t*", "uint32_t*", "size_t*", "int*", "size_t"});
    for (auto name : {"GetDirectionalDerivative", "GetAdjointDerivative"})
        stub(name, {vr, "size_t", vr, "size_t", "const double*", "size_t", "double*", "size_t"});
    for (auto name : {"EnterConfigurationMode", "ExitConfigurationMode", "EnterEventMode",
                      "EvaluateDiscreteStates", "EnterContinuousTimeMode", "EnterStepMode"})
        stub(name);
    for (auto name : {"SetIntervalDecimal", "SetShiftDecimal"})
        stub(name, {vr, "size_t", "const double*"});
    for (auto name : {"SetIntervalFraction", "SetShiftFraction"})
        stub(name, {vr, "size_t", "const uint64_t*", "const uint64_t*"});
    stub("GetIntervalDecimal", {vr, "size_t", "double*", "int*"});
    stub("GetIntervalFraction", {vr, "size_t", "uint64_t*", "uint64_t*", "int*"});
    stub("GetShiftDecimal", {vr, "size_t", "double*"});
    stub("GetShiftFraction", {vr, "size_t", "uint64_t*", "uint64_t*"});
    stub("UpdateDiscreteStates", {"bool*", "bool*", "bool*", "bool*", "bool*", "double*"});
    stub("CompletedIntegratorStep", {"bool", "bool*", "bool*"});
    stub("SetTime", {"double"});
    stub("SetContinuousStates", {"const double*", "size_t"});
    for (auto name : {"GetContinuousStateDerivatives", "GetEventIndicators", "GetContinuousStates",
                      "GetNominalsOfContinuousStates"})
        stub(name, {"double*", "size_t"});
    for (auto name : {"GetNumberOfContinuousStates", "GetNumberOfEventIndicators"})
        stub(name, {"size_t*"});
    stub("GetOutputDerivatives", {vr, "size_t", "const int32_t*", "double*", "size_t"});
    stub("ActivateModelPartition", {"uint32_t", "double"});
}

std::string interface(bool three, const std::string &token) {
    auto s = stream();
    s << "static const char token[]=\"" << token << "\";\n";
    if (three)
        s << R"C(
typedef void (*Log)(void*,int,const char*,const char*);
typedef void (*Update)(void*,double,bool,bool,bool,bool,bool*,double*);
const char *fmi3GetVersion(void){return "3.0";}
void *fmi3InstantiateCoSimulation(const char *name,const char *id,const char *path,
    bool visible,bool logging,bool events,bool early,const uint32_t *vars,size_t count,
    void *env,Log log,Update update){
    (void)name;(void)path;(void)visible;(void)logging;(void)early;(void)vars;
    (void)env;(void)log;(void)update;
    if(!id || strcmp(id,token) || events || count) return NULL;
    State *m=malloc(sizeof *m); reset(m); return m;
}
int fmi3EnterInitializationMode(State *m,bool tol,double rel,double start,bool stop,double end){
    (void)tol;(void)rel;(void)stop;(void)end; if(!m || !isfinite(start)) return 3; m->time=start; return 0;
}
int fmi3DoStep(State *m,double t,double step,bool prior,bool *event,bool *terminate,bool *early,double *last){
    (void)prior; if(!m || !event || !terminate || !early || !last) return 3;
    *event=*terminate=*early=false;
    int status=advance(m,t,step); *last=m->time; return status;
}
)C";
    else
        s << R"C(
const char *fmi2GetVersion(void){return "2.0";}
const char *fmi2GetTypesPlatform(void){return "default";}
void *fmi2Instantiate(const char *name,int type,const char *id,const char *path,
    const void *callbacks,int visible,int logging){
    (void)name;(void)path;(void)callbacks;(void)visible;(void)logging;
    if(type!=1 || !id || strcmp(id,token)) return NULL;
    State *m=malloc(sizeof *m); reset(m); return m;
}
int fmi2SetupExperiment(State *m,int tol,double rel,double start,int stop,double end){
    (void)tol;(void)rel;(void)stop;(void)end; if(!m || !isfinite(start)) return 3; m->time=start; return 0;
}
int fmi2EnterInitializationMode(State *m){return m?0:3;}
int fmi2DoStep(State *m,double t,double step,int prior){
    (void)prior; return advance(m,t,step);
}
)C";
    std::string prefix = three ? "fmi3" : "fmi2";
    s << "void " << prefix << "FreeInstance(State *m){free(m);}\nint " << prefix
      << "Reset(State *m){return reset(m);}\n"
      << "int " << prefix << "SetDebugLogging(State *m," << (three ? "bool" : "int")
      << " on,size_t n,const char *const *categories){"
         "(void)on;(void)n;(void)categories;return m?0:3;}\n";
    for (auto name : {"ExitInitializationMode", "Terminate"})
        s << "int " << prefix << name << "(State *m){return m?0:3;}\n";
    const std::array types{"double", three ? "bool" : "int", "int32_t"};
    const std::array names{three ? "Float64" : "Real", "Boolean", three ? "Int32" : "Integer"};
    const std::array members{"current", "enabled", "channels"};
    for (size_t i = 0; i < 3; ++i) {
        for (bool set : {true, false}) {
            s << "int " << prefix << (set ? "Set" : "Get") << names[i]
              << "(State *m,const uint32_t *vr,size_t n," << (set ? "const " : "") << types[i] << " *v"
              << (three ? ",size_t count" : "") << "){\n";
            if (three)
                s << "if(n!=count) return 3;\n";
            s << "if(!m || (n && (!vr || !v))) return 3;\n";
            s << "for(size_t j=0;j<n;j++){\n";
            if (!set && i == 0) {
                if (three)
                    s << "if(vr[j]==0){v[j]=m->time;continue;}\n";
                s << "if(vr[j]==4){v[j]=ambient+m->rise[PORT];continue;}\n";
            }
            s << "if(vr[j]!=" << i + 1 << ") return 3;\n";
            if (set) {
                if (i == 2)
                    s << "if(v[j]<0) return 3;\n";
                if (i == 0)
                    s << "if(!isfinite(v[j])) return 3;\n";
                s << "m->" << members[i] << "=v[j];\n";
            } else
                s << "v[j]=m->" << members[i] << ";\n";
            s << "}\nreturn 0;}\n";
        }
    }
    unsupported(s, three);
    return s.str();
}
} // namespace

Package package(const Rom &rom, Fmi format, double dt, double h, double ambient, size_t port) {
    Package out;
    bool three = format == Fmi::three;
    out.source = solver(rom, dt, h, ambient, port);
    auto hash = input_sha256(out.source);
    auto token = "{" + hash.substr(0, 8) + "-" + hash.substr(8, 4) + "-" + hash.substr(12, 4) + "-" +
                 hash.substr(16, 4) + "-" + hash.substr(20, 12) + "}";
    out.source += interface(three, token);
    auto s = stream();
    s << "<fmiModelDescription fmiVersion=\"" << (three ? "3.0" : "2.0") << "\" modelName=\"Thermal\" "
      << (three ? "instantiationToken" : "guid") << "=\"" << token
      << "\">"
         "<CoSimulation modelIdentifier=\"thermal\" canHandleVariableCommunicationStepSize=\"false\"";
    if (three)
        s << " fixedInternalStepSize=\"" << dt << "\"/>";
    else
        s << "><SourceFiles><File name=\"thermal.c\"/></SourceFiles></CoSimulation>";
    s << "<DefaultExperiment stepSize=\"" << dt << "\"/><ModelVariables>";
    if (three)
        s << R"(<Float64 name="time" valueReference="0" causality="independent" variability="continuous"/>)";
    auto variable = [&](int vr, const char *name, const char *type, const std::string &start) {
        if (three)
            s << '<' << type;
        else
            s << "<ScalarVariable";
        s << " name=\"" << name << "\" valueReference=\"" << vr << "\" causality=\""
          << (vr == 4 ? "output" : "input") << "\" variability=\""
          << (vr == 1 || vr == 4 ? "continuous" : "discrete") << '"';
        if (vr == 4)
            s << " initial=\"exact\"";
        if (!three)
            s << "><" << type;
        s << " start=\"" << start << "\"/>";
        if (!three)
            s << "</ScalarVariable>";
    };
    variable(1, "current_A", three ? "Float64" : "Real", "0");
    variable(2, "enabled", "Boolean", "true");
    variable(3, "channels", three ? "Int32" : "Integer", "1");
    auto start = stream();
    start << ambient;
    variable(4, "temperature_C", three ? "Float64" : "Real", start.str());
    s << "</ModelVariables><ModelStructure>";
    if (three)
        s << R"(<Output valueReference="4" dependencies=""/>)";
    else
        s << R"(<Outputs><Unknown index="4" dependencies=""/></Outputs>)";
    out.model_description = s.str() + "</ModelStructure></fmiModelDescription>";
    std::map<std::string, std::string> files{{"modelDescription.xml", out.model_description},
                                             {"sources/thermal.c", out.source}};
    if (three)
        files["sources/buildDescription.xml"] =
            R"(<fmiBuildDescription fmiVersion="3.0"><BuildConfiguration modelIdentifier="thermal"><SourceFileSet language="C"><SourceFile name="thermal.c"/></SourceFileSet></BuildConfiguration></fmiBuildDescription>)";
    out.archive = archive(files);
    return out;
}

namespace {
using Rows = std::vector<std::string>;
template <class... T> void fields(const std::string &line, T &&...values) {
    require(line.find('\\') == line.npos && line.find('\0') == line.npos, "invalid IDF escape or NUL");
    std::istringstream input(line);
    input.imbue(std::locale::classic());
    require(bool((input >> ... >> values)) && (input >> std::ws).eof(), "malformed IDF row");
}

void validate(const Loop &loop) {
    require(loop.size() >= 2 && loop.front().angle == 0, "invalid IDF contour");
    bool circle = loop.size() == 2 && std::abs(loop.back().angle) == 360;
    bool closed = loop.front().x == loop.back().x && loop.front().y == loop.back().y;
    require(circle ? !closed : (closed && loop.size() >= 3), "open IDF contour");
    for (const auto &v : loop)
        require(std::isfinite(v.x) && std::isfinite(v.y) && (circle || std::abs(v.angle) < 360),
                "invalid IDF arc");
}
std::vector<Loop> loops(const Rows &rows) {
    std::vector<Loop> result;
    for (size_t i = 1; i < rows.size(); ++i) {
        int number;
        Vertex v{};
        fields(rows[i], number, v.x, v.y, v.angle);
        require(number >= 0 && static_cast<size_t>(number) <= result.size(), "missing IDF loop");
        if (static_cast<size_t>(number) == result.size())
            result.emplace_back();
        require(static_cast<size_t>(number) == result.size() - 1, "interleaved IDF loops");
        result.back().push_back(v);
    }
    require(!result.empty(), "missing IDF geometry");
    for (const auto &loop : result)
        validate(loop);
    return result;
}

void parse_file(Exchange &out, std::string_view data, bool library) {
    std::istringstream input{std::string(data)};
    input.imbue(std::locale::classic());
    auto &b = out.board;
    bool header = false;
    std::string line;
    auto next = [&]() {
        while (std::getline(input, line)) {
            auto first = line.find_first_not_of(" \r\t");
            if (first == line.npos || line[first] == '#')
                continue;
            line.erase(0, first);
            line.erase(line.find_last_not_of(" \r\t") + 1);
            return true;
        }
        return false;
    };
    while (next()) {
        require(line.front() == '.', "unframed IDF content");
        auto section = line.substr(1, line.find_first_of(" \t") - 1);
        auto title = line;
        Rows rows;
        while (next() && line != ".END_" + section) {
            require(line.size() < 2 || line[0] != '.' || line[1] < 'A' || line[1] > 'Z',
                    "nested IDF section");
            rows.push_back(line);
        }
        require(line == ".END_" + section, "unterminated IDF section");
        const auto bare = "." + section;
        if (section == "HEADER") {
            require(!header && rows.size() == (library ? 1u : 2u), "invalid IDF header");
            std::string file, version, producer, date, revision, units;
            fields(rows[0], file, version, std::quoted(producer), date, revision);
            require(version == "3.0" && file == (library ? "LIBRARY_FILE" : "BOARD_FILE"),
                    "expected IDF 3.0");
            if (producer != "Thermal" || date != "2000/01/01.00:00:00" || revision != "1")
                out.losses.push_back(file + " header metadata replaced: " + rows[0]);
            if (!library) {
                fields(rows[1], std::quoted(b.name), units);
                require(units == "MM", "expected metric board");
            }
            header = true;
        } else if (library && (section == "ELECTRICAL" || section == "MECHANICAL")) {
            require(!rows.empty(), "missing component");
            Component c;
            c.mechanical = section == "MECHANICAL";
            std::string units;
            fields(rows.front(), std::quoted(c.geometry), std::quoted(c.part), units, c.height);
            require(units == "MM" && nonnegative(c.height), "invalid component units or height");
            std::erase_if(rows, [&](const std::string &r) {
                if (!r.starts_with("PROP ") && !r.starts_with("PROP\t"))
                    return false;
                out.losses.push_back(title + " " + r);
                return true;
            });
            auto outlines = loops(rows);
            require(outlines.size() == 1, "unsupported component inner loop");
            c.outline = std::move(outlines.front());
            b.components.push_back(std::move(c));
        } else if (!library && section == "BOARD_OUTLINE") {
            require(!rows.empty() && b.contours.empty(), "missing or duplicate board");
            fields(rows.front(), b.thickness);
            require(positive(b.thickness), "invalid board thickness");
            b.contours = loops(rows);
        } else if (!library && section == "DRILLED_HOLES") {
            for (const auto &row : rows) {
                auto &hole = b.holes.emplace_back();
                fields(row, hole.diameter, hole.x, hole.y, hole.plating, std::quoted(hole.owner),
                       hole.purpose, hole.authority);
                require(positive(hole.diameter) && (hole.plating == "PTH" || hole.plating == "NPTH"),
                        "invalid hole");
            }
        } else if (!library && section == "PLACE_KEEPOUT") {
            require(!rows.empty(), "missing keepout");
            auto &k = b.keepouts.emplace_back();
            fields(rows.front(), k.side, k.height);
            auto outlines = loops(rows);
            require(outlines.size() == 1 && nonnegative(k.height) &&
                        (k.side == "TOP" || k.side == "BOTTOM" || k.side == "BOTH"),
                    "unsupported keepout");
            k.outline = std::move(outlines.front());
        } else if (!library && section == "PLACEMENT") {
            require(rows.size() % 2 == 0, "incomplete placement");
            for (size_t i = 0; i < rows.size(); i += 2) {
                auto &p = b.placements.emplace_back();
                fields(rows[i], std::quoted(p.geometry), std::quoted(p.part), std::quoted(p.ref));
                fields(rows[i + 1], p.x, p.y, p.z, p.rotation, p.side, p.status);
                require(p.side == "TOP" || p.side == "BOTTOM", "invalid placement side");
            }
        } else {
            std::string report = title + " unsupported section";
            for (const auto &row : rows)
                report += "\n" + row;
            out.losses.push_back(std::move(report));
            continue;
        }
        if (section == "BOARD_OUTLINE" || section == "PLACE_KEEPOUT") {
            if (title != bare + " ECAD")
                out.losses.push_back(title + " ownership normalized to ECAD");
        } else if (title != bare) {
            out.losses.push_back(title + " unsupported section attributes");
        }
    }
    require(header && (library || !b.contours.empty()), "missing IDF header or board");
}
std::string id(const std::string &value) {
    require(!value.empty() && value.find_first_of("\"\r\n\\") == value.npos, "invalid IDF name");
    return "\"" + value + "\"";
}
const std::string &token(const std::string &value) {
    require(!value.empty() && value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == value.npos,
            "invalid IDF keyword");
    return value;
}
void contour(std::ostream &s, const Loop &loop, size_t index = 0) {
    validate(loop);
    for (const auto &v : loop)
        s << index << ' ' << v.x << ' ' << v.y << ' ' << v.angle << '\n';
}
} // namespace

Exchange read_idf(std::string_view emn, std::string_view emp) {
    Exchange out;
    parse_file(out, emn, false);
    parse_file(out, emp, true);
    return out;
}

Files write_idf(const Exchange &exchange) {
    const auto &b = exchange.board;
    auto emn = stream(), emp = stream();
    const std::string stamp = " 3.0 \"Thermal\" 2000/01/01.00:00:00 1\n";
    emn << ".HEADER\nBOARD_FILE" << stamp << id(b.name) << " MM\n.END_HEADER\n.BOARD_OUTLINE ECAD\n"
        << b.thickness << '\n';
    for (size_t i = 0; i < b.contours.size(); ++i)
        contour(emn, b.contours[i], i);
    emn << ".END_BOARD_OUTLINE\n.DRILLED_HOLES\n";
    for (const auto &h : b.holes)
        emn << h.diameter << ' ' << h.x << ' ' << h.y << ' ' << token(h.plating) << ' '
            << (h.owner == "BOARD" || h.owner == "PANEL" ? h.owner : id(h.owner)) << ' ' << token(h.purpose) << ' '
            << token(h.authority) << '\n';
    emn << ".END_DRILLED_HOLES\n";
    for (const auto &k : b.keepouts) {
        emn << ".PLACE_KEEPOUT ECAD\n" << token(k.side) << ' ' << k.height << '\n';
        contour(emn, k.outline);
        emn << ".END_PLACE_KEEPOUT\n";
    }
    emn << ".PLACEMENT\n";
    for (const auto &p : b.placements)
        emn << id(p.geometry) << ' ' << id(p.part) << ' ' << id(p.ref) << '\n'
            << p.x << ' ' << p.y << ' ' << p.z << ' ' << p.rotation << ' ' << token(p.side) << ' ' << token(p.status)
            << '\n';
    emn << ".END_PLACEMENT\n";
    emp << ".HEADER\nLIBRARY_FILE" << stamp << ".END_HEADER\n";
    for (const auto &c : b.components) {
        std::string type = c.mechanical ? "MECHANICAL" : "ELECTRICAL";
        emp << "." << type << "\n" << id(c.geometry) << ' ' << id(c.part) << " MM " << c.height << '\n';
        contour(emp, c.outline);
        emp << ".END_" << type << "\n";
    }
    Files files{emn.str(), emp.str(), exchange.losses};
    require(read_idf(files.emn, files.emp).losses.empty(), "unsupported IDF data");
    return files;
}
} // namespace kr::thermal_exchange

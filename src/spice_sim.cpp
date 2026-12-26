// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_sim.hpp"

#include "kr/board_input.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/schematic_writer.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace kr {
namespace {
namespace fs = std::filesystem;
using Complex = std::complex<double>;
using Vector = std::vector<Complex>;
using Matrix = std::vector<Vector>;
using Words = std::vector<std::string>;
constexpr double thermal = 4 * 1.380649e-23 * 300.15;
constexpr double pi = std::numbers::pi;
constexpr std::size_t max_points = 100000;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return s;
}

double number(const std::string& word) {
    static const std::map<std::string, double> scale{
        {"", 1}, {"t", 1e12}, {"g", 1e9}, {"meg", 1e6}, {"k", 1e3}, {"m", 1e-3},
        {"u", 1e-6}, {"n", 1e-9}, {"p", 1e-12}, {"f", 1e-15}};
    double x{};
    const char* end = word.data() + word.size();
    auto [ptr, ec] = std::from_chars(word.data() + word.starts_with('+'), end, x);
    const auto it = scale.find(std::string(ptr, end));
    require(ec == std::errc{} && it != scale.end() && std::isfinite(x * it->second),
            "Invalid SPICE value: " + word);
    return x * it->second;
}

std::vector<Words> cards(std::string_view text) {
    std::istringstream in{std::string(text)};
    std::vector<Words> result;
    for (std::string line; std::getline(in, line);) {
        for (char& c : line)
            if (c == '(' || c == ')' || c == ',') c = ' ';
        std::istringstream row(lower(line));
        row.imbue(std::locale::classic());
        std::string s;
        if (!(row >> s) || s.starts_with('*')) continue;
        if (s == "+") require(!result.empty(), "Unexpected continuation: " + line);
        else result.push_back({s});
        while (row >> s) result.back().push_back(s);
    }
    return result;
}

struct Element {
    std::string name;
    char kind{};
    std::size_t a{}, b{}, p{}, q{}, branch{};
    double value{}, ac{}, white{};
    std::vector<double> pulse;
};

struct Limit {
    std::string metric, node;
    double low, high;
};

struct Circuit {
    std::map<std::string, std::size_t> nodes{{"0", 0}, {"gnd", 0}};
    std::map<std::string, std::size_t> devices;
    std::set<std::size_t> voltage_rows;
    std::vector<Element> parts;
    std::vector<Limit> limits;
    Words probes;
    std::string mode, sweep, source;
    double start{}, stop{}, step{};
    std::size_t size = 1;
    std::size_t node(const std::string& name) {
        const auto [it, fresh] = nodes.emplace(name, size);
        if (fresh) ++size;
        return it->second;
    }
};

void add_element(Circuit& c, const Words& w) {
    Element e;
    e.name = w.front();
    e.kind = e.name.front();
    const bool source = e.kind == 'v' || e.kind == 'i';
    const bool controlled = e.kind == 'e' || e.kind == 'g';
    require(source || controlled || e.kind == 'r' || e.kind == 'c' || e.kind == 'l' || e.kind == 'k',
            "Missing SPICE model for " + e.name);
    const std::string bad = "Invalid SPICE element: " + e.name;
    require(w.size() >= 4 && c.devices.emplace(e.name, c.parts.size()).second, bad);
    if (e.kind != 'k') {
        e.a = c.node(w[1]);
        e.b = c.node(w[2]);
    }
    if (e.kind == 'v' || e.kind == 'e' || e.kind == 'l') {
        e.branch = c.size++;
        c.voltage_rows.insert(e.branch);
    }
    if (source) {
        std::set<std::string> seen;
        for (std::size_t i = 3; i < w.size();) {
            auto key = w[i++];
            if (i == 4 && key != "ac" && key != "dc" && key != "pulse" && key != "white") {
                key = "dc";
                --i;
            }
            require(i < w.size() && seen.insert(key).second, bad);
            if (key == "dc") e.value = number(w[i++]);
            else if (key == "ac") e.ac = number(w[i++]);
            else if (key == "white" && e.kind == 'v') {
                e.white = number(w[i++]);
                require(e.white > 0, bad);
            } else {
                require(key == "pulse" && i + 7 <= w.size(), bad);
                for (int j = 0; j < 7; ++j) e.pulse.push_back(number(w[i++]));
                const auto& t = e.pulse;
                require(t[2] >= 0 && t[3] > 0 && t[4] > 0 && t[5] >= 0 && t[6] >= t[3]+t[4]+t[5], bad);
            }
        }
        if (!e.pulse.empty() && !seen.contains("dc")) e.value = e.pulse.front();
    } else {
        require(w.size() == (controlled ? 6u : 4u), bad);
        e.value = number(w.back());
        if (controlled) {
            e.p = c.node(w[3]);
            e.q = c.node(w[4]);
        } else if (e.kind == 'k') {
            auto coil = [&](const std::string& id) {
                require(id.starts_with('l') && c.devices.contains(id), "Missing inductor: " + id);
                return c.parts.at(c.devices.at(id)).branch;
            };
            e.p = coil(w[1]);
            e.q = coil(w[2]);
            require(e.p != e.q && std::abs(e.value) <= 1, bad);
            e.value *= std::sqrt(c.parts[c.devices.at(w[1])].value * c.parts[c.devices.at(w[2])].value);
        } else require(e.value > 0, bad);
    }
    c.parts.push_back(std::move(e));
}

void analysis(Circuit& c, const Words& w) {
    const std::string bad = "Invalid or repeated SPICE analysis: " + w[0];
    require(c.mode.empty(), bad);
    c.mode = w[0].substr(1);
    if (c.mode == "op") require(w.size() == 1, bad);
    else if (c.mode == "dc") {
        require(w.size() == 5, bad);
        c.source = w[1];
        c.start = number(w[2]);
        c.stop = number(w[3]);
        c.step = number(w[4]);
        require(c.step != 0 && (c.stop-c.start)/c.step >= 0, bad);
    } else if (c.mode == "tran") {
        require(w.size() == 3, bad);
        c.step = number(w[1]);
        c.stop = number(w[2]);
        require(c.step > 0 && c.stop >= c.step, bad);
    } else {
        const bool noise = c.mode == "noise";
        require((noise || c.mode == "ac") && w.size() == (noise ? 8u : 5u), bad);
        if (noise) {
            require(w[1] == "v", bad);
            c.probes.push_back(w[2]);
            c.source = w[3];
        }
        c.sweep = w[w.size()-4];
        c.step = number(w[w.size()-3]);
        c.start = number(w[w.size()-2]);
        c.stop = number(w.back());
        require((c.sweep == "dec" || c.sweep == "lin") && c.step == std::floor(c.step) &&
                c.step >= (c.sweep == "lin" ? 2 : 1) && c.step <= max_points &&
                c.start > 0 && c.stop > c.start, bad);
    }
}

Circuit compile(std::string_view deck, const SpiceOptions& options) {
    Circuit c;
    std::set<std::string> ports, used;
    if (!options.pex.empty()) {
        const auto lines = cards(options.pex);
        require(lines.size() >= 3 && lines.front()[0] == ".subckt" && lines.front().size() >= 3 &&
                lines.back()[0] == ".ends" && (lines.back().size() == 1 ||
                (lines.back().size() == 2 && lines.back()[1] == lines.front()[1])), "Invalid PEX .subckt");
        ports.insert(lines.front().begin()+2, lines.front().end());
        require(ports.size()+2 == lines.front().size(), "Duplicate PEX port");
        for (std::size_t i = 1; i+1 < lines.size(); ++i) {
            Words w = lines[i];
            require(w.size() == 4 && std::string("rlck").find(w[0][0]) != std::string::npos,
                    "Invalid PEX element: " + w[0]);
            for (std::size_t j = 1; j <= 2; ++j) {
                if (w[0][0] == 'k') w[j] = "l:pex:" + w[j];
                else if (!ports.contains(w[j]) && w[j] != "0") w[j] = ":pex:" + w[j];
            }
            w[0] = w[0].substr(0, 1) + ":pex:" + w[0];
            add_element(c, w);
        }
        for (const auto& port : ports) require(c.nodes.contains(port), "Disconnected PEX port: " + port);
    }
    if (options.schematic) {
        std::set<std::string> split, intact;
        // Only R and L connect ports at DC. Coupling must not join two nets.
        std::vector<std::size_t> parent(c.size);
        for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = i;
        auto root = [&](std::size_t i) {
            while (i != parent[i]) {
                parent[i] = parent[parent[i]];
                i = parent[i];
            }
            return i;
        };
        for (const auto& e : c.parts)
            if (e.kind == 'r' || e.kind == 'l') parent[root(e.a)] = root(e.b);
        std::map<std::string, std::size_t> net_roots;
        std::map<std::size_t, std::string> port_nets;
        for (const auto& part : options.schematic->components) {
            if (part.dnp) continue;
            const auto ref = lower(part.reference);
            Words w{ref};
            for (const auto& pin : part.pins) {
                const auto port = ref + "." + lower(pin.number);
                const auto net = lower(pin.net_name);
                const bool match = ports.contains(port);
                if (match) {
                    const auto group = root(c.nodes.at(port));
                    require(used.insert(port).second && !net.empty() && group != root(0) &&
                            net_roots.emplace(net, group).first->second == group &&
                            port_nets.emplace(group, net).first->second == net,
                            "PEX connectivity differs at " + port);
                }
                if (!net.empty()) (match ? split : intact).insert(net);
                w.push_back(match || net.empty() ? port : net);
            }
            if (ref.starts_with('j')) continue;
            require(!ref.empty() && part.pins.size() == (ref.starts_with('e') || ref.starts_with('g') ? 4u : 2u),
                    "Missing SPICE pin model for " + ref);
            const auto values = cards(part.value);
            require(values.size() == 1, "Missing SPICE value for " + ref);
            w.insert(w.end(), values[0].begin(), values[0].end());
            add_element(c, w);
        }
        for (const auto& port : ports) require(used.contains(port), "Unknown schematic pin: " + port);
        for (const auto& net : split) require(!intact.contains(net), "Partial PEX net: " + net);
    }
    bool ended = false;
    for (const auto& w : cards(deck)) {
        require(!ended, "Unexpected card after .end");
        if (w[0] == ".end") ended = true;
        else if (w[0] == ".probe") {
            require(w.size() >= 2, "Empty .probe");
            c.probes.insert(c.probes.end(), w.begin()+1, w.end());
        } else if (w[0] == ".assert") {
            require(w.size() == 5, "Expected .assert metric node min max");
            c.limits.push_back({w[1], w[2], number(w[3]), number(w[4])});
        } else if (w[0].starts_with('.')) analysis(c, w);
        else add_element(c, w);
    }
    require(!c.mode.empty() && !c.probes.empty(), "Specify an analysis and a probe");
    require(c.size <= 1025 || options.engine == "ngspice", "Native MNA exceeds 1024 unknowns");
    std::set<std::string> names;
    for (const auto& name : c.probes) {
        require(c.nodes.contains(name) && c.nodes.at(name) != 0 && names.insert(name).second &&
                name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_./:+-") == std::string::npos,
                "Unknown, duplicate or invalid probe: " + name);
    }
    if (!c.source.empty()) {
        require(c.devices.contains(c.source) && (c.source[0] == 'v' || c.source[0] == 'i'),
                "Missing source: " + c.source);
        if (c.mode == "noise")
            require(c.probes.size() == 1 && c.parts[c.devices.at(c.source)].ac != 0,
                    "Noise needs one output and an AC source");
    }
    return c;
}

// Keep row zero for ground. The first row fixes its voltage at zero.
// Equal pivots keep the first row. The same factors serve all fixed time steps.
struct Factors {
    Matrix lu;
    std::vector<std::size_t> swaps;

    explicit Factors(Matrix a) : lu(std::move(a)) {
        for (std::size_t k = 0; k < lu.size(); ++k) {
            std::size_t pivot = k;
            for (std::size_t i = k+1; i < lu.size(); ++i)
                if (std::abs(lu[i][k]) > std::abs(lu[pivot][k])) pivot = i;
            swaps.push_back(pivot);
            std::swap(lu[k], lu[pivot]);
            const auto d = std::abs(lu[k][k]);
            require(d > 0 && std::isfinite(d), "Singular SPICE matrix at pivot " + std::to_string(k));
            for (std::size_t i = k+1; i < lu.size(); ++i) {
                if (lu[i][k] == Complex{}) continue;
                lu[i][k] /= lu[k][k];
                for (std::size_t j = k+1; j < lu.size(); ++j) lu[i][j] -= lu[i][k]*lu[k][j];
            }
        }
    }

    Vector solve(Vector b) const {
        for (std::size_t i = 0; i < b.size(); ++i) std::swap(b[i], b[swaps[i]]);
        for (std::size_t i = 0; i < b.size(); ++i)
            for (std::size_t j = 0; j < i; ++j) b[i] -= lu[i][j]*b[j];
        for (std::size_t i = b.size(); i-- > 0;) {
            for (std::size_t j = i+1; j < b.size(); ++j) b[i] -= lu[i][j]*b[j];
            b[i] /= lu[i][i];
            require(std::isfinite(std::abs(b[i])), "Non-finite SPICE solution at row " + std::to_string(i));
        }
        return b;
    }
};

Matrix stamp(const Circuit& c, Complex s) {
    Matrix m(c.size, Vector(c.size));
    for (const auto& e : c.parts) {
        const auto a = e.a, b = e.b, k = e.branch;
        if (k) {
            m[a][k] += 1;
            m[b][k] -= 1;
            m[k][a] += 1;
            m[k][b] -= 1;
        }
        if (e.kind == 'r' || e.kind == 'c') {
            const Complex y = e.kind == 'r' ? 1/e.value : s*e.value;
            m[a][a] += y;
            m[b][b] += y;
            m[a][b] -= y;
            m[b][a] -= y;
        } else if (e.kind == 'l') m[k][k] -= s*e.value;
        else if (e.kind == 'k') {
            m[e.p][e.q] -= s*e.value;
            m[e.q][e.p] -= s*e.value;
        } else if (e.kind == 'e') {
            m[k][e.p] -= e.value;
            m[k][e.q] += e.value;
        } else if (e.kind == 'g') {
            m[a][e.p] += e.value;
            m[a][e.q] -= e.value;
            m[b][e.p] -= e.value;
            m[b][e.q] += e.value;
        }
    }
    m[0].assign(c.size, {});
    m[0][0] = 1;
    return m;
}

double pulse(const std::vector<double>& p, double time) {
    if (time <= p[2]) return p[0];
    const double t = std::fmod(time-p[2], p[6]);
    if (t < p[3]) return p[0]+(p[1]-p[0])*t/p[3];
    if (t <= p[3]+p[5]) return p[1];
    if (t < p[3]+p[5]+p[4]) return p[1]+(p[0]-p[1])*(t-p[3]-p[5])/p[4];
    return p[0];
}

Vector excitation(const Circuit& c, double x, const Vector& previous, double dt) {
    Vector b(c.size);
    for (const auto& e : c.parts) {
        if (e.kind == 'v' || e.kind == 'i') {
            double value = e.value;
            if (c.mode == "ac") value = e.ac;
            if (c.mode == "dc" && e.name == c.source) value = x;
            if (dt && !e.pulse.empty()) value = pulse(e.pulse, x);
            if (e.kind == 'v') b[e.branch] = value;
            else {
                b[e.a] -= value;
                b[e.b] += value;
            }
        } else if (dt && e.kind == 'c') {
            const auto history = (previous[e.a]-previous[e.b])*(e.value/dt);
            b[e.a] += history;
            b[e.b] -= history;
        } else if (dt && e.kind == 'l') b[e.branch] -= previous[e.branch]*(e.value/dt);
        else if (dt && e.kind == 'k') {
            b[e.p] -= previous[e.q]*(e.value/dt);
            b[e.q] -= previous[e.p]*(e.value/dt);
        }
    }
    b[0] = 0;
    return b;
}

// Solve A^T z = selector once per frequency. Each source contributes
// its power density times the square of its transfer magnitude.
double noise_density(const Circuit& c, const Vector& z) {
    double power = 0;
    for (const auto& e : c.parts) {
        if (e.kind == 'r') {
            const auto gain = (e.a ? z[e.a] : Complex{}) - (e.b ? z[e.b] : Complex{});
            power += thermal/e.value * std::norm(gain);
        }
        if (e.white) power += std::norm(z[e.branch]*e.white);
    }
    return std::sqrt(power);
}

std::vector<double> grid(const Circuit& c) {
    if (c.mode == "op") return {0};
    const bool log = c.sweep == "dec";
    const double span = c.stop-c.start;
    const double count = log ? std::log10(c.stop/c.start)*c.step :
                         c.sweep == "lin" ? c.step-1 : span/c.step;
    require(std::isfinite(count) && count < max_points, "SPICE sweep exceeds 100000 points");
    std::vector<double> axis;
    for (std::size_t i = 0; static_cast<double>(i) <= count+1e-10; ++i) {
        const double n = static_cast<double>(i);
        axis.push_back(log ? c.start*std::pow(10., n/c.step) :
                       c.start+n*(c.sweep == "lin" ? span/(c.step-1) : c.step));
    }
    if (c.mode == "tran" && c.stop-axis.back() > c.step*1e-10) axis.push_back(c.stop);
    return axis;
}

struct Stats {
    std::string version = "native-mna-1", solver = "dense-lu";
    std::size_t factors = 0;
    double worst = 0;
};

void native(const Circuit& c, SpiceResult& result, Stats& stats) {
    Matrix a;
    std::optional<Factors> factors;
    Vector previous;
    double last_dt = 0;
    const bool noise = c.mode == "noise";
    for (std::size_t i = 0; i < result.axis.size(); ++i) {
        const double x = result.axis[i];
        double dt = 0;
        if (i && c.mode == "tran")
            dt = x == c.stop && x < static_cast<double>(i)*c.step ? x-result.axis[i-1] : c.step;
        if (!factors || noise || c.mode == "ac" || dt != last_dt) {
            const Complex s = noise || c.mode == "ac" ? Complex(0, 2*pi*x) : Complex(dt ? 1/dt : 0);
            a = stamp(c, s);
            if (noise)
                for (std::size_t r = 0; r < a.size(); ++r)
                    for (std::size_t j = 0; j < r; ++j) std::swap(a[r][j], a[j][r]);
            factors.emplace(a);
            ++stats.factors;
            last_dt = dt;
        }
        Vector b = noise ? Vector(c.size) : excitation(c, x, previous, dt);
        if (noise) b[c.nodes.at(c.probes.front())] = 1;
        previous = factors->solve(b);
        for (std::size_t r = 0; r < c.size; ++r) {
            Complex delta = -b[r];
            double scale = std::abs(b[r]);
            for (std::size_t j = 0; j < c.size; ++j) {
                const auto term = a[r][j]*previous[j];
                delta += term;
                scale += std::abs(term);
            }
            const double absolute = c.voltage_rows.contains(r) ? 1e-9 : 1e-12;
            const double error = std::abs(delta)/(absolute+1e-6*scale);
            require(error <= 1, "SPICE did not converge at sample " + std::to_string(i) +
                    ", row " + std::to_string(r));
            stats.worst = std::max(stats.worst, error);
        }
        for (auto& probe : result.probes)
            probe.samples.push_back(noise ? noise_density(c, previous) : previous[c.nodes.at(probe.node)]);
    }
}

// Emit only numeric node and device IDs. User text cannot add control commands.
std::string ng_deck(const Circuit& c) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << "* HyperRoute\n.option "
        << (c.mode == "noise" ? "sparse" : "klu")
        << " reltol=1e-6 abstol=1e-12 vntol=1e-9 method=gear maxord=1 temp=27 filetype=ascii\n"
        << ".control\nversion\n.endc\n";
    auto node = [](std::size_t i) { return i ? "n" + std::to_string(i) : std::string("0"); };
    auto id = [&](const Element& e) {
        return std::string(1, e.kind) + std::to_string(e.branch ? e.branch : c.devices.at(e.name));
    };
    std::map<std::size_t, double> coils;
    for (const auto& e : c.parts) {
        if (e.kind == 'k') {
            out << id(e) << " l" << e.p << " l" << e.q << ' '
                << e.value/std::sqrt(coils.at(e.p)*coils.at(e.q)) << '\n';
            continue;
        }
        if (e.kind == 'l') coils[e.branch] = e.value;
        auto positive = node(e.a);
        if (e.white) {
            const auto label = id(e);
            out << "rn" << label << " noise" << label << " 0 " << e.white*e.white/thermal << '\n'
                << "en" << label << ' ' << positive << " mid" << label << " noise" << label << " 0 1\n";
            positive = "mid" + label;
        }
        out << id(e) << ' ' << positive << ' ' << node(e.b) << ' ';
        if (e.kind == 'e' || e.kind == 'g') out << node(e.p) << ' ' << node(e.q) << ' ';
        if (e.kind == 'v' || e.kind == 'i') {
            out << "dc " << e.value << " ac " << e.ac;
            if (!e.pulse.empty()) {
                out << " pulse(";
                for (double v : e.pulse) out << v << ' ';
                out << ')';
            }
        } else out << e.value;
        out << '\n';
    }
    if (c.mode != "noise") {
        out << ".save";
        for (const auto& name : c.probes) out << " v(" << node(c.nodes.at(name)) << ')';
        out << '\n';
    }
    out << '.' << c.mode;
    if (c.mode == "dc") out << ' ' << id(c.parts[c.devices.at(c.source)]) << ' ' << c.start << ' ' << c.stop << ' ' << c.step;
    if (c.mode == "tran") out << ' ' << c.step << ' ' << c.stop << " 0 " << c.step;
    if (c.mode == "noise") out << " v(" << node(c.nodes.at(c.probes.front())) << ") " << id(c.parts[c.devices.at(c.source)]);
    if (!c.sweep.empty()) out << ' ' << c.sweep << ' ' << c.step << ' ' << c.start << ' ' << c.stop;
    return out.str() + "\n.end\n";
}

struct Workspace {
    fs::path dir;
    Workspace() {
        std::random_device random;
        dir = fs::temp_directory_path() / ("kr-spice-" + std::to_string(random()) + "-" + std::to_string(random()));
#ifdef _WIN32
        require(fs::create_directory(dir), "Cannot create the ngspice directory");
#else
        require(::mkdir(dir.c_str(), 0700) == 0, "Cannot create the ngspice directory");
#endif
    }
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

bool launch(const fs::path& dir) {
    const std::string missing = "Cannot start ngspice. Check PATH.";
#ifdef _WIN32
    std::wstring path(32768, L'\0'), program(32768, L'\0');
    const DWORD length = GetEnvironmentVariableW(L"PATH", path.data(), static_cast<DWORD>(path.size()));
    require(length && length < path.size(), missing);
    DWORD n = SearchPathW(path.c_str(), L"ngspice_con.exe", nullptr, static_cast<DWORD>(program.size()), program.data(), nullptr);
    if (!n) n = SearchPathW(path.c_str(), L"ngspice.exe", nullptr, static_cast<DWORD>(program.size()), program.data(), nullptr);
    require(n && n < program.size(), missing);
    std::wstring args = L"ngspice -n -b -o log -r raw deck";
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION child{};
    require(CreateProcessW(program.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, dir.c_str(), &start, &child) != 0, missing);
    CloseHandle(child.hThread);
    DWORD code = 1;
    WaitForSingleObject(child.hProcess, INFINITE);
    const bool ok = GetExitCodeProcess(child.hProcess, &code) && code == 0;
    CloseHandle(child.hProcess);
    return ok;
#else
    Words args{"ngspice", "-n", "-b", "-o", (dir/"log").string(), "-r", (dir/"raw").string(),
               (dir/"deck").string()};
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t pid{};
    posix_spawn_file_actions_t actions;
    require(posix_spawn_file_actions_init(&actions) == 0, missing);
    const bool started = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) == 0 &&
                         posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO) == 0 &&
                         posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    require(started, missing);
    int status{};
    while (waitpid(pid, &status, 0) < 0) require(errno == EINTR, "Cannot wait for ngspice");
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}

void ngspice(const Circuit& c, SpiceResult& result, Stats& stats) {
    Workspace temp;
    std::ofstream input(temp.dir/"deck");
    input << ng_deck(c);
    input.close();
    require(input.good(), "Cannot write the ngspice deck");
    const bool ok = launch(temp.dir);
    const auto log = read_file((temp.dir/"log").string());
    const auto version = log.find("ngspice-");
    const auto diagnostic = lower(log);
    // KLU can write an invalid row and return success after a factor error.
    require(ok && version != std::string::npos && diagnostic.find("error:") == std::string::npos &&
            diagnostic.find("error (") == std::string::npos && diagnostic.find("fatal error") == std::string::npos &&
            diagnostic.find("aborted") == std::string::npos && diagnostic.find("singular matrix") == std::string::npos &&
            diagnostic.find("failed") == std::string::npos, log);
    stats.version = log.substr(version, log.find_first_of(" \r\n", version)-version);
    require(stats.version.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-_") == std::string::npos, log);
    stats.solver = c.mode == "noise" ? "sparse" : "klu";
    require(diagnostic.find("using " + stats.solver) != std::string::npos, log);
    std::ifstream raw(temp.dir/"raw");
    raw.imbue(std::locale::classic());
    std::size_t cols = 0, rows = 0;
    for (std::string line; std::getline(raw, line);) {
        if (line.starts_with("No. Variables:")) cols = std::stoul(line.substr(14));
        if (line.starts_with("No. Points:")) rows = std::stoul(line.substr(11));
        if (line.starts_with("Variables:")) break;
    }
    require(cols && rows && rows <= 1000000 && cols <= c.size+3, "Invalid ngspice result size\n" + log);
    std::map<std::string, std::size_t> columns;
    for (std::size_t i = 0; i < cols; ++i) {
        std::string line, name;
        std::getline(raw, line);
        std::istringstream fields(line);
        std::size_t index{};
        require((fields >> index >> name) && index == i, log);
        columns.emplace(name, i);
    }
    std::string label;
    require((raw >> label) && label == "Values:", log);
    const double last = result.axis.back();
    result.axis.clear();
    Vector row(cols);
    for (std::size_t i = 0; i < rows; ++i) {
        std::size_t index{};
        require((raw >> index) && index == i, log);
        for (std::size_t j = 0; j < cols; ++j) {
            std::string token;
            require(static_cast<bool>(raw >> token), log);
            const auto comma = token.find(',');
            // The frequency column has no defined imaginary component.
            row[j] = Complex(number(token.substr(0, comma)), j && comma != std::string::npos ?
                             number(token.substr(comma+1)) : 0);
        }
        result.axis.push_back(c.mode == "op" ? 0 : row[0].real());
        for (auto& probe : result.probes) {
            const auto key = c.mode == "noise" ? "onoise_spectrum" :
                             "v(n" + std::to_string(c.nodes.at(probe.node)) + ")";
            require(columns.contains(key), "Missing ngspice probe " + key + "\n" + log);
            probe.samples.push_back(row[columns.at(key)]);
        }
    }
    require(c.sweep == "dec" || std::abs(result.axis.back()-last) <= 1e-8*std::max(1e-15, std::abs(c.stop-c.start)),
            "Incomplete ngspice sweep\n" + log);
}

void measure(const Circuit& c, const std::vector<double>& axis, SpiceProbe& probe) {
    auto& m = probe.metrics;
    const auto& y = probe.samples;
    if (c.mode == "op" || c.mode == "dc") {
        m["dc_voltage"] = y.back().real();
    } else if (c.mode == "noise") {
        m["spot_noise"] = y.front().real();
        double area = 0;
        for (std::size_t i = 1; i < y.size(); ++i)
            area += (axis[i]-axis[i-1])*(std::norm(y[i])+std::norm(y[i-1]))/2;
        m["rms_noise"] = std::sqrt(area);
    } else if (c.mode == "tran") {
        double low = y.front().real(), high = low, final = y.back().real();
        std::size_t settled = 0;
        for (std::size_t i = 0; i < y.size(); ++i) {
            low = std::min(low, y[i].real());
            high = std::max(high, y[i].real());
            if (std::abs(y[i].real()-final) > 0.02*std::abs(final-y.front().real())) settled = i+1;
        }
        m["final_voltage"] = final;
        m["overshoot"] = high-std::max(y.front().real(), final);
        m["undershoot"] = std::min(y.front().real(), final)-low;
        m["crosstalk_peak"] = std::max(std::abs(low-y.front().real()), std::abs(high-y.front().real()));
        m["settling_time"] = axis[settled];
    } else {
        const double gain = std::abs(y[0]);
        m["gain"] = gain;
        double phase = std::arg(y[0]);
        m["phase_deg"] = phase*180/pi;
        for (std::size_t i = 1; i < y.size(); ++i) {
            const double a = std::abs(y[i-1]), b = std::abs(y[i]);
            const double delta = std::remainder(std::arg(y[i])-std::arg(y[i-1]), 2*pi);
            const auto fraction = [&](double level) {
                return b > 0 ? std::log(level/a)/std::log(b/a) : (a-level)/a;
            };
            const double half = gain/std::sqrt(2.);
            if (a > half && b <= half && half > 0 && !m.contains("bandwidth"))
                m["bandwidth"] = axis[i-1]*std::pow(axis[i]/axis[i-1], fraction(half));
            if (a > 1 && b <= 1 && !m.contains("phase_margin"))
                m["phase_margin"] = 180+(phase+delta*fraction(1))*180/pi;
            phase += delta;
        }
    }
    for (const auto& [key, value] : m) require(std::isfinite(value), "Non-finite metric: " + key);
}

void plot(std::ostream& html, const SpiceProbe& probe, const std::vector<double>& x,
          bool logarithmic, bool phase) {
    std::vector<double> y;
    for (auto v : probe.samples)
        y.push_back(phase ? std::arg(v)*180/pi : logarithmic ? std::abs(v) : v.real());
    const auto [low, high] = std::minmax_element(y.begin(), y.end());
    const auto scale = [&](double v) { return logarithmic ? std::log(v) : v; };
    const double span = scale(x.back())-scale(x.front());
    html << "<h3>" << probe.node << (phase ? " phase (degrees)" : "") << "</h3><p>Range "
         << *low << " to " << *high << "</p><svg viewBox=\"0 0 820 220\" role=\"img\"><title>"
         << probe.node << "</title><polyline fill=\"none\" stroke=\"#006d77\" stroke-width=\"2\" points=\"";
    for (std::size_t i = 0; i < y.size(); ++i) {
        const double u = span ? (scale(x[i])-scale(x.front()))/span : 0.5;
        const double v = *high == *low ? 0.5 : (y[i]-*low)/(*high-*low);
        html << 10+800*u << ',' << 210-200*v << ' ';
    }
    if (y.size() == 1) html << "412,110";
    html << "\"/></svg><p>" << x.front() << " to " << x.back() << "</p>";
}

void reports(const Circuit& c, const SpiceOptions& options, std::string_view deck,
             const Stats& stats, SpiceResult& result) {
    std::ostringstream json, html;
    json.imbue(std::locale::classic());
    html.imbue(std::locale::classic());
    const bool native_engine = options.engine == "native";
    const bool ac = c.mode == "ac", noise = c.mode == "noise";
    const std::string units = ac ? "Hz, V" : noise ? "Hz, V/sqrt(Hz)" : c.mode == "tran" ? "s, V" :
                              c.source.starts_with('i') ? "A, V" : "V, V";
    std::ostringstream metadata;
    metadata.imbue(std::locale::classic());
    metadata << std::setprecision(12) << "\"engine\":\"" << options.engine << "\",\"version\":\""
             << stats.version << "\",\"solver\":\"" << stats.solver << "\",\"analysis\":\"" << c.mode
             << "\",\"options\":{\"reltol\":1e-6,\"abstol\":1e-12,\"vntol\":1e-9,\"temperature_c\":27,"
             << "\"method\":\"" << (native_engine ? "backward-euler" : "gear-1")
             << "\"},\"input_sha256\":{\"deck\":\"" << input_sha256(deck) << '"';
    if (options.schematic) metadata << ",\"schematic\":\"" << options.schematic->root_sha256 << '"';
    if (!options.pex.empty()) metadata << ",\"pex\":\"" << input_sha256(options.pex) << '"';
    metadata << ",\"sheets\":[";
    for (std::size_t i = 0; i < options.sheet_hashes.size(); ++i)
        metadata << (i ? "," : "") << std::quoted(options.sheet_hashes[i]);
    metadata << "]},\"convergence\":{\"accepted_points\":" << result.axis.size() << ",\"failures\":0";
    if (native_engine) metadata << ",\"factorizations\":" << stats.factors << ",\"max_scaled_residual\":" << stats.worst;
    metadata << '}';
    json << std::setprecision(12) << "{\"schema_version\":1," << metadata.str() << ",\"units\":\""
         << units << "\",\"axis\":[";
    html << std::setprecision(12) << "<!doctype html><meta charset=\"utf-8\"><title>SPICE analysis</title>"
         << "<style>body{max-width:54rem;margin:auto;font:16px system-ui;color:#172e42}"
         << "pre{white-space:pre-wrap;overflow-wrap:anywhere}svg{width:100%;background:#eef6fa}</style>"
         << "<h1>SPICE ." << c.mode << "</h1><p>" << units << "</p><pre>" << metadata.str() << "</pre>";
    for (std::size_t i = 0; i < result.axis.size(); ++i) json << (i ? "," : "") << result.axis[i];
    json << "],\"probes\":[";
    for (auto& probe : result.probes) {
        measure(c, result.axis, probe);
        plot(html, probe, result.axis, ac || noise, false);
        if (ac) plot(html, probe, result.axis, true, true);
        if (&probe != &result.probes.front()) json << ',';
        json << "{\"node\":" << std::quoted(probe.node) << ",\"samples\":[";
        for (std::size_t i = 0; i < probe.samples.size(); ++i) {
            const auto z = probe.samples[i];
            json << (i ? "," : "") << '[' << z.real() << ',' << z.imag() << ']';
        }
        json << "],\"metrics\":{";
        bool first = true;
        for (const auto& [key, value] : probe.metrics) {
            json << (first ? "" : ",") << std::quoted(key) << ':' << value;
            html << "<p>" << key << " = " << value << "</p>";
            first = false;
        }
        json << "}}";
    }
    json << "],\"assertions\":[";
    for (const auto& limit : c.limits) {
        const auto it = std::find_if(result.probes.begin(), result.probes.end(),
                                     [&](const SpiceProbe& p) { return p.node == limit.node; });
        require(it != result.probes.end() && it->metrics.contains(limit.metric) && limit.low <= limit.high,
                "Invalid or unavailable SPICE assertion: " + limit.metric + " " + limit.node);
        const double value = it->metrics.at(limit.metric);
        const bool ok = limit.low <= value && value <= limit.high;
        result.passed &= ok;
        if (&limit != &c.limits.front()) json << ',';
        json << "{\"node\":" << std::quoted(limit.node) << ",\"metric\":" << std::quoted(limit.metric)
             << ",\"min\":" << limit.low << ",\"max\":" << limit.high << ",\"value\":" << value
             << ",\"passed\":" << std::boolalpha << ok << '}';
        html << "<p>" << (ok ? "PASS " : "FAIL ") << limit.node << ' ' << limit.metric
             << " = " << value << " [" << limit.low << ", " << limit.high << "]</p>";
    }
    json << "],\"passed\":" << std::boolalpha << result.passed << "}\n";
    result.json = json.str();
    result.html = html.str() + (result.passed ? "<strong>PASS</strong>\n" : "<strong>FAIL</strong>\n");
}
}  // namespace

SpiceResult simulate_spice(std::string_view deck, const SpiceOptions& options) {
    require(options.engine == "native" || options.engine == "ngspice", "Expected native or ngspice");
    const auto hash = [](const std::string& s) {
        require(s.size() == 64 && s.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos,
                "Invalid schematic SHA-256");
    };
    if (options.schematic) hash(options.schematic->root_sha256);
    for (const auto& digest : options.sheet_hashes) hash(digest);
    const auto circuit = compile(deck, options);
    SpiceResult result;
    result.axis = grid(circuit);
    for (const auto& node : circuit.probes) result.probes.push_back({node, {}, {}});
    Stats stats;
    if (options.engine == "native") native(circuit, result, stats);
    else ngspice(circuit, result, stats);
    reports(circuit, options, deck, stats, result);
    return result;
}
}  // namespace kr

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_sim.hpp"
#include "kr/external_spice_adapter.hpp"
#include "ibis.hpp"
#include "sparse_lu.hpp"
#include "sparse_lu_accelerate.hpp"
#include "scheduler.hpp"
#include <chrono>

#include "kr/board_input.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/schematic_writer.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <locale>
#include <numbers>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <type_traits>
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
constexpr std::size_t max_transient_points = 4000000;
constexpr std::size_t dense_rows = 1025;  // Include ground.

void require(bool ok, std::string_view message) {
    if (!ok) throw std::runtime_error(std::string(message));
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return s;
}

double number(const std::string& word) {
    static constexpr std::pair<std::string_view, double> scale[]{
        {"", 1}, {"t", 1e12}, {"g", 1e9}, {"meg", 1e6}, {"k", 1e3}, {"m", 1e-3},
        {"u", 1e-6}, {"n", 1e-9}, {"p", 1e-12}, {"f", 1e-15}};
    double x{};
    const char* end = word.data() + word.size();
    auto [ptr, ec] = kr::from_chars_double(word.data() + word.starts_with('+'), end, x);
    if (ec == std::errc{} && !word.starts_with("+-")) {
        for (const auto& [suffix, factor] : scale)
            if (std::string_view(ptr, end) == suffix && std::isfinite(x * factor)) return x * factor;
    }
    throw std::runtime_error("Invalid SPICE value: " + word);
}

// A card is a range of consecutive tokens. Keep the source offsets so that a
// trial can identify its exact deck bytes without parsing a second time.
using Card = std::span<const std::string>;
constexpr std::size_t max_deck_bytes = 32 * 1024 * 1024;
constexpr std::size_t max_parts = 1000000;
struct DeckArena {
    Words words;
    std::vector<std::uint32_t> starts, offsets;

    std::size_t size() const { return starts.size()-1; }
    Card back() const { return (*this)[size()-1]; }
    Card operator[](std::size_t i) const {
        return Card(words).subspan(starts[i], starts[i+1]-starts[i]);
    }
};

DeckArena spice_arena_loader(std::string_view text) {
    require(text.size() <= max_deck_bytes, "SPICE input exceeds 32 MiB");
    DeckArena arena;
    constexpr std::string_view delimiters = " \t\r\v\f(),";
    for (std::size_t pos = 0; pos < text.size();) {
        auto line = text.substr(pos);
        line = line.substr(0, line.find('\n'));
        bool first = true;
        for (auto i = line.find_first_not_of(delimiters); i < line.size();) {
            const auto end = std::min(line.size(), line.find_first_of(delimiters, i));
            const auto word = line.substr(i, end-i);
            if (first && word.starts_with('*')) break;
            if (first && word == "+") {
                if (arena.starts.empty()) {
                    std::string bad(line);
                    for (char& c : bad) if (c == '(' || c == ')' || c == ',') c = ' ';
                    throw std::runtime_error("Unexpected continuation: " + bad);
                }
            } else {
                require(arena.words.size() < 4000000, "SPICE token limit");
                if (first) arena.starts.push_back(static_cast<std::uint32_t>(arena.words.size()));
                arena.offsets.push_back(static_cast<std::uint32_t>(pos+i));
                arena.words.push_back(lower(std::string(word)));
            }
            first = false;
            i = line.find_first_not_of(delimiters, end);
        }
        pos += line.size()+1;
    }
    arena.starts.push_back(static_cast<std::uint32_t>(arena.words.size()));
    return arena;
}

// Open addressing keeps the index flat. Only insertion order assigns IDs.
// No output depends on the hash function or on the order of slots.
class NameIndex {
    struct Entry { std::string name; std::size_t id{}; };
    std::vector<Entry> slots = std::vector<Entry>(16);
    std::size_t used{};

    std::size_t find(const std::string& name) const {
        auto i = std::hash<std::string>{}(name) % slots.size();
        while (!slots[i].name.empty() && slots[i].name != name) i = (i+1) % slots.size();
        return i;
    }

public:
    bool contains(const std::string& name) const { return !slots[find(name)].name.empty(); }
    std::size_t at(const std::string& name) const {
        const auto& slot = slots[find(name)];
        if (slot.name.empty()) throw std::out_of_range("Unknown SPICE name");
        return slot.id;
    }
    bool insert(const std::string& name, std::size_t id) {
        require(!name.empty(), "Empty SPICE name");
        if (used*2 == slots.size()) {
            auto old = std::move(slots);
            slots.resize(old.size()*2);
            for (auto& slot : old)
                if (!slot.name.empty()) slots[find(slot.name)] = std::move(slot);
        }
        auto& slot = slots[find(name)];
        if (!slot.name.empty()) return false;
        slot = {name, id};
        ++used;
        return true;
    }
    std::size_t bytes() const { return slots.capacity()*sizeof(Entry); }
};

struct Element {
    std::string name;
    std::string diode;
    char kind{};
    std::size_t a{}, b{}, p{}, q{}, branch{};
    double value{}, ac{}, white{};
    std::vector<double> pulse;
};

struct Limit {
    std::string metric, node;
    double low, high;
};

struct Port {
    std::string positive, negative;
    double ohms{};
};

struct Circuit {
    NameIndex nodes, devices;
    Circuit() {
        nodes.insert("0", 0);
        nodes.insert("gnd", 0);
    }
    std::set<std::size_t> voltage_rows;
    std::vector<Element> parts;
    std::vector<ibis::Buffer> buffers;
    std::vector<Limit> limits;
    Words probes;
    std::string mode, sweep, source;
    std::vector<Port> ports;
    std::map<std::string, std::pair<double, double>> diodes;
    std::string transfer, roots, harmonic;
    double amplitude{};
    bool optional_analysis() const { return mode == "sp" || mode == "pz" || mode == "disto"; }
    double start{}, stop{}, step{};
    std::size_t size = 1, pex_parts = 0;
    std::size_t node(const std::string& name) {
        if (!nodes.insert(name, size)) return nodes.at(name);
        require(size < SpiceCsc<double>::max_rows, "SPICE sparse row limit");
        return size++;
    }
};

void add_element(Circuit& c, Card w) {
    require(c.parts.size() < max_parts, "SPICE device limit");
    Element e;
    e.name = w.front();
    e.kind = e.name.front();
    const bool source = e.kind == 'v' || e.kind == 'i';
    const bool controlled = e.kind == 'e' || e.kind == 'g';
    require(source || controlled || e.kind == 'r' || e.kind == 'c' || e.kind == 'l' || e.kind == 'k' || e.kind == 'd',
            "Missing SPICE model for " + e.name);
    const std::string bad = "Invalid SPICE element: " + e.name;
    require(w.size() >= 4 && c.devices.insert(e.name, c.parts.size()), bad);
    if (e.kind != 'k') {
        e.a = c.node(w[1]);
        e.b = c.node(w[2]);
    }
    if (e.kind == 'v' || e.kind == 'e' || e.kind == 'l') {
        e.branch = c.size++;
        c.voltage_rows.insert(e.branch);
    }
    if (e.kind == 'd') {
        require(w.size() == 4, bad);
        e.diode = w[3];
    } else if (source) {
        bool dc = false, ac = false, white = false, pulse_seen = false;
        for (std::size_t i = 3; i < w.size();) {
            auto key = w[i++];
            if (i == 4 && key != "ac" && key != "dc" && key != "pulse" && key != "white") {
                key = "dc";
                --i;
            }
            bool& seen = key == "dc" ? dc : key == "ac" ? ac : key == "white" ? white : pulse_seen;
            require(i < w.size() && !seen, bad);
            seen = true;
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
        if (!e.pulse.empty() && !dc) e.value = e.pulse.front();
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

void analysis(Circuit& c, Card w) {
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
    } else if (c.mode == "pz") {
        require(c.ports.empty() && w.size() == 8 && (w[5] == "vol" || w[5] == "cur") &&
                (w[6] == "pol" || w[6] == "zer" || w[6] == "pz") && w[7] == "rad/s", bad);
        c.ports = {{w[1], w[2]}, {w[3], w[4]}};
        c.transfer = w[5];
        c.roots = w[6];
    } else {
        const bool noise = c.mode == "noise";
        if (c.mode == "sp") {
            require(w.size() == 6 && w[5] == "hz", bad);
        } else if (c.mode == "disto") {
            require(w.size() == 9 && w[1] == "dec" && w[5] == "hz" &&
                    (w[8] == "2" || w[8] == "3"), bad);
            c.source = w[6];
            c.amplitude = number(w[7]);
            c.harmonic = w[8];
            require(c.amplitude > 0, bad);
        } else require((noise || c.mode == "ac") && w.size() == (noise ? 8u : 5u), bad);
        if (noise) {
            require(w[1] == "v", bad);
            c.probes.push_back(w[2]);
            c.source = w[3];
        }
        const std::size_t base = noise ? 4 : 1;
        c.sweep = w[base];
        c.step = number(w[base+1]);
        c.start = number(w[base+2]);
        c.stop = number(w[base+3]);
        require((c.sweep == "dec" || c.sweep == "lin") && c.step == std::floor(c.step) &&
                c.step >= (c.sweep == "lin" ? 2 : 1) && c.step <= max_points &&
                c.start > 0 && c.stop > c.start, bad);
        if (c.mode == "sp" && c.sweep == "lin") require(c.step >= 3, "Use at least three linear S samples");
    }
}

void connect_buffers(Circuit& c, const SpiceOptions& options, const std::vector<Words>& bindings,
                     const std::set<std::string>& ports) {
    require(c.mode == "tran" && options.engine == "native" && !options.ibis.empty() && !ports.empty(),
            "IBIS needs native .tran, a local IBIS file and PEX ports");
    c.buffers = ibis::read(options.ibis, bindings, ports);
    for (auto& b : c.buffers) {
        const auto terminal = c.nodes.at(b.port);
        auto passive = [&](char kind, double value, std::size_t a, std::size_t end) {
            require(c.parts.size() < max_parts, "SPICE device limit");
            Element e;
            e.kind = kind;
            e.a = a;
            e.b = end;
            e.value = value;
            if (kind == 'l') {
                e.branch = c.size++;
                c.voltage_rows.insert(e.branch);
            }
            c.parts.push_back(std::move(e));
        };
        b.die = terminal;
        if (b.capacitance) passive('c', b.capacitance, terminal, 0);
        if (b.resistance) {
            b.die = c.size++;
            passive('r', b.resistance, terminal, b.die);
        }
        if (b.inductance) {
            const auto start = b.die;
            b.die = c.size++;
            passive('l', b.inductance, start, b.die);
        }
        if (b.die_cap) passive('c', b.die_cap, b.die, 0);
        require(c.nodes.insert("die:" + b.port, b.die), "Reserved IBIS node for " + b.port);
    }
}

Circuit compile(const DeckArena& deck, const SpiceOptions& options, Words* port_header = nullptr,
                SpicePreparation* counts = nullptr) {
    if (counts) ++counts->preparations;
    Circuit c;
    if (options.engine == "xyce") detail::check_xyce_syntax(options.pex);
    std::set<std::string> ports, used;
    if (!options.pex.empty()) {
        const auto lines = spice_arena_loader(options.pex);
        require(lines.size() >= 3 && lines[0][0] == ".subckt" && lines[0].size() >= 3 &&
                lines.back()[0] == ".ends" && (lines.back().size() == 1 ||
                (lines.back().size() == 2 && lines.back()[1] == lines[0][1])), "Invalid PEX .subckt");
        if (port_header) port_header->assign(lines[0].begin(), lines[0].end());
        ports.insert(lines[0].begin()+2, lines[0].end());
        require(ports.size()+2 == lines[0].size(), "Duplicate PEX port");
        for (std::size_t i = 1; i+1 < lines.size(); ++i) {
            Words w(lines[i].begin(), lines[i].end());
            require(w.size() == 4 && std::string("rlck").find(w[0][0]) != std::string::npos,
                    "Invalid PEX element: " + w[0]);
            for (std::size_t j = 1; j <= 2; ++j) {
                if (w[0][0] == 'k') w[j] = "l:pex:" + w[j];
                else if (!ports.contains(w[j]) && w[j] != "0") w[j] = ":pex:" + w[j];
            }
            w[0] = w[0].substr(0, 1) + ":pex:" + w[0];
            add_element(c, w);
        }
        c.pex_parts = c.parts.size();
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
            if (options.engine == "xyce") detail::check_xyce_syntax(part.value);
            const auto values = spice_arena_loader(part.value);
            require(values.size() == 1, "Missing SPICE value for " + ref);
            w.insert(w.end(), values[0].begin(), values[0].end());
            add_element(c, w);
        }
        for (const auto& port : ports) require(used.contains(port), "Unknown schematic pin: " + port);
        for (const auto& net : split) require(!intact.contains(net), "Partial PEX net: " + net);
    }
    std::vector<Words> bindings;
    bool ended = false;
    for (std::size_t row = 0; row < deck.size(); ++row) {
        const auto w = deck[row];
        require(!ended, "Unexpected card after .end");
        if (w[0] == ".end") {
            require(w.size() == 1, options.engine == "xyce" ? "Unexpected arguments after .end" : "Invalid SPICE .end");
            ended = true;
        } else if (w[0] == ".port") {
            require(w.size() == 5 && c.ports.size() < 2 && w[1] == std::to_string(c.ports.size()+1),
                    "Specify .port 1 and .port 2 in order with both nodes and impedance in ohms");
            c.ports.push_back({w[2], w[3], number(w[4])});
            require(c.ports.back().ohms > 0, "Specify a positive reference impedance");
        } else if (w[0] == ".model") {
            require(w.size() == 5 && w[2] == "d" && w[3].starts_with("is=") && w[4].starts_with("n="),
                    "Expected .model name D(IS=value N=value)");
            const double is = number(w[3].substr(3)), n = number(w[4].substr(2));
            require(is > 0 && n > 0 && c.diodes.emplace(w[1], std::pair{is, n}).second,
                    "Invalid or duplicate diode model: " + w[1]);
        } else if (w[0] == ".ibis") bindings.emplace_back(w.begin(), w.end());
        else if (w[0] == ".probe") {
            require(w.size() >= 2, "Empty .probe");
            c.probes.insert(c.probes.end(), w.begin()+1, w.end());
        } else if (w[0] == ".assert") {
            require(w.size() == 5, "Expected .assert metric node min max");
            c.limits.push_back({w[1], w[2], number(w[3]), number(w[4])});
        } else if (w[0].starts_with('.')) analysis(c, w);
        else add_element(c, w);
    }
    const auto valid_name = [](const std::string& name) {
        return name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_./:+-") == std::string::npos;
    };
    if (c.optional_analysis()) {
        require(options.engine == "ngspice", "This analysis requires --spice-engine ngspice");
        require(c.limits.empty(), "This analysis does not accept .assert");
    }
    if (c.mode == "sp" || c.mode == "pz") {
        require(c.ports.size() == 2 && c.probes.empty(), "Specify two ports without .probe");
        for (const auto& p : c.ports) {
            require(valid_name(p.positive) && valid_name(p.negative) && c.nodes.contains(p.positive) &&
                    c.nodes.contains(p.negative) && c.nodes.at(p.positive) != c.nodes.at(p.negative),
                    "Invalid SPICE port terminals");
        }
        if (c.mode == "sp") {
            const auto& a = c.ports[0];
            const auto& b = c.ports[1];
            require(c.nodes.at(a.negative) == 0 && c.nodes.at(b.negative) == 0 &&
                    c.nodes.at(a.positive) != c.nodes.at(b.positive), "Use distinct ground-referenced S ports");
        }
    } else {
        require(c.ports.empty(), "Use .port only with .sp");
        require(!c.mode.empty() && !c.probes.empty(), "Specify an analysis and a probe");
    }
    require(c.diodes.empty() || c.mode == "disto", "Use diode models only with .disto");
    for (const auto& e : c.parts)
        if (e.kind == 'd') require(c.mode == "disto" && c.diodes.contains(e.diode), "Missing SPICE model for " + e.name);
    if (!bindings.empty() || !options.ibis.empty()) connect_buffers(c, options, bindings, ports);
    require(c.parts.size() <= max_parts, "SPICE device limit");
    require(c.size <= SpiceCsc<double>::max_rows, "SPICE sparse row limit");
    require(c.size <= dense_rows || c.buffers.empty(), "Native IBIS exceeds 1024 unknowns");
    std::set<std::string> names;
    for (const auto& name : c.probes) {
        require(c.nodes.contains(name) && c.nodes.at(name) != 0 && names.insert(name).second &&
                valid_name(name),
                "Unknown, duplicate or invalid probe: " + name);
    }
    if (!c.source.empty()) {
        require(c.devices.contains(c.source) && (c.source[0] == 'v' || c.source[0] == 'i'),
                "Missing source: " + c.source);
        if (c.mode == "disto") require(valid_name(c.source), "Invalid distortion source name");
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

// Enumerate the topology once. The sign applies to either a unit branch
// connection or the coefficient of the element.
enum class Stamp { unit, minus_unit, value, minus_value };

void matrix_terms(const Circuit& c, auto emit) {
    for (std::size_t i = 0; i < c.parts.size(); ++i) {
        const auto& e = c.parts[i];
        const auto a = e.a, b = e.b, k = e.branch;
        const auto add = [&](std::size_t row, std::size_t col, Stamp op) {
            if (row) emit(row, col, i, op);
        };
        if (k) {
            add(a, k, Stamp::unit);
            add(b, k, Stamp::minus_unit);
            add(k, a, Stamp::unit);
            add(k, b, Stamp::minus_unit);
        }
        if (e.kind == 'r' || e.kind == 'c') {
            add(a, a, Stamp::value);
            add(b, b, Stamp::value);
            add(a, b, Stamp::minus_value);
            add(b, a, Stamp::minus_value);
        } else if (e.kind == 'l') add(k, k, Stamp::minus_value);
        else if (e.kind == 'k') {
            add(e.p, e.q, Stamp::minus_value);
            add(e.q, e.p, Stamp::minus_value);
        } else if (e.kind == 'e') {
            add(k, e.p, Stamp::minus_value);
            add(k, e.q, Stamp::value);
        } else if (e.kind == 'g') {
            add(a, e.p, Stamp::value);
            add(a, e.q, Stamp::minus_value);
            add(b, e.p, Stamp::minus_value);
            add(b, e.q, Stamp::value);
        }
    }
}

Complex coefficient(char kind, double value, Complex s, Stamp op) {
    if (op == Stamp::unit) return 1;
    if (op == Stamp::minus_unit) return -1;
    const Complex y = kind == 'r' ? Complex(1/value) :
                      kind == 'e' || kind == 'g' ? Complex(value) : s*value;
    return op == Stamp::value ? y : -y;
}

void stamp_parts(const Circuit& c, Complex s, auto add) {
    matrix_terms(c, [&](std::size_t row, std::size_t col, std::size_t i, Stamp op) {
        const auto& e = c.parts[i];
        add(row, col, coefficient(e.kind, e.value, s, op));
    });
}

Matrix stamp(const Circuit& c, Complex s) {
    Matrix m(c.size, Vector(c.size));
    stamp_parts(c, s, [&](std::size_t r, std::size_t j, Complex value) {
        if (r) m[r][j] += value;
    });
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

// Integrate the linear pulse as deviations from the operating point. For
// G x + D x' = b i, a trapezoidal substep of length h gives
// x1 = (G + 2D/h)^-1 (4D/h x0 + b (2i0 + di)) - x0.
// Append i and its increment to the state. Squaring this map eight times
// composes 256 substeps without 256 solves at every observation. Split at
// each pulse corner so the source is linear throughout each composition.
using RealRows = std::vector<std::vector<double>>;

RealRows pulse_map(const Circuit& c, const Element& load, const Matrix& dynamic,
                   const std::vector<std::size_t>& rows, double interval) {
    const auto n = rows.size();
    RealRows map(n+2, std::vector<double>(n+2));
    constexpr int levels = 8;
    const double scale = 2.0*(1 << levels)/interval;
    auto a = stamp(c, scale);
    // Ground must stay zero even when a large admittance dominates a pivot.
    for (std::size_t r = 1; r < c.size; ++r) a[r][0] = 0;
    const Factors factors(std::move(a));
    for (std::size_t j = 0; j < n; ++j) {
        Vector b(c.size);
        for (std::size_t r = 1; r < c.size; ++r)
            b[r] = 2*scale*dynamic[r][rows[j]].imag();
        const auto col = factors.solve(std::move(b));
        for (std::size_t r = 0; r < n; ++r) map[r][j] = col[rows[r]].real();
        map[j][j] -= 1;
    }
    Vector rhs(c.size);
    rhs[load.a] -= 1;
    rhs[load.b] += 1;
    rhs[0] = 0;
    const auto drive = factors.solve(std::move(rhs));
    for (std::size_t r = 0; r < n; ++r) {
        map[r][n] = 2*drive[rows[r]].real();
        map[r][n+1] = drive[rows[r]].real();
    }
    map[n][n] = map[n][n+1] = map[n+1][n+1] = 1;
    for (int level = 0; level < levels; ++level) {
        RealRows square(n+2, std::vector<double>(n+2));
        for (std::size_t r = 0; r < n+2; ++r)
            for (std::size_t k = 0; k < n+2; ++k)
                for (std::size_t j = 0; j < n+2; ++j) square[r][j] += map[r][k]*map[k][j];
        map.swap(square);
    }
    for (auto& row : map) row[n+1] /= (1 << levels);
    return map;
}

// Solve A^T z = selector once per frequency. Each source contributes
// its power density times the square of its transfer magnitude.
double noise_density(const Circuit& c, const Vector& z, std::span<const double> values) {
    double power = 0;
    for (std::size_t i = 0; i < c.parts.size(); ++i) {
        const auto& e = c.parts[i];
        if (e.kind == 'r') {
            const auto gain = (e.a ? z[e.a] : Complex{}) - (e.b ? z[e.b] : Complex{});
            const double r = values.empty() ? e.value : values[i];
            power += thermal/r * std::norm(gain);
        }
        if (e.white) power += std::norm(z[e.branch]*e.white);
    }
    return std::sqrt(power);
}

std::vector<double> grid(const Circuit& c) {
    if (c.mode == "op") return {0};
    if (c.mode == "pz") return {1};  // One solution, with a column for each root.
    const bool log = c.sweep == "dec";
    const double span = c.stop-c.start;
    const double count = log ? std::log10(c.stop/c.start)*c.step :
                         c.sweep == "lin" ? c.step-1 : span/c.step;
    const auto limit = c.mode == "tran" ? max_transient_points : max_points;
    require(std::isfinite(count) && count < static_cast<double>(limit), "SPICE sweep exceeds point limit");
    if (log && c.optional_analysis())
        require(count >= 1-1e-10 && std::abs(count-std::round(count)) < 1e-10,
                "End the decade sweep on a sample");
    std::vector<double> axis;
    for (std::size_t i = 0; static_cast<double>(i) <= count+1e-10; ++i) {
        const double n = static_cast<double>(i);
        axis.push_back(log ? c.start*std::pow(10., n/c.step) :
                       c.start+n*(c.sweep == "lin" ? span/(c.step-1) : c.step));
    }
    if (c.mode == "tran" && c.stop-axis.back() > c.step*1e-10) axis.push_back(c.stop);
    require(axis.size() <= limit, "SPICE sweep exceeds point limit");
    return axis;
}

struct Stats {
    std::string version = "native-mna-1", solver = "dense-lu";
    std::string status;
    std::size_t factors = 0;
    std::size_t accepted = 0;
    std::string tuning, external, convergence;
    double worst = 0;
    SpiceSparseStats sparse;
};

// Linearize each I/V curve at the last trial voltage. Check the actual
// current at the solution before the ordinary MNA residual check below.
Vector solve_buffers(const Circuit& c, const Matrix& a, Vector& b, const Vector& previous,
                     double time, std::size_t sample, Stats& stats) {
    Vector guess = previous.empty() ? Vector(c.size) : previous;
    for (int attempt = 0; attempt < 32; ++attempt) {
        auto matrix = a;
        auto rhs = b;
        for (const auto& buffer : c.buffers) {
            const auto k = buffer.die;
            const double v = guess[k].real();
            const auto current = buffer.evaluate(v, time, false);
            matrix[k][k] += current.slope;
            rhs[k] += v*current.slope - current.amps;
        }
        ++stats.factors;
        auto trial = Factors(std::move(matrix)).solve(std::move(rhs));
        bool converged = true;
        for (const auto& buffer : c.buffers) {
            const auto k = buffer.die;
            const double v = trial[k].real();
            if (std::abs(v-guess[k].real()) > 1e-9 + 1e-6*std::abs(v)) converged = false;
        }
        if (converged) {
            for (const auto& buffer : c.buffers) {
                const auto k = buffer.die;
                b[k] -= buffer.evaluate(trial[k].real(), time, true).amps;
            }
            return trial;
        }
        guess = std::move(trial);
    }
    throw std::runtime_error("IBIS did not converge at sample " + std::to_string(sample));
}

// A destination owns a consecutive range of terms. The ordinal is part
// of the sort key, including when both terminals have the same node.
struct Gather {
    struct Term {
        std::uint32_t row, col, part, ordinal;
        Stamp op;
    };
    std::vector<Term> terms;
    std::vector<std::uint32_t> starts;

    void add(std::size_t row, std::size_t col, std::size_t part, Stamp op) {
        terms.push_back({static_cast<std::uint32_t>(row), static_cast<std::uint32_t>(col),
                         static_cast<std::uint32_t>(part), static_cast<std::uint32_t>(terms.size()), op});
    }
    void prepare() {
        std::sort(terms.begin(), terms.end(), [](const Term& a, const Term& b) {
            return std::tie(a.col, a.row, a.ordinal) < std::tie(b.col, b.row, b.ordinal);
        });
        for (std::size_t i = 0; i < terms.size(); ++i) {
            if (i && terms[i].row == terms[i-1].row && terms[i].col == terms[i-1].col) continue;
            require(starts.size() < SpiceCsc<double>::max_entries, "SPICE sparse storage limit");
            starts.push_back(static_cast<std::uint32_t>(i));
        }
        starts.push_back(static_cast<std::uint32_t>(terms.size()));
    }
    std::size_t size() const { return starts.size()-1; }
    std::size_t bytes() const {
        return terms.capacity()*sizeof(Term) + starts.capacity()*sizeof(std::uint32_t);
    }
    void run(WorkerPool& pool, auto task) const {
        const auto chunks = std::min(pool.workers(), size());
        auto range = [&](std::size_t, std::size_t k) {
            for (auto i = size()*k/chunks; i < size()*(k+1)/chunks; ++i)
                task(i, std::span(terms).subspan(starts[i], starts[i+1]-starts[i]));
        };
        if (chunks == 1) range(0, 0);
        else if (chunks) pool.run(chunks, range, [] { return false; });
    }
};

struct StampPlan {
    Gather matrix, rhs;
    WorkerPool pool;
    std::vector<double> values;
    Vector sums, buffers[2];
    Matrix dense;
    std::optional<SpiceCsc<double>> real;
    std::optional<SpiceCsc<Complex>> complex;

    StampPlan(const Circuit& c, std::size_t threads) : pool(threads) {
        // At most six matrix and two history terms per device.
        require(c.parts.size() <= max_parts, "SPICE device limit");
        values.resize(c.parts.size());
        matrix.add(0, 0, 0, Stamp::unit);
        matrix_terms(c, [&](auto r, auto col, auto i, Stamp op) { matrix.add(r, col, i, op); });
        matrix.prepare();
        for (std::size_t i = 0; i < c.parts.size(); ++i) {
            const auto& e = c.parts[i];
            values[i] = e.value;
            if (e.kind == 'v' || e.kind == 'l') rhs.add(e.branch, 0, i, Stamp::value);
            if (e.kind == 'i' || e.kind == 'c') {
                if (e.a) rhs.add(e.a, 0, i, Stamp::value);
                if (e.b) rhs.add(e.b, 0, i, Stamp::minus_value);
            }
            if (e.kind == 'k') {
                // Both contributions have only a row as destination. The
                // opposite coil is an input and must not affect the sort.
                rhs.add(e.p, 0, i, Stamp::value);
                rhs.add(e.q, 0, i, Stamp::value);
            }
        }
        rhs.prepare();
        sums.resize(matrix.size());
        for (auto& b : buffers) b.resize(c.size);
        if (c.size <= dense_rows) dense.assign(c.size, Vector(c.size));
        else if (c.mode == "ac" || c.mode == "noise") complex.emplace(c.size, [](auto) {});
        else real.emplace(c.size, [](auto) {});
        auto reserve = [&](auto& a) {
            a.rows.reserve(matrix.size());
            a.values.reserve(matrix.size());
        };
        if (real) reserve(*real);
        if (complex) reserve(*complex);
    }
    std::size_t bytes() const {
        auto storage = [](const auto& a) {
            return (a.offsets.capacity()+a.rows.capacity())*sizeof(std::size_t) +
                   a.values.capacity()*sizeof(a.values.front());
        };
        return matrix.bytes()+rhs.bytes()+values.capacity()*sizeof(double) +
               (sums.capacity()+2*buffers[0].capacity()+dense.size()*dense.size())*sizeof(Complex) +
               (real ? storage(*real) : 0) + (complex ? storage(*complex) : 0);
    }

    void assemble(const Circuit& c, Complex s) {
        matrix.run(pool, [&](std::size_t i, std::span<const Gather::Term> group) {
            Complex sum{};
            for (const auto& t : group) {
                if (!t.row) sum = 1;
                else {
                    const auto y = coefficient(c.parts[t.part].kind, values[t.part], s, t.op);
                    if (c.size <= dense_rows || y != Complex{}) sum += y;
                }
            }
            sums[i] = sum;
            const auto& dest = group.front();
            if (!dense.empty()) {
                if (c.mode == "noise") dense[dest.col][dest.row] = sum;
                else dense[dest.row][dest.col] = sum;
            }
        });
    }

    template<class T>
    void scatter(SpiceCsc<T>& a, std::size_t n) const {
        // Compact after cancellation. LU checks every offset and row even
        // when the new matrix has the same number of nonzero entries.
        a.offsets.assign(n+1, 0);
        a.rows.clear();
        a.values.clear();
        for (std::size_t i = 0; i < sums.size(); ++i) {
            if (sums[i] == Complex{}) continue;
            const auto& t = matrix.terms[matrix.starts[i]];
            ++a.offsets[t.col+1];
            a.rows.push_back(t.row);
            if constexpr (std::is_same_v<T, double>) a.values.push_back(sums[i].real());
            else a.values.push_back(sums[i]);
        }
        for (std::size_t i = 0; i < n; ++i) a.offsets[i+1] += a.offsets[i];
    }

    void excite(const Circuit& c, Vector& b, double x, const Vector& previous, double dt) {
        std::fill(b.begin(), b.end(), Complex{});
        if (c.mode == "noise") return;
        rhs.run(pool, [&](std::size_t, std::span<const Gather::Term> group) {
            Complex sum{};
            for (const auto& t : group) {
                const auto& e = c.parts[t.part];
                const auto value = values[t.part];
                if (e.kind == 'v' || e.kind == 'i') {
                    double drive = c.mode == "ac" ? e.ac : value;
                    if (c.mode == "dc" && e.name == c.source) drive = x;
                    if (dt && !e.pulse.empty()) drive = pulse(e.pulse, x);
                    if (e.kind == 'v') sum = drive;
                    else if (t.op == Stamp::value) sum -= drive;
                    else sum += drive;
                } else if (dt && e.kind == 'c') {
                    const auto history = (previous[e.a]-previous[e.b])*(value/dt);
                    if (t.op == Stamp::value) sum += history;
                    else sum -= history;
                } else if (dt) {
                    const auto coil = e.kind != 'k' ? e.branch : t.row == e.p ? e.q : e.p;
                    sum -= previous[coil]*(value/dt);
                }
            }
            b[group.front().row] = sum;
        });
    }
};

template<class T>
struct SparseCircuit {
    std::optional<SpiceCsc<T>> matrix;

    Vector solve(const Circuit& c, Complex s, bool restamp, const Vector& b, std::size_t sample,
                 auto& lu, StampPlan* plan = nullptr) {
        auto scalar = [](Complex z) -> T {
            if constexpr (std::is_same_v<T, double>) return z.real();
            else return z;
        };
        auto* active = &matrix;
        if (plan) {
            if constexpr (std::is_same_v<T, double>) active = &plan->real;
            else active = &plan->complex;
            if (restamp) plan->scatter(**active, c.size);
        } else if (restamp) {
            matrix.emplace(c.size, [&](auto add) {
                add(0, 0, 1);
                stamp_parts(c, s, [&](std::size_t r, std::size_t j, Complex value) {
                    if (r) add(r, j, scalar(value));
                });
            });
        }
        std::vector<T> rhs(b.size());
        std::transform(b.begin(), b.end(), rhs.begin(), scalar);
        const auto x = lu(**active, std::move(rhs), sample, c.voltage_rows, c.mode == "noise");
        return Vector(x.begin(), x.end());
    }
};

struct DenseCircuit {
    Matrix fresh;
    std::optional<Factors> factors;

    Vector solve(const Circuit& c, Complex s, bool restamp, Vector& b, const Vector& previous,
                 double x, std::size_t i, Stats& stats, StampPlan* plan) {
        auto& a = plan ? plan->dense : fresh;
        if (restamp) {
            if (!plan) a = stamp(c, s);
            if (!plan && c.mode == "noise")
                for (std::size_t r = 0; r < a.size(); ++r)
                    for (std::size_t j = 0; j < r; ++j) std::swap(a[r][j], a[j][r]);
            if (c.buffers.empty()) {
                factors.emplace(a);
                ++stats.factors;
            }
        }
        auto solution = c.buffers.empty() ? factors->solve(b) : solve_buffers(c, a, b, previous, x, i, stats);
        for (std::size_t r = 0; r < c.size; ++r) {
            Complex delta = -b[r];
            double scale = std::abs(b[r]);
            for (std::size_t j = 0; j < c.size; ++j) {
                const auto term = a[r][j]*solution[j];
                delta += term;
                scale += std::abs(term);
            }
            const double absolute = c.voltage_rows.contains(r) ? 1e-9 : 1e-12;
            const double error = std::abs(delta)/(absolute+1e-6*scale);
            require(error <= 1, "SPICE did not converge at sample " + std::to_string(i) +
                    ", row " + std::to_string(r));
            stats.worst = std::max(stats.worst, error);
        }
        return solution;
    }
};

void native_steps(const Circuit& c, SpiceResult& result, auto solve, StampPlan* plan = nullptr) {
    Vector previous;
    double last_dt = 0;
    const bool noise = c.mode == "noise";
    const bool frequency = noise || c.mode == "ac";
    const std::span<const double> values = plan ? std::span<const double>(plan->values) : std::span<const double>{};
    for (std::size_t i = 0; i < result.axis.size(); ++i) {
        const double x = result.axis[i];
        double dt = 0;
        if (i && c.mode == "tran")
            dt = x == c.stop && x < static_cast<double>(i)*c.step ? x-result.axis[i-1] : c.step;
        const bool restamp = !i || frequency || dt != last_dt;
        const Complex s = frequency ? Complex(0, 2*pi*x) : Complex(dt ? 1/dt : 0);
        last_dt = dt;
        Vector fresh;
        auto& b = plan ? plan->buffers[i%2] : fresh;
        if (plan) {
            if (restamp) plan->assemble(c, s);
            plan->excite(c, b, x, previous, dt);
        } else b = noise ? Vector(c.size) : excitation(c, x, previous, dt);
        if (noise) b[c.nodes.at(c.probes.front())] = 1;
        previous = solve(s, restamp, b, previous, x, i);
        for (auto& probe : result.probes)
            probe.samples.push_back(noise ? noise_density(c, previous, values) : previous[c.nodes.at(probe.node)]);
    }
}

template<class T>
void sparse_steps(const Circuit& c, SpiceResult& result, auto solve, detail::CircuitTrial* trial = nullptr,
                  StampPlan* plan = nullptr) {
    SparseCircuit<T> circuit;
    native_steps(c, result, [&](Complex s, bool restamp, Vector& b, const Vector&, double, std::size_t i) {
        if (trial) trial->assemble(restamp);
        return circuit.solve(c, s, restamp, b, i, solve, plan);
    }, plan);
}

template<class T>
SpiceSparseStats portable_steps(const Circuit& c, SpiceResult& result, detail::CircuitTrial* trial = nullptr,
                                StampPlan* plan = nullptr) {
    SpiceSparseLU<T> lu;
    if (trial) lu.enable_phase_timing();
    sparse_steps<T>(c, result, [&](const auto&... args) { return lu.solve(args...); }, trial, plan);
    return lu.stats();
}

void native(const Circuit& c, SpiceResult& result, Stats& stats, StampPlan* plan = nullptr) {
    if (c.size > dense_rows) {
        stats.solver = "sparse-lu";
        stats.sparse = c.mode == "noise" || c.mode == "ac" ? portable_steps<Complex>(c, result, nullptr, plan)
                                                            : portable_steps<double>(c, result, nullptr, plan);
        stats.factors = stats.sparse.factorizations;
        stats.worst = stats.sparse.worst;
    } else {
        DenseCircuit dense;
        native_steps(c, result, [&](Complex s, bool restamp, Vector& b, const Vector& previous,
                                    double x, std::size_t i) {
            return dense.solve(c, s, restamp, b, previous, x, i, stats, plan);
        }, plan);
    }
}

// Emit only numeric node and device IDs. User text cannot add control commands.
std::string external_node(std::size_t i) {
    return i ? "n" + std::to_string(i) : std::string("0");
}

std::string external_id(const Circuit& c, const Element& e) {
    return std::string(1, e.kind) + std::to_string(e.branch ? e.branch : c.devices.at(e.name));
}

void element_cards(std::ostream& out, const Circuit& c) {
    const auto node = external_node;
    const auto id = [&](const Element& e) { return external_id(c, e); };
    std::map<std::size_t, double> coils;
    std::map<std::string, std::size_t> models;
    for (const auto& [name, params] : c.diodes) {
        const auto index = models.size();
        models.emplace(name, index);
        out << ".model dm" << index << " d(is=" << params.first << " n=" << params.second << ")\n";
    }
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
            if (c.mode == "disto" && e.name == c.source) out << " distof1 " << c.amplitude << " 0";
            if (!e.pulse.empty()) {
                out << " pulse(";
                for (double v : e.pulse) out << v << ' ';
                out << ')';
            }
        } else if (e.kind == 'd') out << "dm" << models.at(e.diode);
        else out << e.value;
        out << '\n';
    }
}

std::string ng_deck(const Circuit& c) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << "* HyperRoute\n.option "
        << (c.mode == "noise" || c.optional_analysis() ? "sparse" : "klu")
        << " reltol=1e-6 abstol=1e-12 vntol=1e-9 method=gear maxord=1 temp=27 filetype=ascii\n"
        << ".control\nversion\n.endc\n";
    const auto node = external_node;
    const auto id = [&](const Element& e) { return external_id(c, e); };
    element_cards(out, c);
    if (c.mode == "sp") {
        for (std::size_t i = 0; i < c.ports.size(); ++i) {
            const auto& p = c.ports[i];
            out << "vp" << i+1 << ' ' << node(c.nodes.at(p.positive)) << " 0 dc 0 ac 1 portnum "
                << i+1 << " z0 " << p.ohms << '\n';
        }
    } else if (c.mode != "noise" && c.mode != "pz") {
        out << ".save";
        for (const auto& name : c.probes) out << " v(" << node(c.nodes.at(name)) << ')';
        out << '\n';
    }
    out << '.' << c.mode;
    if (c.mode == "pz") {
        for (const auto& p : c.ports)
            out << ' ' << node(c.nodes.at(p.positive)) << ' ' << node(c.nodes.at(p.negative));
        out << ' ' << c.transfer << ' ' << c.roots;
    }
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

// The first column of a pole-zero plot is a complex root, not a frequency.
// Distortion produces two plots. Check both names and both frequency grids.
void network_plot(std::istream& raw, const Circuit& c, SpiceResult& result, const std::string& plot,
                  const std::map<std::string, std::size_t>& columns, std::size_t rows) {
    const bool pz = c.mode == "pz";
    const std::string bad = "Invalid or incomplete ngspice plot: " + plot;
    require(rows == result.axis.size() && (pz || (columns.contains("frequency") && columns.at("frequency") == 0)), bad);
    Words keys;
    if (pz) {
        require(plot == "Pole-Zero Analysis", bad);
        for (const std::string type : {"pole", "zero"}) {
            if ((type == "pole" && c.roots == "zer") || (type == "zero" && c.roots == "pol")) continue;
            for (std::size_t i = 1; ; ++i) {
                const auto name = type + "(" + std::to_string(i) + ")";
                const auto key = "v(" + name + ")";
                if (!columns.contains(key)) break;
                result.probes.push_back({name, {}, {}});
                keys.push_back(key);
            }
        }
        require(keys.size() == columns.size(), bad);
    } else if (c.mode == "sp") {
        require(plot == "SP Analysis", bad);
        for (const std::string i : {"1", "2"}) {
            for (const std::string j : {"1", "2"}) {
                result.probes.push_back({"S" + i + j, {}, {}});
                keys.push_back("v(S_" + i + "_" + j + ")");
            }
        }
    } else {
        for (const auto& name : c.probes) keys.push_back("v(n" + std::to_string(c.nodes.at(name)) + ")");
    }
    std::vector<SpiceProbe*> targets(columns.size());
    for (std::size_t i = 0; i < keys.size(); ++i) {
        require(columns.contains(keys[i]), "Missing ngspice vector: " + keys[i]);
        targets[columns.at(keys[i])] = &result.probes.at(i);
    }
    const bool keep = c.mode != "disto" || plot.starts_with("DISTORTION - " + c.harmonic);
    for (std::size_t i = 0; i < rows; ++i) {
        std::size_t index{};
        require((raw >> index) && index == i, bad);
        for (std::size_t j = 0; j < targets.size(); ++j) {
            std::string token;
            require(static_cast<bool>(raw >> token), bad);
            const auto comma = token.find(',');
            if (!pz && !j) {
                const double frequency = number(token.substr(0, comma));
                require(frequency > 0 && std::abs(frequency/result.axis[i]-1) < 1e-8, bad);
            } else if (targets[j]) {
                // Unused Y and Z columns can be singular for a valid S matrix.
                require(comma != std::string::npos, bad);
                const Complex value(number(token.substr(0, comma)), number(token.substr(comma+1)));
                require(std::isfinite(std::abs(value)), bad);
                if (keep) targets[j]->samples.push_back(value);
            }
        }
    }
}

void reserve_samples(SpiceResult& result, std::size_t rows) {
    require(result.probes.size() <= 8000000/rows, "SPICE sweep exceeds eight million probe samples");
    for (auto& probe : result.probes) probe.samples.reserve(rows);
}

void read_plot(std::istream& raw, const Circuit& c, SpiceResult& result, const std::string& log,
               int harmonic = 0) {
    std::size_t cols = 0, rows = 0;
    std::string plot;
    for (std::string line; std::getline(raw, line);) {
        if (line.ends_with('\r')) line.pop_back();
        if (line.starts_with("Plotname: ")) plot = line.substr(10);
        if (line.starts_with("No. Variables:")) cols = std::stoul(line.substr(14));
        if (line.starts_with("No. Points:")) rows = std::stoul(line.substr(11));
        if (line.starts_with("Variables:")) break;
    }
    if (harmonic) require(plot == (harmonic == 2 ? "DISTORTION - 2nd harmonic" : "DISTORTION - 3rd harmonic"),
                          "Missing distortion harmonic " + std::to_string(harmonic));
    const auto max_cols = c.optional_analysis() ? 2*c.size+24 : c.size+3;
    require(cols && rows && rows <= (c.mode == "tran" ? max_transient_points : 1000000) && cols <= max_cols, "Invalid ngspice result size\n" + log);
    std::map<std::string, std::size_t> columns;
    for (std::size_t i = 0; i < cols; ++i) {
        std::string line, name;
        std::getline(raw, line);
        std::istringstream fields(line);
        std::size_t index{};
        require((fields >> index >> name) && index == i, log);
        const bool fresh = columns.emplace(name, i).second;
        require(fresh || !c.optional_analysis(), "Duplicate ngspice vector: " + name);
    }
    std::string label;
    require((raw >> label) && label == "Values:", log);
    if (c.optional_analysis()) return network_plot(raw, c, result, plot, columns, rows);
    reserve_samples(result, rows);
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

void run_ngspice(const Circuit& c, SpiceResult& result, Stats& stats, bool isolated = false) {
    Workspace temp;
    std::ofstream input(temp.dir/"deck");
    input << ng_deck(c);
    input.close();
    require(input.good(), "Cannot write the ngspice deck");
    const bool ok = isolated ? detail::run_isolated_ngspice(temp.dir) : launch(temp.dir);
    const auto log = read_file((temp.dir/"log").string());
    const auto version = log.find("ngspice-");
    const auto diagnostic = lower(log);
    // KLU can write an invalid row and return success after a factor error.
    require(ok && version != std::string::npos && diagnostic.find("error:") == std::string::npos &&
            diagnostic.find("error (") == std::string::npos && diagnostic.find("fatal error") == std::string::npos &&
            diagnostic.find("aborted") == std::string::npos && diagnostic.find("singular matrix") == std::string::npos &&
            diagnostic.find("failed") == std::string::npos, log);
    const auto name = log.substr(version, log.find_first_of(" \r\n", version)-version);
    require(name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-_") == std::string::npos, log);
    stats.version = name;
    if (c.optional_analysis())
        require(diagnostic.find("warning") == std::string::npos && diagnostic.find("converg") == std::string::npos, log);
    stats.solver = c.mode == "noise" || c.optional_analysis() ? "sparse" : "klu";
    require(diagnostic.find("using " + stats.solver) != std::string::npos, log);
    std::ifstream raw(temp.dir/"raw");
    raw.imbue(std::locale::classic());
    if (c.mode == "disto") {
        read_plot(raw, c, result, log, 2);
        read_plot(raw, c, result, log, 3);
    } else read_plot(raw, c, result, log);
    if (c.optional_analysis()) {
        raw >> std::ws;
        require(raw.eof(), "Unexpected extra ngspice data");
    }
}

// Exercise only the requested analysis on a separate, known circuit. The
// presence of an ngspice executable does not imply support for all three.
void ngspice(const Circuit& c, SpiceResult& result, Stats& stats) {
    if (!c.optional_analysis()) return run_ngspice(c, result, stats);
    const char* check = c.mode == "sp" ?
        "R1 a b 50\n.port 1 a 0 50\n.port 2 b 0 50\n.sp lin 3 1k 2k Hz" :
        c.mode == "pz" ?
        "R1 a b 1k\nR2 a 0 1meg\nC1 b 0 1u\n.pz a 0 b 0 vol pz rad/s" :
        "V1 a 0 .6\nR1 a b 1k\nD1 b 0 dm\n.model dm d(is=1e-14 n=1)\n.probe b\n.disto dec 1 1k 10k Hz V1 10m 2";
    SpiceOptions local;
    local.engine = "ngspice";
    const auto test = compile(spice_arena_loader(check), local);
    SpiceResult trial;
    trial.axis = grid(test);
    for (const auto& name : test.probes) trial.probes.push_back({name, {}, {}});
    stats.status = "unavailable";
    stats.version = "unknown";
    stats.solver = "sparse";
    try {
        run_ngspice(test, trial, stats);
        stats.status = "failed";
        run_ngspice(c, result, stats);
        stats.status = "converged";
    } catch (const std::exception& e) {
        result.passed = false;
        result.axis.clear();
        result.probes.clear();
        result.diagnostic = "ngspice ." + c.mode + " " + stats.status + ". " + e.what();
    }
}

void measure(const Circuit& c, const std::vector<double>& axis, SpiceProbe& probe) {
    auto& m = probe.metrics;
    const auto& y = probe.samples;
    if (c.mode == "op" || c.mode == "dc") {
        m["dc_voltage"] = y.back().real();
    } else if (c.mode == "noise") {
        m["spot_noise"] = y.front().real();
        m["rms_noise"] = SpiceWaveform(axis, y).rms_noise();
    } else if (c.mode == "tran") {
        std::vector<double> volts;
        volts.reserve(y.size());
        for (auto v : y) volts.push_back(v.real());
        const SpiceWaveform wave(axis, volts);
        const auto [low, high] = std::minmax_element(volts.begin(), volts.end());
        const double first = volts.front(), final = volts.back();
        m["final_voltage"] = final;
        m["ripple"] = wave.ripple();
        m["overshoot"] = wave.overshoot();
        m["undershoot"] = std::min(first, final)-*low;
        m["crosstalk_peak"] = std::max(std::abs(*low-first), std::abs(*high-first));
        m["settling_time"] = wave.settling_time(final, 0.02*std::abs(final-first)).value();
    } else {
        const SpiceWaveform wave(axis, y, c.sweep == "dec");
        m["gain"] = std::abs(y.front());
        m["phase_deg"] = std::arg(y.front())*180/pi;
        if (auto hz = wave.bandwidth()) m["bandwidth"] = *hz;
        if (auto degrees = wave.phase_margin()) m["phase_margin"] = *degrees;
    }
    for (const auto& [key, value] : m) require(std::isfinite(value), "Non-finite metric: " + key);
}

// Select whole rows. Every plotted trace contributes its extrema to the same
// axis, so a spike on one channel never shifts another channel in time.
}  // namespace
std::vector<std::size_t> spice_plot_rows(const SpiceResult& result, std::size_t limit, bool phasors) {
    const auto n = result.axis.size();
    if (n <= limit) return {};
    for (const auto& probe : result.probes) require(probe.samples.size() == n, "Incomplete SPICE plot");
    const auto per_bin = result.probes.size() * (phasors ? 4u : 2u);
    require(per_bin && limit >= per_bin, "Increase --spice-max-points to fit all probe extrema");
    const bool endpoints = limit >= per_bin+2;
    const auto bins = (limit - (endpoints ? 2 : 0))/per_bin;
    std::vector<std::size_t> keep;
    keep.reserve(limit);
    if (endpoints) keep.push_back(0);
    for (std::size_t bin = 0; bin < bins; ++bin) {
        const auto begin = bin*n/bins, end = (bin+1)*n/bins;
        const auto start = keep.size();
        for (const auto& probe : result.probes) {
            const auto select = [&](auto ordinate) {
                const auto& y = probe.samples;
                const auto [lo, hi] = std::minmax_element(y.begin()+begin, y.begin()+end,
                    [&](Complex a, Complex b) { return ordinate(a) < ordinate(b); });
                keep.push_back(static_cast<std::size_t>(lo-y.begin()));
                keep.push_back(static_cast<std::size_t>(hi-y.begin()));
            };
            if (phasors) {
                select([](Complex v) { return std::abs(v); });
                select([](Complex v) { return std::arg(v); });
            } else select([](Complex v) { return v.real(); });
        }
        std::sort(keep.begin()+start, keep.end());
    }
    if (endpoints) keep.push_back(n-1);
    keep.erase(std::unique(keep.begin(), keep.end()), keep.end());
    return keep;
}

namespace {
void decimate(SpiceResult& result, std::size_t limit, bool phasors) {
    const auto keep = spice_plot_rows(result, limit, phasors);
    if (keep.empty()) return;
    const auto reduce = [&](auto& data) {
        for (std::size_t i = 0; i < keep.size(); ++i) data[i] = data[keep[i]];
        data.resize(keep.size());
        data.shrink_to_fit();
    };
    reduce(result.axis);
    for (auto& probe : result.probes) reduce(probe.samples);
}

// IEC 60063 preferred numbers. Use decimal conversion once, as for a deck
// literal, so inclusive bounds do not depend on repeated decade scaling.
std::vector<double> standard_values(const std::string& series, double low, double high) {
    constexpr int e24[] = {10,11,12,13,15,16,18,20,22,24,27,30,33,36,39,43,47,51,56,62,68,75,82,91};
    constexpr int e96[] = {
        100,102,105,107,110,113,115,118,121,124,127,130,133,137,140,143,
        147,150,154,158,162,165,169,174,178,182,187,191,196,200,205,210,
        215,221,226,232,237,243,249,255,261,267,274,280,287,294,301,309,
        316,324,332,340,348,357,365,374,383,392,402,412,422,432,442,453,
        464,475,487,499,511,523,536,549,562,576,590,604,619,634,649,665,
        681,698,715,732,750,768,787,806,825,845,866,887,909,931,953,976};
    require(series == "e12" || series == "e24" || series == "e96", "Select E12, E24 or E96");
    require(low >= 1e-18 && low <= high && high <= 1e15, "Invalid tuning range");
    const auto codes = series == "e96" ? std::span<const int>(e96) : std::span<const int>(e24);
    std::vector<double> values;
    for (int decade = -18; decade <= 15; ++decade) {
        const auto exponent = std::to_string(decade - (series == "e96" ? 2 : 1));
        for (std::size_t i = 0; i < codes.size(); i += series == "e12" ? 2 : 1) {
            const double value = number(std::to_string(codes[i]) + "e" + exponent);
            if (value >= low && value <= high) values.push_back(value);
        }
    }
    require(!values.empty() && values.size() <= 256, "Select a range with 1 to 256 standard values");
    return values;
}

TransientRecord make_record(const Circuit& c, const DeckArena& deck, const SpiceOptions& options,
                            const Stats& stats, const SpiceResult& raw, const Words& port_header,
                            const std::map<std::string, std::string>& changes = {});

SpiceResult solve_samples(const Circuit& circuit, const SpiceOptions& options, Stats& stats,
                          StampPlan* plan = nullptr, bool isolated = false) {
    SpiceResult result;
    result.axis = grid(circuit);
    for (const auto& node : circuit.probes) result.probes.push_back({node, {}, {}});
    if (options.engine == "native") {
        reserve_samples(result, result.axis.size());
        native(circuit, result, stats, plan);
    } else if (options.engine == "xyce") {
        reserve_samples(result, result.axis.size());
        detail::ExternalSpiceDeck input;
        input.mode = circuit.mode;
        input.sweep = circuit.sweep;
        input.start = circuit.start;
        input.stop = circuit.stop;
        input.step = circuit.step;
        if (input.mode == "dc")
            input.source = external_id(circuit, circuit.parts.at(circuit.devices.at(circuit.source)));
        for (const auto& name : circuit.probes) input.nodes.push_back(circuit.nodes.at(name));
        for (const auto& e : circuit.parts) require(!e.white, "xyce does not support WHITE noise");
        std::ostringstream cards;
        cards.imbue(std::locale::classic());
        cards << std::setprecision(17);
        element_cards(cards, circuit);
        input.elements = cards.str();
        const auto report = detail::run_xyce(input, result);
        stats.version = report.version;
        stats.solver = "xyce";
        stats.external = report.metadata;
        stats.convergence = report.convergence;
    } else if (isolated) run_ngspice(circuit, result, stats, true);
    else ngspice(circuit, result, stats);
    stats.accepted = result.axis.size();
    return result;
}

SpiceResult solve_circuit(const Circuit& circuit, const SpiceOptions& options, Stats& stats,
                          StampPlan* plan = nullptr, const DeckArena* deck = nullptr,
                          const Words* port_header = nullptr) {
    auto result = solve_samples(circuit, options, stats, plan);
    if (options.engine == "xyce") {
        stats.external += detail::xyce_comparisons([&](const std::string& engine) {
            SpiceOptions ref = options;
            ref.engine = engine;
            Stats other;
            const auto raw = solve_samples(circuit, ref, other, nullptr, true);
            return circuit.mode == "tran" ?
                detail::transient_deltas(make_record(circuit, *deck, ref, other, raw, *port_header),
                                         make_record(circuit, *deck, options, stats, result, *port_header)) :
                detail::sweep_deltas(raw, result);
        });
    }
    if (!circuit.optional_analysis())
        for (auto& probe : result.probes) measure(circuit, result.axis, probe);
    decimate(result, options.max_points, circuit.mode == "ac" || circuit.optional_analysis());
    return result;
}

SpiceResult tune(Circuit& circuit, const SpiceOptions& options, Stats& stats) {
    std::istringstream input(lower(options.tune));
    Words fields;
    for (std::string field; std::getline(input, field, ',');) fields.push_back(field);
    require(fields.size() == 7 && !options.tune.ends_with(',') && !circuit.optional_analysis(),
            "Use ref,series,min,max,metric,node,target with .op, .dc, .ac, .tran or .noise");
    const auto& ref = fields[0];
    require(circuit.devices.contains(ref) && ref.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_+-./:") ==
            std::string::npos, "Unknown or invalid tuning component");
    auto& part = circuit.parts[circuit.devices.at(ref)];
    require(part.kind == 'r' || part.kind == 'c' || part.kind == 'l', "Tune only R, C or L");
    for (const auto& other : circuit.parts)
        require(other.kind != 'k' || (other.p != part.branch && other.q != part.branch),
                "Cannot tune a coupled inductor");
    const auto candidates = standard_values(fields[1], number(fields[2]), number(fields[3]));
    const auto target = number(fields[6]);
    SpiceResult best;
    double error = 0, selected = 0;
    std::optional<StampPlan> plan;
    if (options.engine == "native" && circuit.buffers.empty()) plan.emplace(circuit, 1);
    for (double value : candidates) {
        if (plan) plan->values[circuit.devices.at(ref)] = value;
        else part.value = value;
        Stats trial;
        auto result = solve_circuit(circuit, options, trial, plan ? &*plan : nullptr);
        const auto& probes = result.probes;
        const auto it = std::find_if(probes.begin(), probes.end(), [&](const auto& p) { return p.node == fields[5]; });
        require(it != probes.end(), "Missing tuning probe");
        if (!it->metrics.contains(fields[4])) continue;  // A corner can lie outside the sweep.
        const double distance = std::abs(it->metrics.at(fields[4])-target);
        require(std::isfinite(distance), "Tuning error exceeds the numeric range");
        if (selected == 0 || distance < error) {
            error = distance;
            selected = value;
            stats = trial;
            best = std::move(result);
        }
    }
    require(selected > 0, "No standard value produced the requested metric");
    part.value = selected;
    std::ostringstream record;
    record.imbue(std::locale::classic());
    record << std::setprecision(17) << ",\"tuning\":{\"component\":" << std::quoted(ref)
           << ",\"series\":" << std::quoted(fields[1]) << ",\"metric\":" << std::quoted(fields[4])
           << ",\"node\":" << std::quoted(fields[5]) << ",\"target\":" << target
           << ",\"candidates\":" << candidates.size() << ",\"value\":" << selected
           << ",\"absolute_error\":" << error << '}';
    stats.tuning = record.str();
    return best;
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

double assertion_value(const SpiceResult& result, const Limit& limit) {
    const auto it = std::find_if(result.probes.begin(), result.probes.end(),
                                 [&](const SpiceProbe& p) { return p.node == limit.node; });
    require(it != result.probes.end() && it->metrics.contains(limit.metric) && limit.low <= limit.high,
            "Invalid or unavailable SPICE assertion: " + limit.metric + " " + limit.node);
    return it->metrics.at(limit.metric);
}

void reports(const Circuit& c, const SpiceOptions& options, std::string_view deck,
             const Stats& stats, SpiceResult& result) {
    std::ostringstream json, html;
    json.imbue(std::locale::classic());
    html.imbue(std::locale::classic());
    const bool native_engine = options.engine == "native";
    const bool ac = c.mode == "ac", noise = c.mode == "noise";
    const std::string units = c.mode == "pz" ? "solution, rad/s" : c.mode == "sp" ? "Hz, ratio" :
                              ac || c.mode == "disto" ? "Hz, V" : noise ? "Hz, V/sqrt(Hz)" : c.mode == "tran" ? "s, V" :
                              c.source.starts_with('i') ? "A, V" : "V, V";
    std::ostringstream metadata;
    metadata.imbue(std::locale::classic());
    metadata << std::setprecision(12) << "\"engine\":\"" << options.engine << "\",\"version\":\""
             << stats.version << "\",\"solver\":\"" << stats.solver << "\",\"analysis\":\"" << c.mode
             << "\",\"options\":{\"reltol\":1e-6,\"abstol\":1e-12,";
    if (options.engine != "xyce") metadata << "\"vntol\":1e-9,";
    metadata << "\"temperature_c\":27";
    if (options.engine != "xyce" || c.mode == "tran")
        metadata << ",\"method\":\"" << (native_engine ? "backward-euler" : "gear-1") << '"';
    metadata << "},\"input_sha256\":{\"deck\":\"" << input_sha256(deck) << '"';
    if (options.schematic) metadata << ",\"schematic\":\"" << options.schematic->root_sha256 << '"';
    if (!options.pex.empty()) metadata << ",\"pex\":\"" << input_sha256(options.pex) << '"';
    metadata << ",\"sheets\":[";
    for (std::size_t i = 0; i < options.sheet_hashes.size(); ++i)
        metadata << (i ? "," : "") << std::quoted(options.sheet_hashes[i]);
    metadata << "]}" << stats.tuning << stats.external;
    if (c.optional_analysis()) {
        metadata << std::setprecision(17) << ",\"frequency_unit\":\"" << (c.mode == "pz" ? "rad/s" : "Hz") << '"';
        if (c.mode == "disto") {
            const auto& drive = c.parts[c.devices.at(c.source)];
            metadata << ",\"excitation\":{\"source\":" << std::quoted(c.source) << ",\"amplitude\":" << c.amplitude
                     << ",\"unit\":\"" << (drive.kind == 'v' ? "V" : "A") << "\",\"phase_deg\":0,\"dc\":"
                     << drive.value << "},\"harmonic_order\":" << c.harmonic;
        } else {
            metadata << ",\"ports\":[";
            for (std::size_t i = 0; i < c.ports.size(); ++i) {
                const auto& p = c.ports[i];
                metadata << (i ? "," : "") << "{\"order\":" << i+1 << ",\"positive\":" << std::quoted(p.positive)
                         << ",\"negative\":" << std::quoted(p.negative);
                if (c.mode == "sp") metadata << ",\"reference_ohms\":" << p.ohms;
                metadata << '}';
            }
            metadata << ']';
            if (c.mode == "pz") metadata << ",\"transfer\":" << std::quoted(c.transfer) << ",\"roots\":" << std::quoted(c.roots);
        }
        metadata << ",\"status\":" << std::quoted(stats.status);
    }
    metadata << ",\"convergence\":{\"accepted_points\":" << stats.accepted << ",\"reported_points\":"
             << result.axis.size() << ",\"failures\":"
             << (stats.status == "unavailable" ? "null" : stats.status == "failed" ? "1" : "0");
    metadata << stats.convergence;
    if (native_engine) metadata << ",\"factorizations\":" << stats.factors << ",\"max_scaled_residual\":" << stats.worst;
    if (stats.sparse.analyses)
        metadata << ",\"nonzeros\":" << stats.sparse.nonzeros << ",\"fill\":" << stats.sparse.fill
                 << ",\"symbolic_analyses\":" << stats.sparse.analyses << ",\"solves\":" << stats.sparse.solves
                 << ",\"retries\":" << stats.sparse.retries;
    metadata << '}';
    if (!c.buffers.empty()) metadata << ibis::metadata(options.ibis, c.buffers);
    json << std::setprecision(17) << "{\"schema_version\":1," << metadata.str() << ",\"units\":\""
         << units << "\",\"axis\":[";
    html << std::setprecision(12) << "<!doctype html><meta charset=\"utf-8\"><title>SPICE analysis</title>"
         << "<style>body{max-width:54rem;margin:auto;font:16px system-ui;color:#172e42}"
         << "pre{white-space:pre-wrap;overflow-wrap:anywhere}svg{width:100%;background:#eef6fa}</style>"
         << "<h1>SPICE ." << c.mode << "</h1><p>" << units << "</p><pre>" << metadata.str() << "</pre>";
    for (std::size_t i = 0; i < result.axis.size(); ++i) json << (i ? "," : "") << result.axis[i];
    json << "],\"probes\":[";
    for (auto& probe : result.probes) {
        if (c.mode == "pz") {
            const auto root = probe.samples.front();
            html << "<p>" << probe.node << " = (" << root.real() << ", " << root.imag() << ") rad/s</p>";
        } else {
            plot(html, probe, result.axis, ac || noise || c.optional_analysis(), false);
            if (ac || c.optional_analysis()) plot(html, probe, result.axis, true, true);
        }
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
        const double value = assertion_value(result, limit);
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

void detail::run_spice_trial(CircuitTrial& trial, std::string_view deck, const SpiceOptions& options,
                             const AccelerateOptions* accelerate) {
    using Clock = std::chrono::steady_clock;
    const auto input = Clock::now();
    const auto arena = spice_arena_loader(deck);
    Words header;
    const auto c = compile(arena, options, &header);
    require(options.engine == "native" && options.tune.empty() && c.buffers.empty() && !c.optional_analysis(),
            "Expected a linear native circuit");
    const auto setup = Clock::now();
    trial.parse_seconds = std::chrono::duration<double>(setup-input).count();
    trial.bytes = deck.size() + options.pex.size() + options.ibis.size();
    trial.rows = c.size;
    trial.parts = c.parts.size();
    auto& wave = trial.wave;
    wave.axis = grid(c);
    for (const auto& node : c.probes) wave.probes.push_back({node, {}, {}});
    reserve_samples(wave, wave.axis.size());
    trial.plan(c.mode, c.step, c.stop);
    auto run = [&]<class T>() {
        if (!accelerate) {
            trial.portable = portable_steps<T>(c, wave, &trial);
            return;
        }
        auto config = *accelerate;
        config.planned_reuse = trial.planned_reuse;
        with_accelerate<T>(config, trial.stats, [&](const StepSolver<T>& solve) {
            sparse_steps<T>(c, wave, [&](const auto& a, auto rhs, auto sample, const auto& rows, bool transpose) {
                return solve({a, std::move(rhs), sample, rows, transpose});
            }, &trial);
        });
    };
    const auto start = Clock::now();
    trial.setup_seconds = std::chrono::duration<double>(start-setup).count();
    if (c.mode == "ac" || c.mode == "noise") run.operator()<Complex>();
    else run.operator()<double>();
    trial.seconds = std::chrono::duration<double>(Clock::now()-start).count();
    const auto output = Clock::now();
    for (auto& probe : wave.probes) measure(c, wave.axis, probe);
    Stats stats;
    stats.solver = accelerate ? "accelerate" : "sparse-lu";
    stats.sparse = trial.portable;
    stats.factors = accelerate ? trial.stats.factorizations : trial.portable.factorizations;
    stats.worst = accelerate ? trial.stats.worst : trial.portable.worst;
    stats.accepted = wave.axis.size();
    reports(c, options, deck, stats, wave);
    if (c.mode == "tran") trial.record = make_record(c, arena, options, stats, wave, header);
    trial.output_samples = wave.axis.size()*wave.probes.size();
    trial.output_seconds = std::chrono::duration<double>(Clock::now()-output).count();
}

SpiceWaveform::SpiceWaveform(std::span<const double> x, std::span<const double> y, bool log_x)
    : axis(x), real(y), log_axis(log_x) {
    validate(y.size());
}

SpiceWaveform::SpiceWaveform(std::span<const double> x, std::span<const Complex> y, bool log_x)
    : axis(x), samples(y), log_axis(log_x) {
    validate(y.size());
}

void SpiceWaveform::validate(std::size_t size) const {
    require(size && size == axis.size(), "Invalid waveform dimensions");
    for (std::size_t i = 0; i < size; ++i) {
        if (!std::isfinite(axis[i]) || (log_axis && axis[i] <= 0) || !std::isfinite(std::abs(value(i))) ||
            (i && (axis[i] == axis[i-1] || (axis[i] > axis[i-1]) != (axis.back() > axis.front()))))
            throw std::runtime_error("Expected finite samples on a strictly monotone SPICE axis");
    }
}

SpiceWaveform::Complex SpiceWaveform::value(std::size_t i) const {
    return real.empty() ? samples[i] : Complex(real[i]);
}

double SpiceWaveform::scalar(std::size_t i) const {
    return real.empty() ? std::abs(samples[i]) : real[i];
}

double SpiceWaveform::position(std::size_t i, double fraction) const {
    const double a = axis[i-1], b = axis[i];
    if (fraction == 1) return b;
    return log_axis ? std::exp(std::lerp(std::log(a), std::log(b), fraction)) : std::lerp(a, b, fraction);
}

SpiceWaveform::Complex SpiceWaveform::at(double x) const {
    const bool up = axis.back() >= axis.front();
    const auto it = std::lower_bound(axis.begin(), axis.end(), x,
                                     [up](double a, double b) { return up ? a < b : a > b; });
    require(it != axis.end() && (it != axis.begin() || *it == x), "Outside the SPICE axis");
    const auto i = static_cast<std::size_t>(it - axis.begin());
    if (*it == x) return value(i);
    const auto scale = [&](double v) { return log_axis ? std::log(v) : v; };
    const double a = scale(axis[i-1]), f = (scale(x)-a)/(scale(*it)-a);
    return value(i-1)*(1-f) + value(i)*f;
}

std::optional<double> SpiceWaveform::crossing(double level, SpiceEdge edge) const {
    require(std::isfinite(level), "Invalid crossing level");
    for (std::size_t i = 1; i < axis.size(); ++i) {
        const double a = scalar(i-1), b = scalar(i);
        if ((edge != SpiceEdge::fall && a < level && level <= b) ||
            (edge != SpiceEdge::rise && a > level && level >= b))
            return position(i, (level-a)/(b-a));
    }
    return {};
}

std::optional<double> SpiceWaveform::falling_gain(double level, bool margin) const {
    double phase = std::arg(value(0));
    for (std::size_t i = 1; i < axis.size(); ++i) {
        const double a = std::abs(value(i-1)), b = std::abs(value(i));
        const double delta = std::remainder(std::arg(value(i))-std::arg(value(i-1)), 2*pi);
        if (a > level && b <= level && level > 0) {
            // Interpolate in dB except at a zero, where log gain is undefined.
            const double f = b > 0 ? std::log(level/a)/std::log(b/a) : (a-level)/a;
            return margin ? 180+(phase+delta*f)*180/pi : position(i, f);
        }
        phase += delta;
    }
    return {};
}

std::optional<double> SpiceWaveform::bandwidth() const {
    // Half power is a drop of 10*log10(2) dB.
    return falling_gain(std::abs(value(0))/std::sqrt(2.), false);
}

std::optional<double> SpiceWaveform::phase_margin() const {
    return falling_gain(1, true);
}

double SpiceWaveform::ripple() const {
    double low = scalar(0), high = low;
    for (std::size_t i = 1; i < axis.size(); ++i) {
        low = std::min(low, scalar(i));
        high = std::max(high, scalar(i));
    }
    return high-low;
}

double SpiceWaveform::overshoot() const {
    double high = scalar(0);
    for (std::size_t i = 1; i < axis.size(); ++i) high = std::max(high, scalar(i));
    return high-std::max(scalar(0), scalar(axis.size()-1));
}

std::optional<double> SpiceWaveform::settling_time(double target, double tolerance) const {
    require(std::isfinite(target) && std::isfinite(tolerance) && tolerance >= 0, "Invalid settling band");
    for (std::size_t i = axis.size(); i-- > 0;) {
        if (std::abs(scalar(i)-target) <= tolerance) continue;
        if (i+1 == axis.size()) return {};
        return axis[i+1];
    }
    return axis.front();
}

double SpiceWaveform::rms_noise() const {
    double area = 0;
    for (std::size_t i = 1; i < axis.size(); ++i)
        area += std::abs(axis[i]-axis[i-1])*(std::norm(value(i))+std::norm(value(i-1)))/2;
    return std::sqrt(area);
}

SpicePulse simulate_spice_pulse(std::string_view deck, double v_min, double v_max) {
    const auto c = compile(spice_arena_loader(deck), {});
    require(c.mode == "tran" && c.probes.size() == 1 && c.size <= 128 && v_min < v_max,
            "The pulse needs one transient probe, ordered limits and at most 127 unknowns.");
    const Element* load = nullptr;
    for (const auto& e : c.parts) {
        if (e.pulse.empty()) continue;
        require(!load && e.kind == 'i' && e.pulse[0] == 0 && e.pulse[2] == 0 && e.pulse[6] >= c.stop,
                "Specify one current pulse from zero with no delay or repetition.");
        load = &e;
    }
    require(load != nullptr, "Missing current pulse.");
    const auto& p = load->pulse;
    const double release = p[3]+p[5]+p[4];
    require(release < c.stop && p[3] > 0 && p[4] > 0 && p[5] > 0, "Incomplete current pulse.");
    const double tail = c.stop-release;
    const auto probe = c.nodes.at(c.probes.front());
    auto dc = stamp(c, 0);
    for (std::size_t r = 1; r < c.size; ++r) dc[r][0] = 0;
    const double initial = Factors(std::move(dc)).solve(excitation(c, 0, {}, 0))[probe].real();
    // Only columns of D and the probe feed the next observation. The
    // imaginary part of G + jD gives D without a subtraction of nearly equal stamps.
    const auto dynamic = stamp(c, Complex(0, 1));
    std::vector<std::size_t> rows{probe};
    for (std::size_t j = 1; j < c.size; ++j)
        if (j != probe && std::any_of(dynamic.begin(), dynamic.end(),
            [j](const Vector& row) { return row[j].imag() != 0; })) rows.push_back(j);
    const auto n = rows.size();
    std::vector<double> previous;
    double prior_low = initial, prior_high = initial, prior_return = 0;
    bool prior_ok = false;
    for (int level = 0; level <= 12; ++level) {
        SpicePulse out{};
        out.minimum = out.maximum = initial;
        std::vector<double> values{initial}, state(n+2), next(n+2);
        double returned = 0, midpoint = 0;
        auto segment = [&](double duration, double from, double to, bool after) {
            const double count = std::ceil(duration/c.step)*(1 << level);
            const double points = count + static_cast<double>(values.size());
            require(count >= 1 && points <= 3000000 && points*static_cast<double>(n*n) <= 2e9,
                    "Pulse convergence not established within the sample or matrix work limit.");
            const double dt = duration/count;
            out.max_step_s = std::max(out.max_step_s, dt);
            const auto map = pulse_map(c, *load, dynamic, rows, dt);
            const double increment = (to-from)/count;
            for (std::size_t i = 0; i < static_cast<std::size_t>(count); ++i) {
                for (std::size_t r = 0; r < n; ++r) {
                    const auto& row = map[r];
                    double sum = row[n]*(from+static_cast<double>(i)*increment) + row[n+1]*increment;
                    for (std::size_t j = 0; j < n; ++j) sum += row[j]*state[j];
                    next[r] = sum;
                }
                next.swap(state);
                const double v = initial+state.front();
                if (!std::isfinite(v)) throw std::runtime_error("Non-finite pulse response.");
                out.minimum = std::min(out.minimum, v);
                out.maximum = std::max(out.maximum, v);
                if (after && (v < v_min || v > v_max)) returned = static_cast<double>(i+2)*dt;
                if (level && values.size()%2 == 0) {
                    const auto j = values.size()/2;
                    out.error_v = std::max(out.error_v, std::abs(previous[j]-v));
                    midpoint = std::max(midpoint, std::abs(values.back() - (v+values[values.size()-2])/2));
                }
                values.push_back(v);
            }
        };
        segment(p[3], 0, p[1], false);
        segment(p[5], p[1], p[1], false);
        segment(p[4], p[1], 0, false);
        if (values.back() < v_min || values.back() > v_max) returned = tail/(std::ceil(tail/c.step)*(1 << level));
        segment(tail, 0, 0, true);
        // Reject phase errors even when two grids happen to give similar peaks.
        const double scale = std::max(initial-out.minimum, out.maximum-initial);
        out.error_v = std::max({out.error_v, std::abs(prior_low-out.minimum), std::abs(prior_high-out.maximum)});
        const bool ok = level && out.error_v <= 1e-9+0.0025*scale;
        if (ok && prior_ok && midpoint <= 1e-9+0.005*scale) {
            out.guard_s = std::max(release, tail/2);
            if (std::max(returned, prior_return)+out.guard_s > tail)
                out.reason = "The voltage did not stay within limits for the full confirmation interval.";
            else if (std::abs(returned-prior_return) > 2*out.max_step_s)
                out.reason = "The final return time differs between the two finest grids.";
            else out.settling_s = returned;
            return out;
        }
        prior_ok = ok;
        prior_low = out.minimum;
        prior_high = out.maximum;
        prior_return = returned;
        previous.swap(values);
    }
    throw std::runtime_error("Pulse convergence not established after 12 refinements.");
}

namespace {
void check_spice_options(const SpiceOptions& options) {
    require(options.engine == "native" || options.engine == "ngspice" || options.engine == "xyce",
            "Expected native, ngspice or xyce");
    require(options.engine != "xyce" || options.tune.empty(), "xyce does not support tuning");
    const auto hash = [](const std::string& s) {
        require(s.size() == 64 && s.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos,
                "Invalid schematic SHA-256");
    };
    if (options.schematic) hash(options.schematic->root_sha256);
    for (const auto& digest : options.sheet_hashes) hash(digest);
    require(options.max_points >= 2, "Specify at least two SPICE points");
}
}  // namespace

SpiceResult simulate_spice(std::string_view deck, const SpiceOptions& options) {
    check_spice_options(options);
    if (options.engine == "xyce") detail::check_xyce_syntax(deck);
    const auto arena = spice_arena_loader(deck);
    Words header;
    auto circuit = compile(arena, options, &header);
    Stats stats;
    auto result = options.tune.empty() ? solve_circuit(circuit, options, stats, nullptr, &arena, &header)
                                       : tune(circuit, options, stats);
    reports(circuit, options, deck, stats, result);
    return result;
}

namespace {
TransientRecord make_record(const Circuit& c, const DeckArena& deck, const SpiceOptions& options,
                            const Stats& stats, const SpiceResult& raw, const Words& port_header,
                            const std::map<std::string, std::string>& changes) {
    TransientRecord run;
    run.requested.insert(c.probes.begin(), c.probes.end());
    run.start_s = c.start;
    run.stop_s = c.stop;
    run.step_s = c.step;
    run.engine = options.engine;
    run.start_procedure = "dc_operating_point";
    run.initial_state = "equilibrium";

    // Freeze inputs separately from the requested grid and probe order. Prefix
    // each field with its length so that embedded delimiters cannot join fields.
    const auto append = [](std::string& dst, const std::string& value) {
        dst += std::to_string(value.size()) + ":" + value;
    };
    std::string circuit = input_sha256(options.pex), models = input_sha256(options.ibis);
    std::string ports, stimulus;
    for (const auto& word : port_header) append(ports, word);
    if (options.schematic) {
        append(circuit, options.schematic->root_sha256);
        for (const auto& digest : options.sheet_hashes) append(circuit, digest);
        for (const auto& part : options.schematic->components) {
            if (part.dnp) continue;
            append(circuit, part.reference);
            const auto changed = changes.find(lower(part.reference));
            append(circuit, changed == changes.end() ? part.value : changed->second);
            append(ports, part.reference);
            for (const auto& pin : part.pins) {
                append(ports, pin.number);
                append(ports, pin.net_name);
            }
        }
    }
    for (std::size_t row = 0; row < deck.size(); ++row) {
        const auto w = deck[row];
        const auto& key = w.front();
        if (key == ".tran" || key == ".probe" || key == ".assert" || key == ".end") continue;
        auto& group = key == ".model" ? models : key == ".ibis" ? ports :
                      key.front() == 'v' || key.front() == 'i' ? stimulus : circuit;
        const auto changed = changes.find(key);
        for (std::size_t j = 0; j < w.size(); ++j)
            append(group, j == 3 && changed != changes.end() ? changed->second : w[j]);
        group += '\n';
    }
    run.circuit = input_sha256(circuit);
    run.models = input_sha256(models);
    run.port_map = input_sha256(ports);
    run.stimulus = input_sha256(stimulus);

    run.version = stats.version;
    run.solver = stats.solver;
    run.accepted_points = stats.accepted;
    run.time_s = raw.axis;
    for (const auto& probe : raw.probes) {
        auto& values = run.volts[probe.node];
        values.reserve(probe.samples.size());
        for (auto v : probe.samples) {
            require(v.imag() == 0, "Expected real transient samples");
            values.push_back(v.real());
        }
    }
    return run;
}

}  // namespace

detail::ExternalReference detail::isolated_reference(std::string_view deck, const SpiceOptions& options) {
    require(options.engine == "ngspice" || options.engine == "xyce", "Expected an external SPICE engine");
    check_spice_options(options);
    if (options.engine == "xyce") check_xyce_syntax(deck);
    const auto arena = spice_arena_loader(deck);
    Words header;
    const auto c = compile(arena, options, &header);
    require(!c.optional_analysis() && options.tune.empty(), "Expected a fixed reference analysis");
    Stats stats;
    ExternalReference result;
    result.wave = solve_samples(c, options, stats, nullptr, true);
    result.version = stats.version;
    if (c.mode == "tran") result.record = make_record(c, arena, options, stats, result.wave, header);
    return result;
}

TransientRecord simulate_transient_record(std::string_view deck, const SpiceOptions& options) {
    check_spice_options(options);
    if (options.engine == "xyce") detail::check_xyce_syntax(deck);
    const auto arena = spice_arena_loader(deck);
    Words header;
    const auto c = compile(arena, options, &header);
    require(c.mode == "tran" && options.tune.empty(), "Specify a fixed transient experiment");
    Stats stats;
    const auto raw = solve_samples(c, options, stats);
    return make_record(c, arena, options, stats, raw, header);
}

struct PreparedSpice::State {
    std::string source;
    SpiceOptions options;
    std::optional<ExtractedSchematicNetlist> schematic;
    DeckArena arena;
    Words header;
    SpicePreparation counts;
    const Circuit circuit;
    std::optional<StampPlan> plan;
    std::vector<std::uint32_t> value_tokens;
    std::vector<std::size_t> changed;

    State(std::string_view deck, const SpiceOptions& input, std::size_t threads)
        : source(deck), options(input), arena(spice_arena_loader(deck)),
          circuit(compile(arena, options, &header, &counts)), value_tokens(circuit.parts.size(), UINT32_MAX) {
        if (input.schematic) {
            schematic.emplace(*input.schematic);
            options.schematic = &*schematic;
        }
        for (std::size_t i = 0; i < arena.size(); ++i) {
            const auto& key = arena[i].front();
            if (key.front() == 'r' || key.front() == 'l' || key.front() == 'c')
                value_tokens[circuit.devices.at(key)] = arena.starts[i]+3;
        }
        counts.arena_bytes = source.size() + arena.words.capacity()*sizeof(std::string) +
            (arena.starts.capacity()+arena.offsets.capacity()+value_tokens.capacity())*sizeof(std::uint32_t) +
            circuit.parts.capacity()*sizeof(Element) + circuit.nodes.bytes() + circuit.devices.bytes();
        if (!circuit.buffers.empty()) {
            counts.fallback = "IBIS changes the matrix during iteration";
        } else {
            plan.emplace(circuit, threads);
            ++counts.plans;
            counts.stamp_bytes = plan->bytes();
        }
    }
};

PreparedSpice::PreparedSpice(std::string_view deck, const SpiceOptions& options, std::size_t threads) {
    check_spice_options(options);
    require(options.engine == "native" && options.tune.empty(), "Prepare a fixed native SPICE analysis");
    require(threads && threads <= 64, "Specify 1 to 64 SPICE workers");
    require(deck.size() <= max_deck_bytes && options.pex.size() <= max_deck_bytes, "SPICE input exceeds 32 MiB");
    state = std::make_unique<State>(deck, options, threads);
}

PreparedSpice::~PreparedSpice() = default;

const SpicePreparation& PreparedSpice::counts() const { return state->counts; }

SpiceResult PreparedSpice::run(std::span<const SpiceParameter> changes, TransientRecord* record) {
    if (record) *record = TransientRecord{};
    auto& data = *state;
    const auto& c = data.circuit;
    require(!record || c.mode == "tran", "Specify a fixed transient experiment");
    require(changes.size() <= c.parts.size(), "Too many SPICE parameters");
    std::map<std::string, std::string> literals;
    std::map<std::uint32_t, std::string> edits;
    std::optional<Circuit> fresh;
    if (!data.plan) fresh.emplace(c);
    else {
        // Restore only the slots written by the previous trial, even if it failed.
        for (auto i : data.changed) data.plan->values[i] = c.parts[i].value;
        data.changed.clear();
    }
    for (const auto& change : changes) {
        const auto key = lower(change.reference);
        require(c.devices.contains(key), "Unknown SPICE parameter: " + key);
        const auto i = c.devices.at(key);
        const auto& e = c.parts[i];
        require((e.kind == 'r' || e.kind == 'c' || e.kind == 'l') && i >= c.pex_parts,
                "Change only R, C or L in the deck or schematic");
        if (e.kind == 'l')
            for (const auto& other : c.parts)
                require(other.kind != 'k' || (other.p != e.branch && other.q != e.branch),
                        "Cannot tune a coupled inductor");
        require(std::isfinite(change.value) && change.value > 0, "Invalid SPICE element: " + key);
        char bytes[64];
        const auto text = std::to_chars(bytes, bytes+sizeof(bytes), change.value, std::chars_format::general);
        require(text.ec == std::errc{}, "Cannot format SPICE value");
        const auto [it, inserted] = literals.emplace(key, std::string(bytes, text.ptr));
        require(inserted, "Duplicate SPICE parameter: " + key);
        const auto token = data.value_tokens[i];
        if (token != UINT32_MAX) edits.emplace(token, it->second);
        if (fresh) fresh->parts[i].value = change.value;
        else {
            data.changed.push_back(i);
            data.plan->values[i] = change.value;
        }
    }

    // Hash the same bytes a fresh deck would contain. Preserve comments,
    // continuation lines, punctuation and all unchanged number spellings.
    std::string edited;
    if (!edits.empty()) {
        std::size_t bytes = data.source.size();
        for (const auto& [token, literal] : edits)
            bytes = bytes-data.arena.words[token].size()+literal.size();
        require(bytes <= max_deck_bytes, "SPICE input exceeds 32 MiB");
        edited.reserve(bytes);
    }
    std::size_t pos = 0;
    for (const auto& [token, literal] : edits) {
        const auto offset = data.arena.offsets[token];
        edited.append(data.source, pos, offset-pos);
        edited += literal;
        pos = offset+data.arena.words[token].size();
    }
    if (pos) edited.append(data.source, pos);
    const auto& trial = fresh ? *fresh : c;
    Stats stats;
    ++data.counts.solves;
    auto result = solve_samples(trial, data.options, stats, data.plan ? &*data.plan : nullptr);
    std::optional<TransientRecord> full;
    if (record) full = make_record(c, data.arena, data.options, stats, result, data.header, literals);
    for (auto& probe : result.probes) measure(c, result.axis, probe);
    decimate(result, data.options.max_points, c.mode == "ac");
    reports(trial, data.options, pos ? edited : data.source, stats, result);
    if (record) *record = std::move(*full);
    return result;
}

namespace {
std::string invalid_record(const TransientRecord& r) {
    if (r.circuit.empty() || r.models.empty() || r.port_map.empty() || r.stimulus.empty() ||
        r.initial_state.empty() || r.start_procedure.empty() || r.engine.empty() ||
        r.solver.empty() || r.version.empty() || r.units.empty()) return "missing experiment identity";
    if (!(r.step_s > 0) || !std::isfinite(r.step_s) || !(r.start_s < r.stop_s) ||
        !std::isfinite(r.stop_s-r.start_s)) return "invalid analysis interval or step";
    const auto n = r.time_s.size();
    if (n < 2 || n != r.accepted_points || n > max_transient_points ||
        r.time_s.front() != r.start_s || r.time_s.back() != r.stop_s)
        return "incomplete transient interval or reduced sample count";
    if (r.requested.empty() || r.requested.size() != r.volts.size() || r.volts.size() > 8000000/n)
        return "invalid probe count";
    for (std::size_t i = 1; i < n; ++i)
        if (!(r.time_s[i-1] < r.time_s[i])) return "expected strictly increasing sample times";
    for (const auto& name : r.requested) {
        constexpr auto characters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./:+-";
        if (name.empty() || name.find_first_not_of(characters) != std::string::npos)
            return "invalid probe name";
        const auto it = r.volts.find(name);
        if (it == r.volts.end() || it->second.size() != n) return "missing probe or samples for " + name;
        for (double value : it->second)
            if (!std::isfinite(value)) return "nonfinite sample for " + name;
    }
    return {};
}

std::string experiment_difference(const TransientRecord& a, const TransientRecord& b,
                                  const TransientLimits& limits) {
    if (a.circuit != b.circuit) return "circuit";
    if (a.models != b.models) return "models";
    if (a.port_map != b.port_map) return "port map";
    if (a.stimulus != b.stimulus) return "stimulus";
    if (a.start_procedure != b.start_procedure) return "start procedure";
    if (a.initial_state != b.initial_state) return "initial state";
    if (a.units != b.units) return "units";
    if (a.start_s != b.start_s || a.stop_s != b.stop_s) return "analysis interval";
    if (a.requested != b.requested) return "probe set";
    const auto& allowed = limits.permitted;
    if (a.engine != b.engine && !allowed.contains(TransientDifference::engine)) return "engine";
    if (a.version != b.version && !allowed.contains(TransientDifference::version)) return "version";
    if (a.solver != b.solver && !allowed.contains(TransientDifference::solver)) return "solver";
    if (a.step_s != b.step_s && !allowed.contains(TransientDifference::step)) return "step";
    return {};
}

// Walk the union once. Between adjacent breakpoints the difference is linear,
// so its absolute peak is at an endpoint. Integrate its square exactly, with
// both endpoints scaled by the running peak to avoid squaring a large voltage.
TransientError trace_error(const TransientRecord& a, const TransientRecord& b, const std::string& node) {
    const auto& y = a.volts.at(node);
    const auto& z = b.volts.at(node);
    const auto sample = [](const auto& x, const auto& v, std::size_t i, double t) {
        return t == x[i] ? v[i] : std::lerp(v[i-1], v[i], (t-x[i-1])/(x[i]-x[i-1]));
    };
    double t = a.start_s, d = y.front()-z.front(), area = 0;
    TransientError error{0, std::abs(d), t};
    std::size_t i = 1, j = 1;
    while (t < a.stop_s) {
        const double next = std::min(a.time_s[i], b.time_s[j]);
        const double diff = sample(a.time_s, y, i, next)-sample(b.time_s, z, j, next);
        if (std::abs(diff) > error.peak_v) {
            const double scale = error.peak_v/std::abs(diff);
            area *= scale*scale;
            error.peak_v = std::abs(diff);
            error.peak_time_s = next;
        }
        if (error.peak_v > 0) {
            const double u = d/error.peak_v, v = diff/error.peak_v;
            area += (next-t)*((u*u+u*v+v*v)/3);
        }
        if (next == a.time_s[i]) ++i;
        if (next == b.time_s[j]) ++j;
        t = next;
        d = diff;
    }
    error.rms_v = error.peak_v*std::sqrt(area/(a.stop_s-a.start_s));
    return error;
}

struct Transition {
    double time;
    std::size_t window;
    bool high;
    bool operator>(const Transition& other) const {
        return time != other.time ? time > other.time : window > other.window;
    }
};

// Keep one pending transition per window. Suppress a pulse shorter than
// dwell_s together with its return edge. Compare the raw final level as well.
struct WindowTrace {
    const TransientWindow& spec;
    const std::vector<double>& x;
    const std::vector<double>& y;
    std::size_t index, last, count = 0;
    bool initial, final, stable;
    double gap = 0;

    WindowTrace(const TransientRecord& run, const TransientWindow& w)
        : spec(w), x(run.time_s), y(run.volts.at(w.node)) {
        const SpiceWaveform wave(x, y);
        initial = stable = wave.at(w.begin_s).real() >= w.threshold_v;
        final = wave.at(w.end_s).real() >= w.threshold_v;
        index = static_cast<std::size_t>(std::upper_bound(x.begin(), x.end(), w.begin_s)-x.begin());
        last = static_cast<std::size_t>(std::lower_bound(x.begin(), x.end(), w.end_s)-x.begin());
        for (auto k = index; k <= last; ++k) gap = std::max(gap, x[k]-x[k-1]);
    }

    std::optional<double> next() {
        std::optional<double> pending;
        while (index <= last) {
            const auto i = index;
            const bool high = y[i] >= spec.threshold_v;
            if (high == (y[i-1] >= spec.threshold_v)) {
                ++index;
                continue;
            }
            // A fall from equality starts at the last equal sample.
            const SpiceWaveform segment(std::span{x}.subspan(i-1, 2), std::span{y}.subspan(i-1, 2));
            const auto time = y[i-1] == spec.threshold_v ? x[i-1] : segment.crossing(spec.threshold_v).value();
            if (time > spec.end_s) break;
            if (pending && time-*pending >= spec.dwell_s) break;
            ++index;
            if (time < spec.begin_s || (time == spec.end_s && !high)) continue;
            if (high == stable) pending.reset();
            else pending = time;
        }
        if (!pending || spec.end_s-*pending < spec.dwell_s) return {};
        stable = !stable;
        ++count;
        return pending;
    }
};

struct EventStream {
    std::vector<WindowTrace> traces;
    std::priority_queue<Transition, std::vector<Transition>, std::greater<>> queue;

    void advance(std::size_t window) {
        auto& trace = traces[window];
        if (auto time = trace.next()) queue.push({*time, window, trace.stable});
    }

    Transition pop() {
        const auto event = queue.top();
        queue.pop();
        advance(event.window);
        return event;
    }
};

std::string compare_events(EventStream& a, EventStream& b) {
    for (std::size_t k = 0; k < a.traces.size(); ++k) {
        a.advance(k);
        b.advance(k);
    }
    std::string mismatch;
    std::size_t number = 0;
    double prior_a = 0, prior_b = 0;
    while (!a.queue.empty() && !b.queue.empty()) {
        const auto left = a.pop(), right = b.pop();
        ++number;
        if (!mismatch.empty()) continue;
        const auto& w = a.traces[left.window].spec;
        std::string reason;
        if (left.window != right.window ||
            (number > 1 && (left.time == prior_a) != (right.time == prior_b))) reason = "order";
        else if (left.high != right.high) reason = "direction";
        else if (std::abs(left.time-right.time) > w.time_tolerance_s) reason = "time";
        prior_a = left.time;
        prior_b = right.time;
        if (!reason.empty()) {
            std::ostringstream msg;
            msg.imbue(std::locale::classic());
            msg << std::setprecision(17) << "event " << number << ' ' << reason << " differs ("
                << w.node << (left.high ? " rise " : " fall ") << left.time << " s, "
                << b.traces[right.window].spec.node << (right.high ? " rise " : " fall ")
                << right.time << " s)";
            mismatch = msg.str();
        }
    }
    if (mismatch.empty() && (!a.queue.empty() || !b.queue.empty())) {
        const auto& extra = a.queue.empty() ? b : a;
        const auto event = extra.queue.top();
        mismatch = "event count differs at event " + std::to_string(number+1) +
                   " on " + extra.traces[event.window].spec.node;
    }
    while (!a.queue.empty()) a.pop();
    while (!b.queue.empty()) b.pop();
    for (std::size_t k = 0; k < a.traces.size() && mismatch.empty(); ++k) {
        const auto& left = a.traces[k];
        const auto& right = b.traces[k];
        if (left.initial != right.initial) mismatch = "initial threshold state differs on " + left.spec.node;
        else if (left.final != right.final) mismatch = "final threshold state differs on " + left.spec.node;
    }
    return mismatch;
}
}  // namespace

TransientComparison transient_equivalence_check(const TransientRecord& reference,
                                               const TransientRecord& candidate,
                                               const TransientLimits& limits) {
    TransientComparison result;
    EventStream a, b;
    const auto finish = [&](std::string verdict, std::string reason) {
        result.verdict = std::move(verdict);
        result.first_mismatch = std::move(reason);
        std::ostringstream json;
        json.imbue(std::locale::classic());
        json << std::setprecision(17) << std::boolalpha << "{\"verdict\":" << std::quoted(result.verdict)
             << ",\"first_mismatch\":" << std::quoted(result.first_mismatch) << ",\"probes\":[";
        for (const auto& [node, e] : result.errors) {
            if (node != result.errors.begin()->first) json << ',';
            json << "{\"node\":" << std::quoted(node) << ",\"rms_v\":" << e.rms_v
                 << ",\"peak_v\":" << e.peak_v << ",\"peak_time_s\":" << e.peak_time_s << '}';
        }
        json << "],\"windows\":[";
        for (std::size_t k = 0; k < a.traces.size(); ++k) {
            const auto& w = a.traces[k].spec;
            json << (k ? "," : "") << "{\"node\":" << std::quoted(w.node)
                 << ",\"begin_s\":" << w.begin_s << ",\"end_s\":" << w.end_s
                 << ",\"threshold_v\":" << w.threshold_v << ",\"dwell_s\":" << w.dwell_s
                 << ",\"time_tolerance_s\":" << w.time_tolerance_s << ",\"max_gap_s\":" << w.max_gap_s;
            const auto trace = [&](const WindowTrace& t) {
                json << "{\"gap_s\":" << t.gap;
                if (result.verdict != "inconclusive" && result.verdict != "invalid")
                    json << ",\"events\":" << t.count << ",\"initial_high\":" << t.initial
                         << ",\"final_high\":" << t.final;
                json << '}';
            };
            json << ",\"reference\":";
            trace(a.traces[k]);
            json << ",\"candidate\":";
            trace(b.traces[k]);
            json << '}';
        }
        json << "]}\n";
        result.json = json.str();
        return std::move(result);
    };
    if (auto why = invalid_record(reference); !why.empty()) return finish("invalid", "reference " + why);
    if (auto why = invalid_record(candidate); !why.empty()) return finish("invalid", "candidate " + why);
    if (auto why = experiment_difference(reference, candidate, limits); !why.empty())
        return finish("different_experiment", why + " differs");
    const auto nonnegative = [](double x) { return x >= 0 && std::isfinite(x); };
    if (reference.units != "s, V" || !nonnegative(limits.rms_v) || !nonnegative(limits.peak_v))
        return finish("invalid", "invalid voltage limits or units");
    std::vector<const TransientWindow*> windows;
    for (const auto& w : limits.windows) {
        if (!reference.requested.contains(w.node) || !(reference.start_s <= w.begin_s &&
            w.begin_s < w.end_s && w.end_s <= reference.stop_s) || !std::isfinite(w.threshold_v) ||
            !nonnegative(w.dwell_s) || w.dwell_s > w.end_s-w.begin_s ||
            !nonnegative(w.time_tolerance_s) || !(w.max_gap_s > 0) || !std::isfinite(w.max_gap_s))
            return finish("invalid", "invalid threshold window");
        windows.push_back(&w);
    }
    // Use the same order for simultaneous transitions and the report, even
    // when the caller declares windows in the probe order of a different deck.
    const auto key = [](const TransientWindow* w) {
        return std::tie(w->node, w->begin_s, w->end_s, w->threshold_v, w->dwell_s,
                        w->time_tolerance_s, w->max_gap_s);
    };
    std::sort(windows.begin(), windows.end(), [&](auto x, auto y) { return key(x) < key(y); });
    std::string gap;
    for (const auto* window : windows) {
        const auto& w = *window;
        const auto& left = a.traces.emplace_back(reference, w);
        const auto& right = b.traces.emplace_back(candidate, w);
        if (gap.empty() && std::max(left.gap, right.gap) > w.max_gap_s)
            gap = "sample gap exceeds limit on " + w.node;
    }
    std::string voltage;
    for (const auto& node : reference.requested) {
        const auto e = trace_error(reference, candidate, node);
        if (!std::isfinite(e.rms_v) || !std::isfinite(e.peak_v))
            return finish("invalid", "unrepresentable voltage error on " + node);
        result.errors.emplace(node, e);
        if (voltage.empty() && (e.peak_v > limits.peak_v || e.rms_v > limits.rms_v))
            voltage = (e.peak_v > limits.peak_v ? "peak" : "RMS") + std::string(" error exceeds limit on ") + node;
    }
    if (!gap.empty()) return finish("inconclusive", gap);
    if (auto why = compare_events(a, b); !why.empty()) return finish("fail", why);
    if (!voltage.empty()) return finish("fail", voltage);
    return finish("pass", {});
}
}  // namespace kr

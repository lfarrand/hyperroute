// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/milestone_tutorial_engine.hpp"
#include "kr/external_spice_adapter.hpp"
#include "kr/input_sha256.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <locale>
#include <numbers>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr::tutorial {
namespace {
namespace fs = std::filesystem;
using namespace replay;
using Netlist = std::map<std::string, std::string>;
using Evidence = std::vector<std::string>;
constexpr std::array board_steps{"Place", "Wire", "ERC",        "Update PCB", "Route",
                                 "Pour",  "DRC",  "3D Inspect", "Export"};
constexpr std::array spice_steps{"Load RC filter", "Probe cutoff", "Probe time constant"};

std::string field(const std::string &s) {
    return std::to_string(s.size()) + ":" + s;
}
std::string num(Nm n) {
    return std::to_string(n) + ",";
}
void add(Evidence &out, const std::string &bytes) {
    out.push_back(input_sha256((out.empty() ? std::string{} : out.back()) + bytes));
}

std::string placement(const FirstBoard &b, std::map<std::string, bool> &pins) {
    std::string data;
    std::set<std::pair<Nm, Nm>> positions;
    for (const auto &[ref, s] : b.schematic) {
        if (ref.empty() || s.output.empty() || !positions.emplace(s.x_nm, s.y_nm).second) return {};
        data += field(ref) + num(s.x_nm) + num(s.y_nm) + num(s.output.size());
        for (const auto &[id, drive] : s.output) {
            if (id.empty() || !pins.emplace(id, drive).second) return {};
            data += field(id) + num(drive);
        }
    }
    return data;
}

// Every named net must be a single connected wire graph covering its pins.
std::string wiring(const FirstBoard &b, const std::map<std::string, bool> &pins, Netlist &nets) {
    std::string bytes;
    std::map<std::string, std::vector<std::string>> adjacent;
    for (const auto &w : b.wires) {
        if (w.a == w.b || w.net.empty()) return {};
        for (const auto *id : {&w.a, &w.b})
            if (!pins.contains(*id) || nets.emplace(*id, w.net).first->second != w.net) return {};
        adjacent[w.a].push_back(w.b);
        adjacent[w.b].push_back(w.a);
        bytes += field(w.a) + field(w.b) + field(w.net);
    }
    if (nets.size() != pins.size()) return {};
    std::set<std::string> seen, groups;
    for (const auto &[id, net] : nets) {
        if (seen.contains(id)) continue;
        if (!groups.insert(net).second) return {};
        std::vector<std::string> todo{id};
        while (!todo.empty()) {
            auto pin = todo.back();
            todo.pop_back();
            if (seen.insert(pin).second)
                for (const auto &next : adjacent[pin])
                    todo.push_back(next);
        }
    }
    return bytes;
}
bool drivers(const std::map<std::string, bool> &pins, const Netlist &nets) {
    std::set<std::string> outputs;
    for (const auto &[id, net] : nets)
        if (pins.at(id) && !outputs.insert(net).second) return false;
    return true;
}
Board without_pours(const Board &board) {
    Board b = board;
    std::erase_if(b.entities, [](const auto &item) { return item.second.role == Role::Pour; });
    return b;
}
bool wired_copper(Board b, const Netlist &nets) {
    std::map<std::string, std::string> first;
    bool routed = false;
    for (const auto &[id, e] : b.entities) {
        if (e.role == Role::Body) continue;
        if (std::none_of(nets.begin(), nets.end(), [&](const auto &entry) { return entry.second == e.net; }))
            return false;
        if (e.role == Role::Track) routed = true;
        auto [it, inserted] = first.emplace(e.net, id);
        if (!inserted) b.required.push_back({it->second, id, e.net});
    }
    return routed && verify(b).empty();
}
std::string models_digest(const FirstBoard &b) {
    if (b.models.size() != b.schematic.size()) return {};
    std::string bytes;
    for (const auto &[ref, m] : b.models) {
        auto r = m.footprint;
        if (!b.schematic.contains(ref) || m.height_nm <= 0 || r.x0 >= r.x1 || r.y0 >= r.y1) return {};
        for (const auto &[id, output] : b.schematic.at(ref).output) {
            auto p = b.pcb.entities.at(id).box;
            if (p.x1 < r.x0 || p.y1 < r.y0 || p.x0 > r.x1 || p.y0 > r.y1) return {};
        }
        bytes += field(ref) + num(r.x0) + num(r.y0) + num(r.x1) + num(r.y1) + num(m.height_nm);
    }
    return input_sha256(b.pcb.bytes() + bytes);
}
// Compare the complete canonical file, including EOF. Progress is tiny and
// candidate states are finite, so no untrusted JSON field drives an index.
bool matches(const fs::path &file, const std::string &bytes) {
    std::ifstream in(file, std::ios::binary);
    std::string data(bytes.size(), '\0');
    return in.read(data.data(), data.size()) && data == bytes && in.peek() == EOF && !in.bad();
}
} // namespace

bool FirstBoard::run_erc() {
    erc_.clear();
    auto proof = evidence();
    if (proof.size() != 2) return false;
    std::map<std::string, bool> pins;
    Netlist nets;
    placement(*this, pins);
    wiring(*this, pins, nets);
    if (!drivers(pins, nets)) return false;
    erc_ = proof.back();
    return true;
}
bool FirstBoard::run_drc() {
    drc_.clear();
    auto proof = evidence();
    if (proof.size() != 6) return false;
    drc_ = proof.back();
    return true;
}
std::vector<std::pair<double, double>> FirstBoard::inspect_3d() {
    view_.clear();
    if (evidence().size() != 7 || (view_ = models_digest(*this)).empty()) return {};
    std::vector<std::pair<double, double>> points;
    for (const auto &[ref, m] : models) {
        auto r = m.footprint;
        for (double x : {r.x0 * 1., r.x1 * 1.})
            for (double y : {r.y0 * 1., r.y1 * 1.})
                for (double z : {0., m.height_nm * 1.})
                    points.emplace_back(x - y, (x + y) * .5 - z);
    }
    return points;
}
std::string FirstBoard::copper_svg() const {
    if (!verify(pcb).empty()) throw std::invalid_argument("invalid copper");
    std::optional<Rect> area;
    for (const auto &[id, e] : pcb.entities) {
        if (e.role == Role::Body) continue;
        auto r = e.box;
        if (!area) area = r;
        area->x0 = std::min(area->x0, r.x0);
        area->x1 = std::max(area->x1, r.x1);
        area->y0 = std::min(area->y0, r.y0);
        area->y1 = std::max(area->y1, r.y1);
    }
    if (!area) throw std::invalid_argument("no copper to export");
    std::string svg = R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox=")" + std::to_string(area->x0) +
                      " " + std::to_string(area->y0) + " " + std::to_string(area->x1 - area->x0) + " " +
                      std::to_string(area->y1 - area->y0) + R"(">)";
    for (const auto &[id, e] : pcb.entities) {
        if (e.role == Role::Body) continue;
        auto r = e.box;
        svg += "<rect x=\"" + std::to_string(r.x0) + "\" y=\"" + std::to_string(r.y0) + "\" width=\"" +
               std::to_string(r.x1 - r.x0) + "\" height=\"" + std::to_string(r.y1 - r.y0) + "\"/>";
    }
    return svg + "</svg>\n";
}

Evidence FirstBoard::evidence() const {
    Evidence out;
    std::map<std::string, bool> pins;
    auto parts = placement(*this, pins);
    if (parts.empty()) return out;
    add(out, parts);
    Netlist nets;
    auto wires_data = wiring(*this, pins, nets);
    if (wires_data.empty()) return out;
    add(out, wires_data);
    if (erc_ != out.back() || !drivers(pins, nets)) return out;
    add(out, "ERC");
    Board pads;
    for (const auto &[id, e] : pcb.entities) {
        if (e.role == Role::Pad) {
            if (!nets.contains(id) || nets.at(id) != e.net) return out;
            pads.entities[id] = e;
        }
    }
    if (pads.entities.size() != pins.size() || !verify(pads).empty()) return out;
    add(out, pads.bytes());
    auto routes = without_pours(pcb);
    if (!wired_copper(routes, nets)) return out;
    add(out, routes.bytes());
    if (pcb.entities.size() == routes.entities.size() || !wired_copper(pcb, nets)) return out;
    add(out, pcb.bytes());
    if (drc_ != out.back()) return out;
    add(out, "DRC");
    if (view_.empty() || view_ != models_digest(*this)) return out;
    add(out, view_);
    auto svg = copper_svg();
    if (!exported_artwork.empty() && matches(exported_artwork, svg)) add(out, svg);
    return out;
}

std::string rc_netlist() {
    return R"(RC tutorial
V1 in 0 AC 1 PULSE(0 1 0 1n 1n 1m 2m)
R1 in out 1k
C1 out 0 100n
.control
set wr_singlescale
set numdgt=16
ac dec 250 10 100k
wrdata ac.dat mag(v(out))
tran 0.25u 600u
wrdata tran.dat v(out)
quit
.endc
.end
)";
}
double tau_seconds() {
    return 1000. * 100e-9;
}
double cutoff_hz() {
    return 1 / (2 * std::numbers::pi * tau_seconds());
}

double crossing(Probe probe, const std::vector<Sample> &wave) {
    bool ac = probe == Probe::AC;
    double level = ac ? std::numbers::sqrt2 / 2 : 1 - std::exp(-1.);
    double result = 0;
    for (std::size_t i = 0; i < wave.size(); ++i) {
        auto [x, y] = wave[i];
        if (!std::isfinite(x) || !std::isfinite(y) || x < 0 || y < 0 || y > 1.00001)
            throw std::invalid_argument("invalid probe sample");
        if (!i) continue;
        auto [px, py] = wave[i - 1];
        if (x <= px || (ac ? y > py : y < py)) throw std::invalid_argument("non-monotonic probe");
        if (ac ? (py > level && y <= level) : (py < level && y >= level))
            result = px + (level - py) * (x - px) / (y - py);
    }
    double target = ac ? cutoff_hz() : tau_seconds();
    if (std::abs(result - target) > 0.001 * target)
        throw std::invalid_argument("RC crossing outside 0.1% tolerance");
    return result;
}
const std::vector<Sample> &Spice::samples(Probe p) const {
    return p == Probe::AC ? ac_ : transient_;
}
double Spice::measure_native(Probe p) {
    auto &trace = p == Probe::AC ? ac_ : transient_;
    trace.clear();
    if (deck != rc_netlist()) throw std::invalid_argument("Expected the tutorial circuit.");
    // Use the same three element cards. The native solver accepts one analysis per run.
    const auto first = deck.find('\n') + 1;
    auto cards = deck.substr(first, deck.find(".control") - first);
    cards += p == Probe::AC ? ".ac dec 250 10 100k\n" : ".tran 0.05u 600u\n";
    const auto result = simulate_spice(cards + ".probe out\n.end\n");
    std::vector<Sample> wave;
    for (std::size_t i = 0; i < result.axis.size(); ++i)
        wave.push_back({result.axis[i], std::abs(result.probes.at(0).samples.at(i))});
    const double value = crossing(p, wave);
    trace = std::move(wave);
    return value;
}

double Spice::measure(Probe p) {
    auto &trace = p == Probe::AC ? ac_ : transient_;
    trace.clear();
    if (deck != rc_netlist()) throw std::invalid_argument("expected the tutorial netlist");
    std::random_device rng;
    auto dir = fs::temp_directory_path() / ("kr-rc-" + std::to_string(rng()) + "-" + std::to_string(rng()));
    if (!fs::create_directory(dir)) throw std::runtime_error("cannot create RC workspace");
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{dir};
    fs::permissions(dir, fs::perms::owner_all);
    std::ofstream file(dir / "deck", std::ios::binary);
    file << rc_netlist();
    file.close();
    if (!file || !detail::run_isolated_ngspice(dir)) throw std::runtime_error("offline RC simulation failed");
    std::ifstream in(dir / (p == Probe::AC ? "ac.dat" : "tran.dat"));
    in.imbue(std::locale::classic());
    std::vector<Sample> wave;
    while (in >> std::ws && !in.eof()) {
        Sample s{};
        if (!(in >> s.axis >> s.value)) throw std::runtime_error("malformed RC data");
        wave.push_back(s);
    }
    if (!in.eof() || in.bad() || wave.empty() || wave.front().axis > (p == Probe::AC ? 10. : 0.) ||
        wave.back().axis < (p == Probe::AC ? 99999. : 599e-6))
        throw std::runtime_error("incomplete RC trace");
    double result = crossing(p, wave);
    trace = std::move(wave);
    return result;
}
Evidence Spice::evidence() const {
    Evidence out;
    if (deck != rc_netlist()) return out;
    add(out, deck);
    for (auto p : {Probe::AC, Probe::Transient}) {
        if (samples(p).empty()) break;
        crossing(p, samples(p));
        std::ostringstream bytes;
        bytes.imbue(std::locale::classic());
        bytes << std::hexfloat;
        for (auto [x, y] : samples(p))
            bytes << x << ',' << y << '\n';
        add(out, bytes.str());
    }
    return out;
}

std::string_view Engine::prompt() const {
    if (track_ == Track::FirstBoard) return active() < board_steps.size() ? board_steps[active()] : "";
    return active() < spice_steps.size() ? spice_steps[active()] : "";
}
bool Engine::advance(Track track, const Evidence &proof) {
    if (track != track_ || active() >= proof.size() ||
        !std::equal(completed_.begin(), completed_.end(), proof.begin()))
        return false;
    completed_.push_back(proof[active()]);
    return true;
}
bool Engine::advance(const FirstBoard &b) {
    return advance(Track::FirstBoard, b.evidence());
}
bool Engine::advance(const Spice &s) {
    return advance(Track::Spice, s.evidence());
}
std::string Engine::state_json() const {
    std::string out = R"({"track":")";
    out += track_ == Track::FirstBoard ? "board" : "spice";
    out += R"(","active":)" + std::to_string(active()) + R"(,"completed":[)";
    for (std::size_t i = 0; i < active(); ++i) {
        if (i) out += ',';
        out += R"({"step":)" + std::to_string(i + 1) + R"(,"sha256":")" + completed_[i] + "\"}";
    }
    return out + "]}\n";
}
void Engine::save(const fs::path &file) const {
    // Replace the previous checkpoint only after the new one is fully written.
    auto temp = file;
    temp += ".tmp-" + std::to_string(std::random_device{}());
    try {
        std::ofstream out(temp, std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << state_json();
        out.close();
        fs::rename(temp, file);
    } catch (...) {
        std::error_code ec;
        fs::remove(temp, ec);
        throw;
    }
}
bool Engine::restore(const fs::path &file, Track track, const Evidence &proof) {
    if (track != track_) return false;
    Engine candidate(track);
    do {
        if (matches(file, candidate.state_json())) {
            completed_ = std::move(candidate.completed_);
            return true;
        }
    } while (candidate.advance(track, proof));
    return false;
}
bool Engine::resume(const fs::path &f, const FirstBoard &b) {
    return restore(f, Track::FirstBoard, b.evidence());
}
bool Engine::resume(const fs::path &f, const Spice &s) {
    return restore(f, Track::Spice, s.evidence());
}
} // namespace kr::tutorial

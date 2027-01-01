// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/hw_fw_fpga_cosynth.hpp"

#include "kr/ai_hw_fw_copilot.hpp"
#include "kr/input_sha256.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <compare>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

namespace kr::cosynth {
namespace {
using namespace std::string_literals;
using Pull = bringup::Pull;
using Signal = std::pair<std::string, std::string>; // Device and net.
using Resources = std::array<std::string, 4>;       // DMA, timer, clock region, SERDES.

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument("Pad ownership: " + reason);
}

bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool digit(char c) {
    return c >= '0' && c <= '9';
}
unsigned number(std::string_view word, unsigned max) {
    unsigned value = 0;
    const auto end = word.data() + word.size();
    auto r = std::from_chars(word.data(), end, value);
    require(r.ec == std::errc{} && r.ptr == end && value <= max && (word.size() == 1 || word.front() != '0'),
            "invalid number");
    return value;
}

// Accept only literal records. No includes, entity expansion, Tcl or macros run here.
struct Reader {
    std::string_view text;
    explicit Reader(std::string_view s) : text(s) {
        require(!s.empty() && s.size() <= 1048576, "missing or oversized manifest");
    }
    void space() {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\n'))
            text.remove_prefix(1);
    }
    bool take(std::string_view token) {
        space();
        if (!text.starts_with(token)) return false;
        text.remove_prefix(token.size());
        return true;
    }
    void expect(std::string_view token) { require(take(token), "expected " + std::string(token)); }
    std::string word() {
        space();
        std::size_t n = 0;
        while (n < text.size() && (letter(text[n]) || digit(text[n]) || text[n] == '_')) ++n;
        require(n && n <= 64, "expected a short identifier");
        std::string result(text.substr(0, n));
        text.remove_prefix(n);
        return result;
    }
    std::string quoted() {
        expect("\"");
        require(!text.empty() && (letter(text.front()) || digit(text.front()) || text.front() == '_'),
                "empty or padded identifier");
        auto result = word();
        require(text.starts_with('"'), "invalid quoted identifier");
        text.remove_prefix(1);
        return result;
    }
    std::string attr(const std::string& name) {
        require(!text.empty() && (text.front() == ' ' || text.front() == '\n' || text.front() == '\t'),
                "missing attribute separator");
        expect(name);
        expect("=");
        return quoted();
    }
    std::string element(const std::string& name) {
        expect("<" + name + ">");
        auto result = word();
        expect("</" + name + ">");
        return result;
    }
    Reader line() {
        space();
        Reader result(text.substr(0, text.find('\n')));
        text.remove_prefix(result.text.size());
        return result;
    }
    void end() {
        space();
        require(text.empty(), "unexpected trailing data");
    }
};

Drive drive(const std::string& s) {
    if (s == "Z") return Drive::Released;
    if (s == "L") return Drive::Low;
    if (s == "H") return Drive::High;
    require(s == "OD", "unknown drive state");
    return Drive::DrainLow;
}

struct Pad {
    std::string rail;
    unsigned mv;
    Drive reset;
    Pull bias;
    std::string strap;
};

struct Choice {
    SwapPad pad;
    unsigned af;
    Resources resources;
    unsigned cost;
    auto operator<=>(const Choice&) const = default;
};

struct Port {
    unsigned mv;
    std::array<Drive, 3> modes;
    std::vector<Choice> choices;
};

using Plan = std::map<Signal, Choice>;
struct Design {
    KiCadPcb board;
    SwapContract contract;
    std::string mcu, fpga;
    std::map<SwapPad, Pad> pads;
    std::map<Signal, Port> ports;
    Plan initial;
};

std::string standard(unsigned mv) {
    require(mv == 1800 || mv == 2500 || mv == 3300, "unsupported I/O voltage");
    return "LVCMOS"s + std::to_string(mv / 100);
}

void read_svd(Design& d, Reader r) {
    r.take("<?xml version=\"1.0\"?>");
    r.expect("<device schemaVersion=\"1.3\">");
    r.element("name");
    r.element("version");
    r.element("description");
    r.expect("<addressUnitBits>8</addressUnitBits>");
    r.expect("<width>32</width>");
    r.expect("<peripherals>");
    r.expect("<peripheral>");
    r.expect("<name>GPIO</name>");
    number(r.element("baseAddress"), 0xffffffffu);
    r.expect("<registers>");
    std::map<std::string, unsigned> resets;
    std::set<unsigned> offsets;
    while (r.take("<register>")) {
        auto pin = r.element("name");
        const auto offset = number(r.element("addressOffset"), 65535);
        const auto value = number(r.element("resetValue"), 11);
        require(offset % 4 == 0 && offsets.insert(offset).second && resets.emplace(pin, value).second,
                "duplicate or unaligned GPIO register");
        r.expect("</register>");
    }
    r.expect("</registers>");
    r.expect("</peripheral>");
    r.expect("</peripherals>");
    r.expect("<vendorExtensions>");
    r.expect("<krPins");
    d.mcu = r.attr("mcu");
    d.fpga = r.attr("fpga");
    require(d.mcu != d.fpga, "duplicate device");
    r.expect(">");
    std::map<std::string, std::pair<std::string, unsigned>> banks;
    while (r.take("<bank")) {
        auto id = r.attr("id"), rail = r.attr("rail");
        unsigned mv = number(r.attr("mv"), 3300);
        standard(mv);
        require(banks.emplace(id, std::pair{rail, mv}).second, "duplicate bank");
        r.expect("/>");
    }
    while (r.take("<pad")) {
        SwapPad id{r.attr("ref"), r.attr("pin")};
        const auto bank = banks.find(r.attr("bank"));
        require(bank != banks.end(), "unknown bank");
        unsigned bits;
        if (id.first == d.mcu) {
            const auto& pin = id.second;
            require(resets.contains(pin) && pin.size() >= 3 && pin[0] == 'P' && pin[1] >= 'A' && pin[1] <= 'Z',
                    "missing GPIO register");
            number(std::string_view(pin).substr(2), 15);
            bits = resets.at(pin);
            resets.erase(pin);
        } else {
            require(id.first == d.fpga, "unknown device");
            bits = number(r.attr("reset"), 11);
        }
        auto strap = r.attr("strap");
        require(strap == "none" || strap == "high" || strap == "low", "unknown strap");
        const auto& [rail, mv] = bank->second;
        Pad p{rail, mv, static_cast<Drive>(bits % 4), static_cast<Pull>(bits / 4), strap};
        require(d.pads.size() < 128 && d.pads.emplace(id, p).second, "duplicate pad or too many pads");
        r.expect("/>");
    }
    require(resets.empty(), "unbound GPIO register");
    while (r.take("<signal")) {
        Signal id{r.attr("ref"), r.attr("net")};
        require(letter(id.second.front()), "invalid signal");
        Port port{
            number(r.attr("mv"), 3300), {drive(r.attr("boot")), drive(r.attr("run")), drive(r.attr("sleep"))}, {}};
        standard(port.mv);
        r.expect(">");
        while (r.take("<mux")) {
            Choice c{{id.first, r.attr("pin")},
                     number(r.attr("af"), 15),
                     {r.attr("dma"), r.attr("timer"), r.attr("clock"), r.attr("serdes")},
                     number(r.attr("cost"), 1000000)};
            require(d.pads.contains(c.pad) && port.choices.size() < 64, "invalid mux pad or domain size");
            for (const auto& other : port.choices)
                require(c.pad != other.pad ||
                            (id.first == d.mcu && (c.af != other.af || c.resources != other.resources)),
                        "ambiguous mux");
            port.choices.push_back(c);
            r.expect("/>");
        }
        std::sort(port.choices.begin(), port.choices.end());
        require(!port.choices.empty() && d.ports.emplace(id, std::move(port)).second,
                "missing or duplicate signal");
        r.expect("</signal>");
    }
    r.expect("</krPins>");
    r.expect("</vendorExtensions>");
    r.expect("</device>");
    r.end();
    require(d.ports.size() == d.pads.size(), "incomplete pin catalog");
}

std::string pinmux(const Choice& c) {
    return "STM32_PINMUX('"s + c.pad.second[1] + "', " + c.pad.second.substr(2) + ", AF" + std::to_string(c.af) +
           ")";
}

void write_maps(Files& out, const Design& d, const Plan& plan) {
    out.schematic_map.clear();
    out.rust.clear();
    out.xdc.clear();
    out.pcf.clear();
    out.lpf.clear();
    out.dtsi = "&pinctrl {\n";
    for (const auto& [signal, c] : plan) {
        const auto& [ref, net] = signal;
        const auto& pin = c.pad.second;
        out.schematic_map += ref + " " + pin + " " + net + "\n";
        if (ref == d.mcu) {
            std::string resources;
            for (const auto& name : c.resources) {
                if (!resources.empty()) resources += ", ";
                resources += "\"" + name + "\"";
            }
            out.dtsi +=
                "  " + net + ": " + net + " { pinmux = <" + pinmux(c) + ">; kr,resources = " + resources + "; };\n";
            out.rust += "pub const " + net + ": (&str, u8, [&str; 4]) = (\"" + pin + "\", " + std::to_string(c.af) +
                        ", [" + resources + "]);\n";
        } else {
            const auto io = standard(d.ports.at(signal).mv);
            out.xdc += "set_property PACKAGE_PIN " + pin + " [get_ports {" + net + "}]\nset_property IOSTANDARD " +
                       io + " [get_ports {" + net + "}]\n";
            out.lpf += "LOCATE COMP \"" + net + "\" SITE \"" + pin + "\";\nIOBUF PORT \"" + net +
                       "\" IO_TYPE=" + io + ";\n";
            out.pcf += "set_io " + net + " " + pin + "\n";
        }
    }
    out.dtsi += "};\n";
}

// Parse both firmware views. A valid pair must select the same complete tuple.
Choice firmware(Reader& dt, Reader& rs, const Signal& signal) {
    const auto& [ref, net] = signal;
    require(dt.word() == net, "wrong DTS label");
    dt.expect(":");
    require(dt.word() == net, "wrong DTS node");
    dt.expect("{");
    dt.expect("pinmux");
    dt.expect("=");
    dt.expect("<STM32_PINMUX('");
    auto bank = dt.word();
    dt.expect("',");
    auto index = dt.word();
    dt.expect(",");
    dt.expect("AF");
    auto af = number(dt.word(), 15);
    dt.expect(")>;");
    dt.expect("kr,resources");
    dt.expect("=");
    Choice c{{ref, "P" + bank + index}, af, {}, 0};
    require(bank.size() == 1, "invalid pinmux");
    number(index, 15);
    rs.expect("pub const ");
    require(rs.word() == net, "wrong HAL signal");
    rs.expect(": (&str, u8, [&str; 4]) = (");
    require(rs.quoted() == c.pad.second, "HAL and DTS pins differ");
    rs.expect(",");
    require(number(rs.word(), 15) == af, "HAL and DTS functions differ");
    rs.expect(",");
    rs.expect("[");
    for (std::size_t i = 0; i < c.resources.size(); ++i) {
        if (i) {
            dt.expect(",");
            rs.expect(",");
        }
        c.resources[i] = dt.quoted();
        require(rs.quoted() == c.resources[i], "HAL and DTS resources differ");
    }
    dt.expect(";");
    dt.expect("};");
    rs.expect("]);");
    return c;
}

std::string fpga_pin(Reader& x, Reader& l, Reader& p, const std::string& net, unsigned mv) {
    auto io = standard(mv);
    auto property = [&](const std::string& name) {
        auto row = x.line();
        row.expect("set_property " + name + " ");
        auto value = row.word();
        require(row.text.starts_with(' ') || row.text.starts_with('\t'), "missing XDC separator");
        row.expect("[get_ports {" + net + "}]");
        row.end();
        return value;
    };
    auto pin = property("PACKAGE_PIN");
    require(property("IOSTANDARD") == io, "invalid XDC voltage");
    l.expect("LOCATE COMP ");
    require(l.quoted() == net, "invalid LPF signal");
    l.expect("SITE ");
    require(l.quoted() == pin, "invalid LPF site");
    l.expect(";");
    l.expect("IOBUF PORT ");
    require(l.quoted() == net, "invalid LPF port");
    l.expect("IO_TYPE=");
    require(l.word() == io, "invalid LPF voltage");
    l.expect(";");
    auto row = p.line();
    row.expect("set_io ");
    require(row.word() == net && row.word() == pin, "invalid PCF assignment");
    row.end();
    return pin;
}

Design parse(const Files& f) {
    Design d;
    read_svd(d, Reader(f.svd));
    d.contract = parse_swap_contract_json(f.contract);
    d.board = read_kicad_pcb(f.pcb);
    if (!f.change.empty()) {
        auto change = parse_swap_change_record_json(f.change);
        require(change.accepted && change.board_sha256_after == input_sha256(f.pcb), "stale PCB record");
        const auto prior = apply_swap_direction_to_pcb_text(f.pcb, change.inverse, false);
        const auto pcb = read_kicad_pcb(prior);
        const auto verified = verify_swap_permutation(pcb, d.contract, change.forward.moves);
        const auto canonical = build_swap_change_record(pcb, verified, nullptr, false);
        require(canonical.accepted && format_swap_change_record_json(canonical) == f.change,
                "inconsistent PCB record");
    }
    require(verify_swap_permutation(d.board, d.contract, {}).accepted, "invalid board contract");
    Reader x(f.xdc), l(f.lpf), p(f.pcf), dt(f.dtsi), rs(f.rust), map(f.schematic_map);
    dt.expect("&pinctrl");
    dt.expect("{");
    std::map<SwapPad, std::string> nets;
    std::set<std::string> devices;
    for (const auto& fp : d.board.footprints) {
        const bool target = fp.reference == d.mcu || fp.reference == d.fpga;
        if (target) require(!fp.locked && devices.insert(fp.reference).second, "locked or duplicate device");
        for (const auto& pad : fp.pads) {
            const auto& net = pad.net_name;
            if (d.ports.contains({d.mcu, net}) || d.ports.contains({d.fpga, net})) {
                SwapPad id{fp.reference, pad.pad_number};
                require(d.pads.contains(id) && nets.emplace(id, net).second, "unmodeled or duplicate terminal");
            } else
                require(!target, "missing signal on a target device");
        }
    }
    require(devices.size() == 2 && nets.size() == d.pads.size() && !nets.empty() &&
                nets.begin()->first.first != nets.rbegin()->first.first,
            "incomplete board");
    for (const auto& [signal, port] : d.ports) {
        const auto& [ref, net] = signal;
        const bool mcu = ref == d.mcu;
        auto c = mcu ? firmware(dt, rs, signal) : Choice{{ref, fpga_pin(x, l, p, net, port.mv)}, 0, {}, 0};
        require(nets.contains(c.pad) && nets.at(c.pad) == net, "board and manifest differ");
        auto row = map.line();
        require(row.word() == ref && row.word() == c.pad.second && row.word() == net, "stale schematic map");
        row.end();
        const auto found = std::find_if(port.choices.begin(), port.choices.end(), [&](const Choice& candidate) {
            return c.pad == candidate.pad && (!mcu || (c.af == candidate.af && c.resources == candidate.resources));
        });
        require(found != port.choices.end(), "unsupported mux or resource tuple");
        d.initial.emplace(signal, *found);
    }
    dt.expect("};");
    for (auto* input : {&x, &l, &p, &dt, &rs, &map}) input->end();
    return d;
}

struct Budget {
    Limits limits;
    std::uint64_t used = 0;
    explicit Budget(Limits l) : limits(l) { require(l.threads && l.threads <= 64, "invalid thread count"); }
    bool spend() {
        if (used == limits.nodes) return false;
        ++used;
        return true;
    }
};

struct Stop {};
void charge(Budget& b) {
    if (!b.spend()) throw Stop{};
}

Frame frame(const Design& d, const Plan& plan, unsigned phase) {
    Frame f{static_cast<Phase>(phase), {}};
    for (const auto& [id, c] : plan)
        f.outputs.emplace(c.pad, phase == 0 ? d.pads.at(c.pad).reset : d.ports.at(id).modes[phase - 1]);
    return f;
}

using Buses = std::map<std::string, std::vector<SwapPad>>;
Buses buses(const Plan& plan) {
    Buses result;
    for (const auto& [signal, c] : plan) result[signal.second].push_back(c.pad);
    return result;
}

bool conflict(Drive a, Drive b) {
    if (a == Drive::Released || b == Drive::Released) return false;
    if (a == Drive::DrainLow || b == Drive::DrainLow) return a == Drive::High || b == Drive::High;
    return true;
}

Proof fail(Proof p, Fault reason, const std::string& net, std::vector<SwapPad> pins) {
    p.fault = reason;
    p.verdict = Verdict::Fail;
    p.net = net;
    p.pins = std::move(pins);
    return p;
}

bool strap_ok(const Design& d, const std::vector<SwapPad>& pins, const Outputs& drivers, bool high) {
    bool pulled = false;
    for (const auto& id : pins) {
        const auto drive = drivers.at(id);
        if (drive != Drive::Released && (drive == Drive::High) != high) return false;
        const auto bias = d.pads.at(id).bias;
        if (bias == Pull::none) continue;
        if ((bias == Pull::up) != high) return false;
        pulled = true;
    }
    return pulled;
}

// The Item 959 proof covers the power sequence. Check each bank binding separately.
Proof power_check(const Design& d, const Power& power, Budget& b) {
    for (const auto& [id, c] : d.initial) {
        charge(b);
        const auto& pad = d.pads.at(c.pad);
        const auto& rails = power.tree.rails;
        auto it = std::find_if(rails.begin(), rails.end(), [&](const auto& r) { return r.net == pad.rail; });
        if (it == rails.end() || it->nominal_mv != static_cast<int>(pad.mv)) {
            Proof p;
            p.trace.push_back(frame(d, d.initial, 0));
            return fail(std::move(p), it == rails.end() ? Fault::Rail : Fault::Voltage, id.second, {c.pad});
        }
    }
    const auto result =
        power_tree::check(power.tree, power.intent, {b.limits.nodes - b.used, 512, b.limits.threads});
    b.used += result.nodes;
    if (result.verdict == power_tree::Verdict::Unknown) throw Stop{};
    if (result.verdict != power_tree::Verdict::VerifiedSafe) return fail({}, Fault::PowerSequence, {}, {});
    Proof ok;
    ok.verdict = Verdict::Pass;
    return ok;
}

using Key = std::tuple<std::string, std::size_t, std::string>;
std::vector<Key> keys(const Choice& c) {
    std::vector<Key> result;
    for (std::size_t i = 0; i < c.resources.size(); ++i)
        if (c.resources[i] != "_") result.emplace_back(c.pad.first, i, c.resources[i]);
    return result;
}

Proof inspect(const Design& d, const Plan& plan, Budget& b) {
    Proof result;
    const auto nets = buses(plan);
    for (unsigned phase = 0; phase < 4; ++phase) {
        charge(b);
        result.trace.push_back(frame(d, plan, phase));
        auto& now = result.trace.back().outputs;
        for (const auto& [net, pins] : nets) {
            charge(b);
            for (const auto& a : pins) {
                const auto& pad = d.pads.at(a);
                if (pad.mv != d.ports.at({a.first, net}).mv || pad.mv != d.pads.at(pins.front()).mv)
                    return fail(std::move(result), Fault::Voltage, net, pins);
                for (const auto& other : pins) {
                    if (a == other) continue;
                    if (conflict(now.at(a), now.at(other)))
                        return fail(std::move(result), Fault::Contention, net, {a, other});
                    // One device can start before the other device releases the bus.
                    if (phase && conflict(now.at(a), result.trace[phase - 1].outputs.at(other))) {
                        now.at(other) = result.trace[phase - 1].outputs.at(other);
                        return fail(std::move(result), Fault::Contention, net, {a, other});
                    }
                }
                if (!phase && pad.strap != "none" && !strap_ok(d, pins, now, pad.strap == "high"))
                    return fail(std::move(result), Fault::Strap, net, {a});
            }
        }
    }
    std::map<Key, SwapPad> owners;
    for (const auto& [signal, c] : plan)
        for (const auto& k : keys(c)) {
            auto [it, added] = owners.emplace(k, c.pad);
            if (!added) return fail(std::move(result), Fault::Resource, signal.second, {it->second, c.pad});
        }
    result.verdict = Verdict::Pass;
    return result;
}

struct Search {
    const Design& design;
    Budget& budget;
    std::set<SwapPad> occupied;
    std::set<Key> busy;
    Plan plan, best;
    Proof proof;
    std::uint64_t cost = 0;
    SwapRecord record;

    Search(const Design& d, Budget& b) : design(d), budget(b) {}

    // Branch in ID order. The first minimum is the lexicographic minimum.
    void visit(std::uint64_t sum) {
        if (!best.empty() && sum >= cost) return;
        if (plan.size() == design.ports.size()) {
            auto checked = inspect(design, plan, budget);
            if (checked.verdict != Verdict::Pass) return;
            std::vector<SwapMove> moves;
            for (const auto& [id, c] : plan) {
                const auto& from = design.initial.at(id).pad;
                if (from != c.pad) moves.push_back({from, c.pad});
            }
            auto verified = verify_swap_permutation(design.board, design.contract, moves);
            if (!verified.accepted) return;
            record = std::move(verified);
            proof = std::move(checked);
            best = plan;
            cost = sum;
            return;
        }
        const auto& [id, port] = *std::next(design.ports.begin(), static_cast<std::ptrdiff_t>(plan.size()));
        for (const auto& c : port.choices) {
            charge(budget);
            if (occupied.contains(c.pad) || design.pads.at(c.pad).mv != port.mv) continue;
            auto resources = keys(c);
            if (std::any_of(resources.begin(), resources.end(), [&](const auto& k) { return busy.contains(k); }))
                continue;
            occupied.insert(c.pad);
            busy.insert(resources.begin(), resources.end());
            plan.emplace(id, c);
            visit(sum + c.cost);
            plan.erase(id);
            for (const auto& k : resources) busy.erase(k);
            occupied.erase(c.pad);
        }
    }
};

using Entries = std::array<std::pair<const char*, const std::string*>, 10>;
Entries entries(const Files& f) {
    return {{{"board.kicad_pcb", &f.pcb},
             {"contract.json", &f.contract},
             {"schematic.map", &f.schematic_map},
             {"device.svd", &f.svd},
             {"pins.xdc", &f.xdc},
             {"pins.lpf", &f.lpf},
             {"pins.pcf", &f.pcf},
             {"pins.dtsi", &f.dtsi},
             {"pins.rs", &f.rust},
             {"change.json", &f.change}}};
}

void write_artifacts(const std::filesystem::path& stage, const Files& revision, bool include_board) {
    for (auto [name, bytes] : entries(revision)) {
        if (!include_board && bytes == &revision.pcb) continue;
        const auto file = stage / name;
        require(!std::filesystem::exists(file), "artifact already exists");
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(file, std::ios::binary);
        out << *bytes;
        out.close();
    }
}

bool replace(Files& live, const Files& from, const Files& to) {
    if (live != from || live.sha256() != from.sha256()) return false;
    auto copy = to;
    std::swap(live, copy);
    return true;
}

// Start all sources at the previous bus voltage. The native DC operating
// point then restores the capacitor charge before the next Euler step.
std::pair<double, double> advance(const Design& d, const std::vector<SwapPad>& pins, const Outputs& outputs,
                                  double previous, const Timing& t, unsigned threads) {
    std::ostringstream deck;
    deck.imbue(std::locale::classic());
    const double supply = d.pads.at(pins.front()).mv / 1000.0;
    deck << std::setprecision(17) << "* Pad bus\nCbus bus 0 " << t.capacitance_pf << "p\n";
    unsigned sources = 0, high = 0, low = 0;
    auto branch = [&](double v, unsigned resistance) {
        ++sources;
        deck << "V" << sources << " n" << sources << " 0 pulse(" << previous << ' ' << v << " 0 0.1n 0.1n "
             << 2 * t.quantum_ns << "n " << 4 * t.quantum_ns << "n)\nR" << sources << " n" << sources << " bus "
             << resistance << '\n';
    };
    for (const auto& id : pins) {
        const auto mode = outputs.at(id);
        if (mode != Drive::Released) {
            if (mode == Drive::High)
                ++high;
            else
                ++low;
            branch(mode == Drive::High ? supply : 0, t.driver_ohm);
        }
        auto bias = d.pads.at(id).bias;
        if (bias != Pull::none) branch(bias == Pull::up ? supply : 0, t.pull_ohm);
    }
    if (!sources) branch(previous, 1000000000);
    deck << ".probe bus\n.tran " << t.quantum_ns << "n " << t.quantum_ns << "n\n.end\n";
    PreparedSpice arena(deck.str(), {}, threads);
    TransientRecord rec;
    if (!arena.run({}, &rec).passed || rec.time_s.size() != 2) throw Stop{};
    const auto& volts = rec.volts.at("bus");
    if (volts.size() != 2 || !std::isfinite(volts.back()) || std::abs(volts.front() - previous) > 1e-8)
        throw Stop{};
    const auto v = volts.back();
    // Exclude pull current and capacitive charging from the direct driver path.
    const double amps = std::min(high * std::max(0.0, supply - v), low * std::max(0.0, v)) / t.driver_ohm;
    return {v, 1000 * amps};
}
} // namespace

std::string Files::sha256() const {
    std::string manifest;
    for (auto [name, bytes] : entries(*this)) manifest += std::string(name) + " " + input_sha256(*bytes) + "\n";
    return input_sha256(manifest);
}

Transaction::Transaction(Files a, Files b) : original(std::move(a)), proposed(std::move(b)) {
}
bool Transaction::apply(Files& live) const {
    return replace(live, original, proposed);
}
bool Transaction::revert(Files& live) const {
    return replace(live, proposed, original);
}

void Transaction::publish(const std::filesystem::path& destination) const {
    namespace fs = std::filesystem;
    auto stage = destination;
    stage += ".staging";
    require(!fs::exists(destination) && fs::create_directory(stage), "destination or stage exists");
    try {
        write_artifacts(stage, proposed, true);
        fs::rename(stage, destination);
    } catch (...) {
        std::error_code ignored;
        fs::remove_all(stage, ignored);
        throw;
    }
}

SwapSchematicApproval Transaction::publish_project(const std::filesystem::path& source_board,
                                                   const std::filesystem::path& destination,
                                                   const SwapSchematicApproval& approval,
                                                   const SwapSchematicVerifier& verify) const {
    require(static_cast<bool>(verify), "missing project checks");
    const bool forward = approval.change_json == proposed.change;
    const auto& target = forward ? proposed : original;
    const auto change = parse_swap_change_record_json(approval.change_json);
    require(change.board_sha256_before == input_sha256(forward ? original.pcb : proposed.pcb) &&
                change.board_sha256_after == input_sha256(target.pcb),
            "wrong revision for approval");
    return apply_swap_to_schematic(source_board, destination, original.contract, approval, [&](const auto& board) {
        write_artifacts(board.parent_path(), target, false);
        const auto checks = verify(board);
        for (auto [name, bytes] : entries(target)) {
            if (bytes == &target.pcb) continue;
            const auto file = board.parent_path() / name;
            require(std::filesystem::is_regular_file(std::filesystem::symlink_status(file)) &&
                        std::filesystem::file_size(file) == bytes->size(),
                    "missing or modified artifact");
            std::ifstream in(file, std::ios::binary);
            require(in.good() && std::equal(bytes->begin(), bytes->end(), std::istreambuf_iterator<char>(in),
                                            std::istreambuf_iterator<char>()),
                    "artifact changed during checks");
        }
        return checks;
    });
}

PadStates pad_states(const Files& f, const Power& power, Phase phase) {
    require(phase <= Phase::Sleep && prove(f, power).verdict == Verdict::Pass, "unverified pad state");
    const auto d = parse(f);
    const auto states = frame(d, d.initial, static_cast<unsigned>(phase));
    PadStates pads;
    for (const auto& [signal, choice] : d.initial) {
        const auto& pad = d.pads.at(choice.pad);
        PadState state{signal.second, pad.rail, pad.mv, states.outputs.at(choice.pad), std::nullopt};
        if (pad.bias != Pull::none) state.pull_up = pad.bias == Pull::up;
        pads.emplace(choice.pad, state);
    }
    return pads;
}

Proof prove(const Files& f, const Power& power, Limits limits) {
    const auto d = parse(f);
    Budget b(limits);
    Proof p;
    try {
        p = power_check(d, power, b);
        if (p.verdict == Verdict::Pass) p = inspect(d, d.initial, b);
    } catch (Stop&) {
        p = {};
    }
    p.nodes = b.used;
    return p;
}

Solution synthesize(const Files& f, const Power& power, Limits limits) {
    const auto d = parse(f);
    Budget b(limits);
    Solution solution;
    try {
        solution.proof = power_check(d, power, b);
        if (solution.proof.verdict == Verdict::Pass) {
            Search search(d, b);
            search.visit(0);
            if (search.best.empty())
                solution.proof = fail({}, Fault::Infeasible, {}, {});
            else {
                auto out = f;
                const auto change = build_swap_change_record(d.board, search.record, &out.pcb, false);
                require(change.accepted, "irreversible board edit");
                out.change = format_swap_change_record_json(change);
                write_maps(out, d, search.best);
                require(parse(out).initial == search.best, "artifact round trip failed");
                solution.transaction = Transaction(f, std::move(out));
                solution.escape_cost = search.cost;
                solution.proof = std::move(search.proof);
            }
        }
    } catch (Stop&) {
        solution = {};
    }
    solution.proof.nodes = b.used;
    return solution;
}

Run simulate(const Files& f, const Power& power, Timing t, Limits limits, const Step& step) {
    const auto d = parse(f);
    require(t.quantum_ns && t.quantum_ns <= 1000000 && t.capacitance_pf && t.capacitance_pf <= 1000000 &&
                t.driver_ohm && t.driver_ohm <= 1000000 && t.pull_ohm && t.pull_ohm <= 10000000,
            "invalid bus parameters");
    for (auto n : t.ticks) require(n && n <= 4096, "invalid phase duration");
    Budget b(limits);
    Run run;
    try {
        run.proof = power_check(d, power, b);
        if (run.proof.verdict == Verdict::Pass) {
            run.proof = inspect(d, d.initial, b);
            const auto nets = buses(d.initial);
            Voltages previous;
            for (const auto& [net, pins] : nets) previous[net] = 0;
            std::uint64_t time = 0;
            for (unsigned phase = 0; phase < 4; ++phase) {
                const auto expected = frame(d, d.initial, phase);
                for (unsigned i = 0; i < t.ticks[phase]; ++i) {
                    charge(b);
                    auto actual = expected;
                    if (step) {
                        actual.outputs = step(time, expected, previous);
                        const bool allowed =
                            actual.outputs.size() == expected.outputs.size() &&
                            std::all_of(actual.outputs.begin(), actual.outputs.end(), [&](const auto& entry) {
                                const auto& [pin, mode] = entry;
                                return expected.outputs.contains(pin) &&
                                       (expected.outputs.at(pin) == mode || (phase && mode == Drive::Released));
                            });
                        if (!allowed) {
                            run.proof = fail({}, Fault::Model, {}, {});
                            run.proof.trace.push_back(actual);
                            run.proof.nodes = b.used;
                            return run;
                        }
                    }
                    time += t.quantum_ns;
                    Sample sample{time, actual, {}, {}};
                    for (const auto& [net, pins] : nets) {
                        charge(b);
                        auto [v, ma] = advance(d, pins, actual.outputs, previous.at(net), t, limits.threads);
                        sample.volts[net] = v;
                        sample.shoot_through_ma[net] = ma;
                        run.peak_ma = std::max(run.peak_ma, ma);
                        if (!phase && i + 1 == t.ticks[0] && run.proof.verdict == Verdict::Pass) {
                            for (const auto& pin : pins) {
                                const auto& pad = d.pads.at(pin);
                                const double ratio = v * 1000 / pad.mv;
                                if ((pad.strap == "high" && ratio < 0.7) || (pad.strap == "low" && ratio > 0.3)) {
                                    run.proof = fail({}, Fault::Strap, net, {pin});
                                    run.proof.trace.push_back(actual);
                                    break;
                                }
                            }
                        }
                    }
                    previous = sample.volts;
                    run.samples.push_back(std::move(sample));
                }
            }
        }
    } catch (Stop&) {
        run.proof = {};
    }
    run.proof.nodes = b.used;
    return run;
}

} // namespace kr::cosynth

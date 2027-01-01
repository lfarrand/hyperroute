// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/boundary_scan_ict_proof.hpp"

#include <algorithm>
#include <bit>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr::scan {
namespace {

using cosynth::Drive;
using Pins = std::map<std::string, SwapPad>;
using Levels = std::map<std::string, bool>;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

char bit(bool high) { return high ? '1' : '0'; }

bool known(const Cell& cell) {
    const auto& t = cell.type;
    return (t.starts_with("BC_") || t.starts_with("AC_")) && t.size() == 4 && t[3] >= '1' && t[3] <= '7' &&
           (cell.safe == "X" || cell.safe == "0" || cell.safe == "1");
}

bool control(const Cell& cell) {
    return known(cell) && cell.port == "*" && cell.control < 0 &&
           (cell.function == "CONTROL" || cell.function == "CONTROLR");
}

struct Output {
    std::size_t data, enable;
    char disable;
};

struct Layout {
    std::string preload, test, idle;
    std::set<std::string> devices, ac;
    std::map<SwapPad, Output> outputs;
    std::map<SwapPad, std::size_t> inputs;
    std::map<std::size_t, SwapPad> fixed;
    std::map<std::string, std::vector<SwapPad>> nets, sources;
    std::map<std::string, TestContact> probes;
};

std::string instruction(const Register& reg, const std::string& name) {
    const auto it = reg.opcodes.find(name);
    require(it != reg.opcodes.end() && it->second.size() == static_cast<std::size_t>(reg.ir_length) &&
                it->second.find_first_not_of("01") == std::string::npos,
            "Missing or ambiguous instruction " + name);
    require(it->second.find('0') != std::string::npos, "Reserved BYPASS instruction");
    for (const auto& [other, code] : reg.opcodes)
        if (other != name && !(name == "PRELOAD" && other == "SAMPLE"))
            require(code != it->second, "Conflicting opcode for " + name);
    return {it->second.rbegin(), it->second.rend()};
}

void bind_device(Layout& l, const Board& b, const Device& device) {
    const auto& ref = device.ref;
    require(l.devices.insert(ref).second, "Duplicate chain reference");
    const auto reg = parse_bsdl(device.bsdl);
    const auto pre = instruction(reg, "PRELOAD");
    const bool pulse = std::any_of(b.pads.begin(), b.pads.end(), [&](const auto& entry) {
        return entry.first.first == ref && l.ac.contains(entry.second.net);
    });
    const auto test = instruction(reg, pulse ? "EXTEST_PULSE" : "EXTEST");
    l.preload += pre;
    l.test += test;
    const auto start = l.idle.size();
    l.idle.append(reg.length, '0');
    std::set<std::string> accounted;
    std::map<int, int> disables;
    for (int i = 0; i < reg.length; ++i) {
        const auto pos = start + i;
        const auto it = reg.cells.find(i);
        if (it == reg.cells.end()) {
            l.fixed.emplace(pos, SwapPad{ref, "#" + std::to_string(i)});
            continue;
        }
        const auto& c = it->second;
        const SwapPad id{ref, c.pin};
        if (c.safe == "1") l.idle[pos] = '1';
        l.fixed.emplace(pos, id);
        if (c.pin.empty()) {
            require(control(c) || c.function == "INTERNAL", "Unbound boundary output");
            continue;
        }
        require(b.pads.contains(id), "Missing schematic pin " + ref + "." + c.pin);
        const auto& net = b.pads.at(id).net;
        const bool ac = c.type.starts_with("AC_");
        const bool valid = known(c) && !b.isolated.contains(id) && ac == l.ac.contains(net);
        const bool bidir = c.function == "BIDIR";
        if (valid && (bidir || c.function == "INPUT" || c.function == "OBSERVE_ONLY"))
            require(l.inputs.emplace(id, pos).second, "Duplicate capture cell");
        if (!bidir && c.function != "OUTPUT3" && c.function != "OUTPUT2") continue;
        require(accounted.insert(c.pin).second && reg.modes.at(c.pin) != "IN", "Invalid output binding");
        // A two-state output can only hold a declared actuator at its safe level.
        if (c.function == "OUTPUT2") {
            require(valid && !ac && c.control < 0 && b.clamps.contains(net) &&
                        c.safe == std::string(1, bit(b.clamps.at(net))),
                    "Uncontrolled two-state output");
            l.outputs.emplace(id, Output{pos, pos, 'X'});
            continue;
        }
        const auto gate = reg.cells.find(c.control);
        require(gate != reg.cells.end() && control(gate->second) && c.result == "Z",
                "No verified high-impedance state for " + ref + "." + c.pin);
        const auto enable = start + c.control;
        require(!disables.contains(c.control) || disables.at(c.control) == c.disable,
                "Conflicting disable levels");
        disables[c.control] = c.disable;
        l.fixed[enable] = id;
        if (valid) l.outputs.emplace(id, Output{pos, enable, bit(c.disable)});
    }
    // A control can follow its output. Apply disable values after all safe defaults.
    for (const auto& [gate, value] : disables) l.idle[start + gate] = bit(value);
    // A shared enable cannot be released for only one member. Lock the group.
    std::map<int, unsigned> uses;
    for (const auto& [i, c] : reg.cells)
        if (c.control >= 0) ++uses[c.control];
    for (const auto& [pin, mode] : reg.modes) {
        const SwapPad id{ref, pin};
        require(b.pads.contains(id), "Missing package pin " + ref + "." + pin);
        if (mode == "IN") require(b.pads.at(id).owner == Drive::Released, "Input has a functional driver");
        if (mode != "IN" && !b.isolated.contains(id))
            require(accounted.contains(pin), "Missing output definition for " + ref + "." + pin);
        if (!l.outputs.contains(id)) continue;
        const auto& out = l.outputs.at(id);
        if (out.disable == 'X') continue;
        if (uses.at(static_cast<int>(out.enable - start)) != 1) {
            l.outputs.erase(id);
            continue;
        }
        l.fixed.erase(out.data);
        l.fixed.erase(out.enable);
    }
    for (const auto& [id, pad] : b.pads)
        if (id.first == ref) require(reg.modes.contains(id.second), "Pin absent from package " + id.second);
}

bool powered(const Board& b, const SwapPad& id) { return b.powered.contains(b.pads.at(id).rail); }

Layout layout(const Board& b) {
    Layout l;
    require(!b.chain.empty() && !b.pads.empty(), "Empty test model");
    for (const auto& [id, p] : b.pads) {
        require(!p.net.empty() && !p.rail.empty() && p.mv && !id.first.empty() && !id.second.empty(),
                "Incomplete pad model");
        if (!b.isolated.contains(id)) l.nets[p.net].push_back(id);
    }
    for (const auto& id : b.isolated) require(b.pads.contains(id), "Unknown isolation pin");
    for (const auto& id : b.permit) require(b.pads.contains(id), "Unknown drive pin");
    for (const auto& [net, high] : b.clamps) require(l.nets.contains(net), "Unknown actuator net");
    for (const auto& [a, n] : b.differential)
        for (const auto& net : {a, n})
            require(l.nets.contains(net) && !b.clamps.contains(net) && l.ac.insert(net).second, "Invalid AC pair");
    for (const auto& device : b.chain) bind_device(l, b, device);
    std::set<std::size_t> channels;
    for (const auto& c : b.contacts) {
        if (!c.rejection.empty() || !c.pin || !l.nets.contains(c.net) || l.ac.contains(c.net)) continue;
        require(!c.site.empty() && channels.insert(c.pin).second, "Invalid ICT contact");
        l.probes.try_emplace(c.net, c);
    }
    for (const auto& [id, out] : l.outputs) {
        const auto& pad = b.pads.at(id);
        if (!b.permit.contains(id) || b.clamps.contains(pad.net) || pad.owner != Drive::Released) continue;
        bool observed = l.probes.contains(pad.net), compatible = true;
        for (const auto& other : l.nets.at(pad.net)) {
            const auto& p = b.pads.at(other);
            compatible &= powered(b, other) && pad.mv == p.mv && p.owner == Drive::Released;
            observed |= other != id && l.inputs.contains(other);
        }
        if (observed && compatible) l.sources[pad.net].push_back(id);
    }
    for (const auto& [a, n] : b.differential) {
        // Keep only complete differential transmitters on the same device.
        auto& pos = l.sources[a];
        auto& neg = l.sources[n];
        auto unmatched = [](const auto& pins, const auto& id) {
            return std::none_of(pins.begin(), pins.end(), [&](const auto& pin) { return pin.first == id.first; });
        };
        std::erase_if(pos, [&](const auto& id) { return unmatched(neg, id); });
        std::erase_if(neg, [&](const auto& id) { return unmatched(pos, id); });
        if (pos.empty() || neg.empty()) {
            l.sources.erase(a);
            l.sources.erase(n);
        }
    }
    return l;
}

struct State {
    Pins drivers;
    Levels levels;
};

// Resolve the physical outputs, independently of the generator's source choices.
// For each net the union of both endpoint driver sets covers all UPDATE skew.
// A single driver may change data and enable in either order. Its voltage
// range is invariant. An actuator must also be safe when the output floats.
State resolve(const Board& b, const Layout& l, const std::string& bits, const State& previous, std::size_t index,
              std::size_t step) {
    const bool active = !bits.empty();
    State state;
    auto reject = [&](const std::string& net, const SwapPad& pin, const char* reason) {
        throw Failure{index, step, net, pin, reason};
    };
    for (const auto& [net, pins] : l.nets) {
        std::optional<bool> bias;
        for (const auto& id : pins) {
            const auto& p = b.pads.at(id);
            if (p.pull_up) {
                if (bias && bias != p.pull_up) reject(net, id, "opposed pulls");
                bias = p.pull_up;
            }
            // EXTEST disconnects the system driver, even for a masked pad.
            Drive drive = active && l.devices.contains(id.first) ? Drive::Released : p.owner;
            if (active && l.outputs.contains(id)) {
                const auto& o = l.outputs.at(id);
                if (bits[o.enable] != o.disable) {
                    if (b.clamps.contains(net) && o.disable != 'X') reject(net, id, "actuator enabled");
                    if (!b.permit.contains(id) || p.owner != Drive::Released) reject(net, id, "no scan ownership");
                    drive = bits[o.data] == '1' ? Drive::High : Drive::Low;
                }
            }
            if (drive == Drive::Released) continue;
            if (!state.drivers.emplace(net, id).second) reject(net, id, "multiple drivers");
            state.levels[net] = drive == Drive::High;
        }
        const auto driver = state.drivers.find(net);
        if (driver != state.drivers.end() && previous.drivers.contains(net) &&
            previous.drivers.at(net) != driver->second)
            reject(net, driver->second, "handoff without release");
        if (driver != state.drivers.end() || bias) {
            const auto& source = driver != state.drivers.end() ? driver->second : pins.front();
            for (const auto& id : pins) {
                if (!powered(b, id)) reject(net, id, "unpowered rail");
                if (b.pads.at(id).mv != b.pads.at(source).mv) reject(net, id, "voltage domain mismatch");
            }
        }
        if (b.clamps.contains(net)) {
            const auto required = b.clamps.at(net);
            if (driver == state.drivers.end() ? bias != required : state.levels.at(net) != required)
                reject(net, pins.front(), "unsafe actuator level");
        }
    }
    for (const auto& [a, n] : b.differential) {
        if (!state.levels.contains(a) && !state.levels.contains(n)) continue;
        if (!state.levels.contains(a) || !state.levels.contains(n) || state.levels.at(a) == state.levels.at(n) ||
            state.drivers.at(a).first != state.drivers.at(n).first)
            reject(a, l.nets.at(a).front(), "invalid differential drive");
    }
    return state;
}

Levels capture(const Layout& l, const State& state, Witness& w) {
    Levels observed;
    for (const auto& [net, source] : state.drivers) {
        if (!l.outputs.contains(source)) continue;
        const auto high = state.levels.at(net);
        for (const auto& id : l.nets.at(net)) {
            if (id == source || !l.inputs.contains(id)) continue;
            const auto pos = l.inputs.at(id);
            w.expected[pos] = bit(high);
            w.mask[pos] = '1';
            observed[net] = high;
        }
        if (l.probes.contains(net)) {
            const auto& c = l.probes.at(net);
            w.probes.push_back({net, c.site, c.pin, high});
            observed[net] = high;
        }
    }
    return observed;
}

// Stuck-at faults need the opposite captured level. An ideal bridge forces
// equality, so one simultaneous observation of unequal levels detects it.
void coverage(Proof& proof, const Layout& l, const std::vector<Levels>& rows) {
    for (const auto& [net, pins] : l.nets)
        if (!l.sources.contains(net)) proof.excluded.push_back(net);
    for (const auto& [net, sources] : l.sources) {
        for (bool high : {false, true})
            proof.stuck_at += std::any_of(rows.begin(), rows.end(), [&](const auto& row) {
                return row.contains(net) && row.at(net) != high;
            });
        for (const auto& other : proof.accessible)
            proof.bridges += std::any_of(rows.begin(), rows.end(), [&](const auto& row) {
                return row.contains(net) && row.contains(other) && row.at(net) != row.at(other);
            });
        proof.accessible.push_back(net);
    }
}

Proof replay(const Board& b, const Layout& l, const std::vector<Scan>& scans) {
    Proof proof;
    std::vector<Levels> rows;
    try {
        auto state = resolve(b, l, {}, {}, 0, 0);
        for (std::size_t i = 0; i < scans.size(); ++i) {
            const auto& s = scans[i];
            const bool ir = i == 0 || i == 2;
            const auto& target = ir ? (i == 0 ? l.preload : l.test) : l.idle;
            if (s.instruction != ir || s.tdi.size() != target.size() ||
                s.tdi.find_first_not_of("01") != s.tdi.npos)
                throw Failure{i, proof.steps, {}, {}, "invalid scan"};
            Witness w{};
            w.capture = proof.steps++;
            w.expected.assign(target.size(), '0');
            w.mask = w.expected;
            w.drivers = state.drivers;
            w.levels = state.levels;
            if (i >= 3) rows.push_back(capture(l, state, w));
            // CAPTURE and each SHIFT change only the serial stage. Induction
            // on the number of clocks leaves the pad latches at w.drivers.
            // After exactly N shifts, bit k holds the kth serial input.
            proof.steps += s.tdi.size();
            w.update = proof.steps++;
            if (ir && s.tdi != target) throw Failure{i, w.update, {}, {}, "wrong instruction"};
            if (!ir) {
                for (const auto& [pos, id] : l.fixed) {
                    if (s.tdi[pos] == l.idle[pos]) continue;
                    const auto pad = b.pads.find(id);
                    throw Failure{i, w.update, pad == b.pads.end() ? "" : pad->second.net, id, "masked cell"};
                }
            }
            if (!ir && (i == 1 || i + 1 == scans.size()) && s.tdi != l.idle) {
                for (const auto& [id, o] : l.outputs)
                    if (s.tdi[o.data] != l.idle[o.data] || s.tdi[o.enable] != l.idle[o.enable])
                        throw Failure{i, w.update, b.pads.at(id).net, id, "missing release frame"};
            }
            if (i >= 2) {
                state = resolve(b, l, ir ? l.idle : s.tdi, state, i, w.update);
                // EXTEST_PULSE inverts the selected pair and restores it.
                // The same driver set, domains and guards apply on both edges.
                w.pulse = !ir && !l.ac.empty();
                if (w.pulse) {
                    auto inverted = s.tdi;
                    for (const auto& [net, id] : state.drivers) {
                        if (!l.ac.contains(net) || !l.outputs.contains(id)) continue;
                        const auto& output = l.outputs.at(id);
                        inverted[output.data] = bit(!state.levels.at(net));
                    }
                    const auto edge = resolve(b, l, inverted, state, i, proof.steps++);
                    state = resolve(b, l, s.tdi, edge, i, proof.steps++);
                }
            }
            proof.trace.push_back(std::move(w));
        }
        if (scans.size() < 4) throw Failure{scans.size(), proof.steps, {}, {}, "incomplete sequence"};
        coverage(proof, l, rows);
    } catch (const Failure& failure) {
        proof.failure = failure;
    }
    return proof;
}

std::string hex(const std::string& bits) {
    std::string out((bits.size() + 3) / 4, '0');
    for (std::size_t i = 0; i < bits.size(); i += 4) {
        unsigned value = 0;
        for (std::size_t k = 0; k < 4 && i + k < bits.size(); ++k)
            if (bits[i + k] == '1') value |= 1u << k;
        out[out.size() - 1 - i / 4] = "0123456789ABCDEF"[value];
    }
    return out;
}

std::string quote(const std::string& s) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    for (const unsigned char c : s) require(c >= 32 && c <= 126, "Non-ASCII fixture identifier");
    out << std::quoted(s);
    return out.str();
}

void emit(Program& p) {
    std::ostringstream svf, jam, json;
    for (auto* stream : {&svf, &jam, &json}) stream->imbue(std::locale::classic());
    svf << "ENDIR IDLE;\nENDDR IDLE;\n";
    jam << "ACTION TEST = VERIFY;\nPROCEDURE VERIFY;\nBOOLEAN MATCHED;\nBOOLEAN FAILED = 0;\n";
    json << "{\"steps\":" << p.proof.steps << ",\"stuck_at\":" << p.proof.stuck_at
         << ",\"bridges\":" << p.proof.bridges << ",\"accessible\":[";
    for (std::size_t i = 0; i < p.proof.accessible.size(); ++i)
        json << (i ? "," : "") << quote(p.proof.accessible[i]);
    json << "],\"excluded\":[";
    for (std::size_t i = 0; i < p.proof.excluded.size(); ++i) json << (i ? "," : "") << quote(p.proof.excluded[i]);
    json << "],\"scans\":[";
    for (std::size_t i = 0; i < p.scans.size(); ++i) {
        const auto& s = p.scans[i];
        const auto& w = p.proof.trace[i];
        const auto data = hex(s.tdi), expected = hex(w.expected), mask = hex(w.mask);
        svf << (s.instruction ? "SIR " : "SDR ") << s.tdi.size() << " TDI (" << data << ")";
        jam << (s.instruction ? "IRSCAN " : "DRSCAN ") << s.tdi.size() << ", $" << data;
        if (w.mask.find('1') != w.mask.npos) {
            svf << " TDO (" << expected << ") MASK (" << mask << ")";
            jam << ", COMPARE $" << expected << ", $" << mask << ", MATCHED;\nIF !MATCHED THEN FAILED = 1";
        }
        svf << ";\n";
        jam << ";\n";
        if (w.pulse) {
            svf << "RUNTEST IDLE 2 TCK ENDSTATE IDLE;\n";
            jam << "WAIT IDLE, 2 CYCLES;\n";
        }
        json << (i ? "," : "") << "{\"register\":\"" << (s.instruction ? "IR" : "DR")
             << "\",\"tdi\":" << quote(s.tdi) << ",\"tdo\":" << quote(w.expected) << ",\"mask\":" << quote(w.mask)
             << ",\"capture\":" << w.capture << ",\"shifts\":" << s.tdi.size() << ",\"update\":" << w.update
             << ",\"pulse_clocks\":" << (w.pulse ? 2 : 0) << ",\"drivers\":[";
        bool comma = false;
        for (const auto& [net, pin] : w.drivers) {
            json << (comma ? "," : "") << "[" << quote(net) << "," << quote(pin.first) << "," << quote(pin.second)
                 << "," << bit(w.levels.at(net)) << "]";
            comma = true;
        }
        json << "],\"ict\":[";
        comma = false;
        for (const auto& c : w.probes) {
            json << (comma ? "," : "") << "{\"net\":" << quote(c.net) << ",\"site\":" << quote(c.site)
                 << ",\"pin\":" << c.pin << ",\"expected\":" << bit(c.high) << "}";
            comma = true;
        }
        json << "]}";
    }
    json << "]}\n";
    jam << "IF FAILED THEN EXIT 1;\nEXIT 0;\nENDPROC;\n";
    p.svf = svf.str();
    p.stapl = jam.str();
    p.json = json.str();
}

} // namespace

Proof check(const Board& b, const std::vector<Scan>& scans) { return replay(b, layout(b), scans); }

Program generate(const Board& b) {
    const auto l = layout(b);
    Program p;
    p.scans = {{true, l.preload}, {false, l.idle}, {true, l.test}};
    // Give each independent net a unique binary column. Both uniform
    // patterns test stuck faults. Swap owners only after a full release.
    std::map<std::string, std::string> negative;
    for (const auto& [a, n] : b.differential) negative.emplace(n, a);
    std::map<std::string, std::size_t> columns;
    std::size_t rounds = 0;
    for (const auto& [net, ids] : l.sources) {
        if (!negative.contains(net)) columns.emplace(net, columns.size());
        rounds = std::max(rounds, ids.size());
    }
    for (std::size_t r = 0; r < rounds; ++r) {
        const auto count = 2u + std::bit_width(columns.size() - 1);
        for (unsigned k = 0; k < count; ++k) {
            auto bits = l.idle;
            for (const auto& [net, ids] : l.sources) {
                const auto& o = l.outputs.at(ids[r % ids.size()]);
                const bool invert = negative.contains(net);
                const auto column = columns.at(invert ? negative.at(net) : net);
                const bool high = k < 2 ? k == 1 : ((column >> (k - 2)) & 1u) != 0;
                bits[o.data] = bit(high != invert);
                bits[o.enable] = bit(o.disable == '0');
            }
            p.scans.push_back({false, std::move(bits)});
        }
        p.scans.push_back({false, l.idle});
    }
    if (!rounds) p.scans.push_back({false, l.idle});
    p.proof = check(b, p.scans);
    if (!p.proof.failure) emit(p);
    return p;
}

} // namespace kr::scan

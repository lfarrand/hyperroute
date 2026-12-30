// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_schematic_copilot.hpp"

#include "aperture_check.hpp"
#include "kr/current_infer.hpp"
#include "kr/part_data.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <set>
#include <stdexcept>
#include <sstream>

namespace kr {
namespace {
using Op = SchematicPatchProposal::Operation;
using Kind = Op::Kind;
using Ops = std::vector<Op>;
using Point = CopilotContact;
using Series = FeedbackIntent::Series;
using detail::plot_json_string;
constexpr double grid = 1.27;

std::string number(double value) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(12) << value;
    return s.str();
}

// IEC 60063 nominal values, in ohms. Keep the tabulated exceptions.
std::vector<double> preferred(Series series) {
    constexpr int e24[] = {10,11,12,13,15,16,18,20,22,24,27,30,33,36,39,43,47,51,56,62,68,75,82,91};
    constexpr int e96[] = {
        100,102,105,107,110,113,115,118,121,124,127,130,133,137,140,143,
        147,150,154,158,162,165,169,174,178,182,187,191,196,200,205,210,
        215,221,226,232,237,243,249,255,261,267,274,280,287,294,301,309,
        316,324,332,340,348,357,365,374,383,392,402,412,422,432,442,453,
        464,475,487,499,511,523,536,549,562,576,590,604,619,634,649,665,
        681,698,715,732,750,768,787,806,825,845,866,887,909,931,953,976};
    std::vector<double> result;
    for (int decade = 1; decade <= 100000; decade *= 10) {
        if (series == Series::e24) {
            for (int code : e24) result.push_back(code * decade);
        } else {
            for (int code : e96) result.push_back(code * decade / 10.0);
        }
    }
    return result;
}

struct Pin {
    CopilotCitation id;
    std::string name, type;
    Point at;
};

struct Part {
    std::string ref, a, b, value;
    double ohm, farad;
    Point center;

    bool between(const std::string& x, const std::string& y) const {
        return !x.empty() && !y.empty() && x != y && ((x == a && y == b) || (x == b && y == a));
    }
};

struct Circuit {
    std::string sheet_sha256;
    std::map<CopilotPin, Pin> pins;
    std::map<CopilotPin, std::string> connections;
    std::vector<Point> contacts;
    std::map<std::string, std::string> values;
    std::map<std::string, int> degree;
    std::vector<Part> parts;
    std::vector<CopilotCitation> rows;

    Circuit(const SchematicEditor& editor, const SchematicIntent& intent) {
        const auto& root = intent.root;
        if (!intent.contacts) throw std::invalid_argument("Supply a sheet contact resolver.");
        const auto points = intent.contacts(editor.files().at(root));
        for (const auto& [key, at] : points) {
            if (!std::isfinite(at.x_mm) || !std::isfinite(at.y_mm)) throw std::invalid_argument("Invalid contact.");
            contacts.push_back(at);
        }
        const auto netlist = extract_schematic_netlist_memory(root, editor.files());
        sheet_sha256 = netlist.root_sha256;
        for (const auto& c : netlist.components) {
            for (const auto& p : c.pins) connections[{c.reference, p.number}] = p.net_name;
            values[c.reference] = c.value;
            if (c.dnp) continue;
            Point center{};
            for (const auto& p : c.pins) {
                CopilotPin key{c.reference, p.number};
                auto at = points.find(key);
                if (!p.net_name.empty()) ++degree[p.net_name];
                CopilotCitation id{c.reference, p.number, p.net_name};
                if (c.sheetfile != root) continue;
                if (at == points.end()) throw std::invalid_argument("Missing root sheet contact for " + c.reference);
                const auto contact = at->second;
                pins.emplace(key, Pin{id, p.name, p.electrical_type, contact});
                if (!p.net_name.empty()) rows.push_back(id);
                center.x_mm += contact.x_mm * 0.5;
                center.y_mm += contact.y_mm * 0.5;
            }
            if (c.pins.size() != 2 || c.sheetfile != root) continue;
            auto text = c.value;
            // Accept a separated SI unit without joining a tolerance or voltage rating.
            const auto space = text.find(' ');
            if (space != std::string::npos && space + 1 < text.size() &&
                std::string_view("npukM").find(text[space + 1]) != std::string_view::npos) text.erase(space, 1);
            const auto v = parse_passive_value(text, c.reference).value_or(ParsedPassiveValue{});
            parts.push_back({c.reference, c.pins[0].net_name, c.pins[1].net_name, c.value,
                             c.reference.starts_with('R') ? v.resistance_ohm.value_or(0) : 0,
                             c.reference.starts_with('C') ? v.capacitance_f.value_or(0) : 0, center});
        }
    }

    // Labels must refer to existing named nets, never to generated pad names.
    Ops shunt(const Pin& pin, const std::string& other, char prefix, const std::string& value) const {
        for (const auto& net : {pin.id.net, other}) {
            if (!degree.contains(net) || net.starts_with("Net-(") || net == "/" ||
                net.find('/', 1) != std::string::npos) return {};
        }
        if (pin.id.net == other) return {};
        std::string ref;
        for (int i = 1; ; ++i) {
            ref = std::string(1, prefix) + std::to_string(i);
            if (!values.contains(ref)) break;
        }
        const double y = std::round(pin.at.y_mm / grid) * grid;
        double x = 0;
        for (int offset : {5, -5, 7, -7}) {
            const double candidate = (std::round(pin.at.x_mm / grid) + offset) * grid;
            const bool occupied = std::any_of(contacts.begin(), contacts.end(), [&](Point at) {
                const double dx = std::abs(at.x_mm - candidate), dy = std::abs(at.y_mm - y);
                return prefix == 'D' ? dx < 4.5 * grid && dy < 2 * grid : dx < 2 * grid && dy < 4.5 * grid;
            });
            if (!occupied && candidate > 4 * grid) {
                x = candidate;
                break;
            }
        }
        if (!x || y <= 4 * grid) return {};
        Ops ops{{Kind::add_symbol, ref, value, x, y}};
        for (double sign : {-1., 1.}) {
            const double dx = prefix == 'D' ? grid * sign : 0;
            const double dy = prefix == 'D' ? 0 : grid * sign;
            ops.push_back({Kind::add_wire, {}, {}, x + 3 * dx, y + 3 * dy, x + 4 * dx, y + 4 * dy});
            ops.push_back({Kind::add_net_label, {}, sign < 0 ? pin.id.net : other, x + 4 * dx, y + 4 * dy});
        }
        return ops;
    }
};

SchematicGesture gesture(const std::string& root, const Ops& ops) {
    SchematicGesture result{root, {}};
    for (const auto& op : ops) {
        auto& out = result.commands;
        if (op.kind == Kind::add_symbol) {
            SchematicSymbol s;
            s.lib_id = "Device:" + op.ref.substr(0, 1);
            s.reference = op.ref;
            s.value = op.value;
            s.x_mm = op.x_mm;
            s.y_mm = op.y_mm;
            out.emplace_back(s);
        } else if (op.kind == Kind::update_value) {
            SchematicSymbolUpdate u;
            u.target_reference = op.ref;
            u.value = op.value;
            out.emplace_back(u);
        } else if (op.kind == Kind::add_wire) {
            out.emplace_back(SchematicWire{op.x_mm, op.y_mm, op.end_x_mm, op.end_y_mm, 0, "default", {}});
        } else if (op.value.starts_with('/')) {
            out.emplace_back(SchematicLabel{op.value.substr(1), op.x_mm, op.y_mm, 0, grid, "left bottom", {}});
        } else {
            out.emplace_back(SchematicGlobalLabel{op.value, "passive", op.x_mm, op.y_mm, 0, grid, "left", {}});
        }
    }
    return result;
}

struct Issue {
    CopilotFinding finding;
    Ops ops;
};

struct Audit {
    const Circuit& circuit;
    const SchematicIntent& intent;
    std::vector<Issue> issues;

    void flag(const Pin& p, const std::string& code, const std::string& why, Ops ops = {}) {
        issues.push_back({{code, p.id, why, {}}, std::move(ops)});
    }

    void pull_up(const Pin& p) {
        auto it = intent.buses.find(p.id.net);
        if (it == intent.buses.end()) {
            flag(p, "pull_up", "Confirm pull-up rail, bus voltage, capacitance and speed.");
            return;
        }
        const auto& bus = it->second;
        const double rise_ns = bus.speed == I2cSpeed::standard ? 1000 : bus.speed == I2cSpeed::fast ? 300 : 120;
        const auto named = parse_rail_name_voltage(bus.rail).voltage_v;
        if (!std::isfinite(bus.voltage_v) || !std::isfinite(bus.capacitance_pf) || !std::isfinite(bus.sink_ma) ||
            !(bus.voltage_v > bus.low_v && bus.low_v >= 0 && bus.capacitance_pf > 0 && bus.sink_ma > 0) ||
            (named && std::abs(*named - bus.voltage_v) > 1e-6)) {
            flag(p, "pull_up", "Inconsistent bus limits or pull-up voltage.");
            return;
        }
        for (const auto& [key, limit] : intent.pins) {
            if (limit.max_input_v > 0 && limit.max_input_v < bus.voltage_v && circuit.pins.contains(key) &&
                circuit.pins.at(key).id.net == p.id.net) {
                flag(p, "domain", "Pull-up voltage exceeds the rated input of " + key.first + "." + key.second);
                return;
            }
        }
        const double low = 1000 * (bus.voltage_v - bus.low_v) / bus.sink_ma;
        const double high = rise_ns * 1000 / (0.8473 * bus.capacitance_pf);
        double conductance = 0;
        for (const auto& part : circuit.parts) {
            if (!part.ref.starts_with('R') || (part.a != p.id.net && part.b != p.id.net)) continue;
            const auto& far = part.a == p.id.net ? part.b : part.a;
            if (part.ohm <= 0 || (far != bus.rail && (far == intent.ground || parse_rail_name_voltage(far).voltage_v))) {
                flag(p, "pull_up", "Resolve the conflicting or unknown bias at " + part.ref + " first.");
                return;
            }
            if (part.between(p.id.net, bus.rail)) conductance += 1 / part.ohm;
        }
        if (conductance && 1 / conductance >= low && 1 / conductance <= high) return;
        double best = 0;
        for (double r : preferred(Series::e24)) {
            if (r >= low && r <= high) best = r;
        }
        std::string why = "Open drain requires " + number(low) + " to " + number(high) + " ohm to " + bus.rail;
        if (best) why += ". E24: " + number(best) + " ohm";
        flag(p, "pull_up", why, best && !conductance ? circuit.shunt(p, bus.rail, 'R', number(best)) : Ops{});
    }

    void divider(const Pin& p, const FeedbackIntent& fb) {
        const auto target = parse_rail_name_voltage(fb.output).voltage_v.value_or(0);
        const Part* top = nullptr;
        const Part* bottom = nullptr;
        for (const auto& part : circuit.parts) {
            if (part.ohm <= 0) continue;
            if (part.between(p.id.net, fb.output)) top = &part;
            if (part.between(p.id.net, intent.ground)) bottom = &part;
        }
        if (!top || !bottom || circuit.degree.at(p.id.net) != 3 || !(target > fb.reference_v && fb.reference_v > 0)) {
            flag(p, "feedback", "Check the named output, reference and isolated two-resistor divider.");
            return;
        }
        const auto output = [&](double a, double b) { return fb.reference_v * (1 + a / b); };
        const double measured = output(top->ohm, bottom->ohm);
        const double tolerance = 0.02 * target + 1e-12;
        if (std::abs(measured - target) <= tolerance) return;
        // Prefer changing only the upper leg. Search both legs if the series is too coarse.
        const auto values = preferred(fb.series);
        double a = 0, b = bottom->ohm, error = std::abs(measured - target);
        auto search = [&](double lower) {
            for (double upper : values) {
                double delta = std::abs(output(upper, lower) - target);
                if (delta < error) {
                    error = delta;
                    a = upper;
                    b = lower;
                }
            }
        };
        search(b);
        if (error > tolerance) {
            for (double lower : values) {
                if (lower >= bottom->ohm / 2 && lower <= bottom->ohm * 2) search(lower);
            }
        }
        Ops ops;
        std::string why = "Vref * (1 + Rtop/Rbot) = " + number(measured) + " V, target " + number(target) + " V.";
        if (error <= tolerance) {
            why += (fb.series == Series::e24 ? " E24 " : " E96 ") + number(a) + "/" + number(b) +
                   " ohm gives " + number(output(a, b)) + " V.";
            if (a != top->ohm) ops.push_back({Kind::update_value, top->ref, number(a)});
            if (b != bottom->ohm) ops.push_back({Kind::update_value, bottom->ref, number(b)});
        }
        flag(p, "feedback", why, ops);
    }

    void run() {
        std::set<std::string> checked_buses, used_caps;
        for (const auto& [key, p] : circuit.pins) {
            const auto& [ref, pin, net] = p.id;
            const auto cfg = intent.pins.contains(key) ? intent.pins.at(key) : PinIntent{};
            if (intent.feedback.contains(key)) divider(p, intent.feedback.at(key));
            if (ref.starts_with('U') && (p.name.starts_with("VDD") || p.name.starts_with("VCC"))) {
                const Part* nearest = nullptr;
                double distance = intent.decoupling_radius_mm;
                for (const auto& part : circuit.parts) {
                    if (!part.between(net, intent.ground) || used_caps.contains(part.ref) ||
                        std::abs(part.farad - 100e-9) > 1e-15 ||
                        (part.value.find("X7R") == std::string::npos && part.value.find("X5R") == std::string::npos &&
                         part.value.find("ceramic") == std::string::npos)) continue;
                    const double d = std::hypot(part.center.x_mm - p.at.x_mm, part.center.y_mm - p.at.y_mm);
                    if (d <= distance) {
                        distance = d;
                        nearest = &part;
                    }
                }
                if (nearest) used_caps.insert(nearest->ref);
                else flag(p, "decoupling", "Provide a local 100 nF ceramic for this supply pin.",
                          circuit.shunt(p, intent.ground, 'C', "100nF X7R"));
            }
            if (net.empty()) continue;
            const auto leaf = net.substr(net.rfind('/') + 1);
            if ((cfg.open_drain || p.type == "open_collector" || p.type == "open_drain" ||
                 p.name == "SDA" || p.name == "SCL" || leaf == "SDA" || leaf == "SCL" ||
                 intent.buses.contains(net)) && checked_buses.insert(net).second) pull_up(p);

            if ((cfg.external || ref.starts_with('J') || ref.starts_with("USB")) && net != intent.ground) {
                const bool protected_line = std::any_of(circuit.parts.begin(), circuit.parts.end(), [&](const Part& d) {
                    return d.ref.starts_with('D') && d.a == net && d.b == intent.ground &&
                           (d.value.starts_with("TVS") || d.value.starts_with("ESD") ||
                            (!cfg.tvs_value.empty() && d.value == cfg.tvs_value));
                });
                if (!protected_line) flag(p, "esd", "Check clamp rating and place a TVS at the external pin.",
                    cfg.tvs_value.empty() ? Ops{} : circuit.shunt(p, intent.ground, 'D', cfg.tvs_value));
            }
            const bool gate = cfg.gate || (ref.starts_with('Q') && (p.name == "G" || p.name == "Gate"));
            const bool led = cfg.led || (ref.starts_with('D') && circuit.values.at(ref).starts_with("LED"));
            if (gate || led) {
                // A shunt on a shared drive net is not a current-limiting resistor.
                auto series = [&](const std::string& line) {
                    if (line.empty() || line == intent.ground || circuit.degree.at(line) != 2) return false;
                    for (const auto& r : circuit.parts) {
                        const auto& far = r.a == line ? r.b : r.a;
                        if (r.ohm <= 0 || !r.between(line, far) || circuit.degree.at(far) < 2) continue;
                        if (gate && (far == intent.ground || parse_rail_name_voltage(far).voltage_v)) continue;
                        return true;
                    }
                    return false;
                };
                bool found = series(net);
                if (led) {
                    for (const auto& d : circuit.parts) {
                        if (d.ref == ref) found = found || series(d.a) || series(d.b);
                    }
                }
                if (!found && (!led || cfg.led || pin == "1"))
                    flag(p, gate ? "gate_series" : "led_series", "Split the drive path and size a series resistor.");
            }
            if (cfg.max_input_v > 0) {
                const auto rail = parse_rail_name_voltage(net).voltage_v;
                if (rail && *rail > cfg.max_input_v) {
                    flag(p, "domain", "Named rail exceeds the " + number(cfg.max_input_v) + " V input limit.");
                }
                for (const auto& [source, limit] : intent.pins) {
                    if (source != key && circuit.pins.contains(source) && circuit.pins.at(source).id.net == net &&
                        limit.driver_v > cfg.max_input_v) {
                        flag(p, "domain", source.first + "." + source.second + " drives " + number(limit.driver_v) +
                             " V above the " + number(cfg.max_input_v) + " V input limit. Check level translation.");
                    }
                }
            }
        }
    }

    std::vector<std::string> proof() const {
        std::vector<std::string> keys;
        for (const auto& issue : issues) {
            const auto& f = issue.finding;
            keys.push_back(f.code + " " + f.where.ref + "." + f.where.pin + " " + f.where.net);
        }
        std::sort(keys.begin(), keys.end());
        return keys;
    }
};

bool verified(const SchematicEditor& editor, const Audit& pre, const Issue& issue, SchematicPatchProposal& patch) {
    const auto& root = pre.intent.root;
    auto trial = editor;
    try {
        if (!trial.apply(gesture(root, issue.ops))) return false;
        const Circuit next(trial, pre.intent);
        for (const auto& [key, net] : pre.circuit.connections) {
            if (!next.connections.contains(key) || next.connections.at(key) != net) return false;
        }
        for (const auto& op : issue.ops) {
            if (op.ref.empty()) continue;
            if (next.values.at(op.ref) != op.value) return false;
            if (op.kind == Kind::add_symbol &&
                (next.pins.at({op.ref, "1"}).id.net != issue.ops[2].value ||
                 next.pins.at({op.ref, "2"}).id.net != issue.ops[4].value)) return false;
        }
        Audit post{next, pre.intent, {}};
        post.run();
        patch.after = post.proof();
        for (const auto& candidate : post.issues) {
            if (candidate.finding.code == issue.finding.code && candidate.finding.where == issue.finding.where)
                return false;
        }
        return std::includes(patch.before.begin(), patch.before.end(), patch.after.begin(), patch.after.end());
    } catch (const std::exception&) {
        // An ambiguous edit or an unresolvable trial is never actionable.
        return false;
    }
}

std::string citation_json(const CopilotCitation& c) {
    return "{\"ref\":" + plot_json_string(c.ref) + ",\"pin\":" + plot_json_string(c.pin) +
           ",\"net\":" + plot_json_string(c.net) + "}";
}

template<class Range, class Format>
std::string array_json(const Range& values, Format format) {
    std::string result = "[";
    for (const auto& item : values) {
        if (result.size() > 1) result += ',';
        result += format(item);
    }
    return result + "]";
}

std::string patch_json(const SchematicPatchProposal& p) {
    auto operation = [](const Op& op) {
        constexpr const char* names[] = {"add_symbol", "add_wire", "update_value", "add_net_label"};
        return "{\"kind\":" + plot_json_string(names[static_cast<int>(op.kind)]) +
               ",\"ref\":" + plot_json_string(op.ref) + ",\"value\":" + plot_json_string(op.value) +
               ",\"x_mm\":" + number(op.x_mm) + ",\"y_mm\":" + number(op.y_mm) +
               ",\"end_x_mm\":" + number(op.end_x_mm) + ",\"end_y_mm\":" + number(op.end_y_mm) + "}";
    };
    return "{\"revision\":" + std::to_string(p.revision) + ",\"sheet_sha256\":" +
           plot_json_string(p.sheet_sha256) + ",\"rationale\":" + plot_json_string(p.rationale) +
           ",\"operations\":" + array_json(p.operations, operation) +
           ",\"before\":" + array_json(p.before, plot_json_string) +
           ",\"after\":" + array_json(p.after, plot_json_string) + "}";
}
}  // namespace

SchematicAdvice audit_schematic(const SchematicEditor& editor, const SchematicIntent& intent,
                                std::string_view question, const SchematicQuery& query) {
    SchematicAdvice result;
    const Circuit circuit(editor, intent);
    Audit pre{circuit, intent, {}};
    pre.run();
    const auto before = pre.proof();
    for (auto& issue : pre.issues) {
        auto& f = issue.finding;
        if (!issue.ops.empty()) {
            SchematicPatchProposal patch{editor.revision(), circuit.sheet_sha256, f.reason, issue.ops, before, {}};
            if (verified(editor, pre, issue, patch)) f.patch = std::move(patch);
        }
        result.findings.push_back(f);
    }
    if (query && !question.empty()) {
        const auto revision = editor.revision();
        std::vector<CopilotCitation> rows;
        try {
            rows = query(question, circuit.rows);
        } catch (const std::exception&) {
            return result;
        }
        if (editor.revision() != revision) return {};
        for (const auto& row : rows) {
            if (std::find(circuit.rows.begin(), circuit.rows.end(), row) == circuit.rows.end()) return result;
        }
        for (const auto& c : rows) {
            if (std::ranges::find(result.citations, c) != result.citations.end()) continue;
            result.citations.push_back(c);
            std::set<std::string> advice;
            result.answer += c.ref + "." + c.pin + " connects to " + c.net + ".\n";
            for (const auto& f : result.findings) {
                if (f.where == c && advice.insert(f.reason).second) result.answer += f.reason + "\n";
            }
        }
    }
    return result;
}

bool apply_schematic_patch(SchematicEditor& editor, const SchematicIntent& intent,
                           const SchematicPatchProposal& patch) {
    if (patch.revision != editor.revision()) return false;
    for (const auto& finding : audit_schematic(editor, intent).findings) {
        if (finding.patch == patch) return editor.apply(gesture(intent.root, patch.operations));
    }
    return false;
}

std::string SchematicAdvice::to_json() const {
    auto finding = [](const CopilotFinding& f) {
        return "{\"code\":" + plot_json_string(f.code) + ",\"where\":" + citation_json(f.where) +
               ",\"reason\":" + plot_json_string(f.reason) + ",\"patch\":" + (f.patch ? patch_json(*f.patch) : "null") + "}";
    };
    return "{\"schema_version\":1,\"findings\":" + array_json(findings, finding) +
           ",\"citations\":" + array_json(citations, citation_json) + ",\"answer\":" + plot_json_string(answer) + "}";
}
}  // namespace kr

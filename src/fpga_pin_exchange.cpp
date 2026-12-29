// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fpga_pin_exchange.hpp"

#include "kr/bus_guidance.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using F = FpgaPinExchange;
using Names = std::set<std::string>;
using View = std::string_view;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

void require_clean(const F::Issues& issues) {
    if (issues.empty()) return;
    const auto& e = issues.front();
    throw std::invalid_argument(e.source + " " + e.port + " pin " + e.pin + " bank " + e.bank + ": " + e.reason);
}

bool identifier(View s) {
    return !s.empty() &&
           s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == View::npos;
}

bool port_name(View s) {
    const auto i = s.find('[');
    if (!identifier(s.substr(0, i))) return false;
    if (i == View::npos) return true;
    return s.back() == ']' && s.size() > i + 2 && s.find_first_not_of("0123456789", i + 1) == s.size() - 1;
}

const std::map<std::string, int> voltage{{"LVCMOS12", 1200},    {"POD12", 1200},   {"LVCMOS15", 1500},
                                         {"DIFF_SSTL15", 1500}, {"HSTL", 1500},    {"LVCMOS18", 1800},
                                         {"LVCMOS25", 2500},    {"LVDS_25", 2500}, {"LVCMOS33", 3300}};
const Names capabilities{"CLOCK_CAPABLE", "MRCC",   "SRCC",  "VREF",   "DQS",    "DIFF_PAIR_P",
                         "DIFF_PAIR_N",   "CONFIG", "POWER", "MGT_TX", "MGT_RX", "LOCKED"};

bool fixed(const F::Pin& pin) {
    for (const auto* flag : {"VREF", "CONFIG", "POWER", "MGT_TX", "MGT_RX", "LOCKED"})
        if (pin.capabilities.contains(flag)) return true;
    return false;
}

// This bound keeps signed 64-bit orientation products and differences exact.
bool in_range(F::Point p) {
    return p.x >= -500000000 && p.x <= 500000000 && p.y >= -500000000 && p.y <= 500000000;
}

void check_device(const F::Device& d) {
    auto revision = d.revision;
    for (char& c : revision)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    require(identifier(revision) && revision != "unknown", "unknown device revision");
    Names used;
    for (const auto& [ball, p] : d.pins) {
        const auto context = "pin " + ball + " bank " + p.bank + ": ";
        require(identifier(ball) && identifier(p.bank) && d.banks.contains(p.bank) && in_range(p.pad),
                context + "invalid pad or bank");
        const auto& bank = d.banks.at(p.bank);
        used.insert(p.bank);
        require(!bank.standards.empty(), context + "missing standards");
        for (const auto& standard : bank.standards)
            require(voltage.contains(standard) && voltage.at(standard) == bank.vcco_mv,
                    context + "incompatible VCCO for " + standard);
        const auto& flags = p.capabilities;
        for (const auto& flag : flags)
            require(capabilities.contains(flag), context + "unknown capability " + flag);
        require((p.byte_lane.empty() ? !flags.contains("DQS") : identifier(p.byte_lane)) &&
                    (p.quad.empty() ? !flags.contains("MGT_TX") && !flags.contains("MGT_RX") : identifier(p.quad)),
                context + "invalid byte lane or quad");
        const bool pos = flags.contains("DIFF_PAIR_P"), neg = flags.contains("DIFF_PAIR_N");
        require(!(pos && neg) && (pos || neg) == !p.mate.empty(), context + "invalid pair role");
        if (!p.mate.empty()) {
            const auto m = d.pins.find(p.mate);
            require(m != d.pins.end() && m->second.mate == ball && m->second.bank == p.bank &&
                        m->second.capabilities.contains(pos ? "DIFF_PAIR_N" : "DIFF_PAIR_P"),
                    context + "broken pair");
        }
    }
    require(!used.empty() && used.size() == d.banks.size(), "empty or unrepresented bank");
}

constexpr std::array<View, 11> columns{"ball",         "bank", "vcco_mv",   "standards", "x_um",    "y_um",
                                       "capabilities", "mate", "byte_lane", "quad",      "revision"};
using Row = std::array<std::string, columns.size()>;

std::string join(const Names& names) {
    std::string out;
    for (const auto& name : names) {
        if (!out.empty()) out += '|';
        out += name;
    }
    return out;
}

View take(View& s, char separator) {
    const auto n = s.find(separator);
    const auto field = s.substr(0, n);
    s.remove_prefix(n == View::npos ? s.size() : n + 1);
    return field;
}

Names names(View s) {
    Names out;
    require(!s.ends_with('|'), "empty list element");
    while (!s.empty()) {
        const auto name = take(s, '|');
        require(identifier(name) && out.emplace(name).second, "invalid list element");
    }
    return out;
}

int integer(View s) {
    int x = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), x);
    require(ec == std::errc{} && end == s.data() + s.size(), "invalid manifest integer");
    return x;
}

std::string csv_header() {
    std::string out;
    for (const auto key : columns) {
        if (!out.empty()) out += ',';
        out += key;
    }
    return out;
}

View line(View& text) {
    auto s = take(text, '\n');
    if (s.ends_with('\r')) s.remove_suffix(1);
    return s;
}
}  // namespace

F::Device F::read_manifest(Manifest format, View text) {
    Device device;
    auto add = [&](const Row& r) {
        const auto context = "pin " + r[0] + " bank " + r[1];
        if (device.pins.empty()) device.revision = r[10];
        require(device.revision == r[10], context + " conflicting device revisions");
        Bank bank{integer(r[2]), names(r[3])};
        require(device.banks.emplace(r[1], bank).first->second == bank, context + " conflicting bank rows");
        Pin pin{r[1], {integer(r[4]), integer(r[5])}, names(r[6]), r[7], r[8], r[9]};
        require(device.pins.emplace(r[0], pin).second, context + " duplicate pad");
    };
    if (format == Manifest::CSV) {
        require(line(text) == csv_header(), "invalid CSV header");
        while (!text.empty()) {
            View s = line(text);
            require(std::count(s.begin(), s.end(), ',') == 10, "invalid CSV row");
            Row r;
            for (auto& field : r) field = take(s, ',');
            add(r);
        }
    } else {
        using J = detail::JsonValue;
        J root;
        std::string error;
        if (!detail::StrictJsonParser(text).parse(root, error)) throw std::invalid_argument(error);
        require(root.kind == J::Kind::Array, "expected pin array");
        for (const auto& record : root.arr_val) {
            Row r;
            require(record.obj_val.size() == r.size(), "invalid pin fields");
            for (std::size_t i = 0; i < r.size(); ++i) {
                const auto it = record.obj_val.find(std::string(columns[i]));
                require(it != record.obj_val.end(), "missing pin field");
                const auto& v = it->second;
                const bool numeric = i == 2 || i == 4 || i == 5;
                require(numeric ? v.is_int : v.kind == J::Kind::String, "wrong pin field type");
                r[i] = numeric ? std::to_string(v.int_val) : v.str_val;
            }
            add(r);
        }
    }
    check_device(device);
    return device;
}

std::string F::write_manifest(Manifest format, const Device& device) {
    check_device(device);
    const bool json = format == Manifest::JSON;
    std::string out = json ? "[" : csv_header() + "\n";
    for (const auto& [ball, p] : device.pins) {
        const auto& bank = device.banks.at(p.bank);
        Row r{ball,
              p.bank,
              std::to_string(bank.vcco_mv),
              join(bank.standards),
              std::to_string(p.pad.x),
              std::to_string(p.pad.y),
              join(p.capabilities),
              p.mate,
              p.byte_lane,
              p.quad,
              device.revision};
        if (json) out += out.size() == 1 ? "{" : ",{";
        for (std::size_t i = 0; i < r.size(); ++i) {
            if (i) out += ',';
            if (json) {
                out += '"';
                out += columns[i];
                out += "\":";
            }
            // All string fields are checked identifiers or lists of identifiers.
            const bool quote = json && i != 2 && i != 4 && i != 5;
            if (quote) out += '"';
            out += r[i];
            if (quote) out += '"';
        }
        out += json ? "}" : "\n";
    }
    if (json) out += "]\n";
    return out;
}

namespace {
View trim(View s) {
    while (!s.empty() && detail::is_ascii_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && detail::is_ascii_space(s.back())) s.remove_suffix(1);
    return s;
}

View word(View& s) {
    s = trim(s);
    if (s.empty()) return {};
    std::size_t n = s.find_first_of(" \t");
    if (s.front() == '"' || s.front() == '{') {
        n = s.find(s.front() == '"' ? '"' : '}', 1);
        require(n != View::npos, "unclosed constraint token");
        const auto result = s.substr(1, n - 1);
        s.remove_prefix(n + 1);
        require(s.empty() || detail::is_ascii_space(s.front()), "joined constraint tokens");
        return result;
    }
    const auto token = s.substr(0, n);
    s.remove_prefix(token.size());
    return token;
}

std::string standard_name(View s) {
    for (const auto& [name, mv] : voltage) {
        if (name.starts_with("LVCMOS") &&
            s == std::to_string(mv / 1000) + "." + std::to_string(mv % 1000 / 100) + " V")
            return name;
    }
    require(identifier(s), "invalid IO standard");
    return std::string(s);
}

struct Parsed {
    F::Constraints constraints;
    std::map<std::size_t, std::string> offsets;
};

Parsed scan(F::Format format, View text) {
    Parsed result;
    auto& c = result.constraints;
    const char* start = text.data();
    while (!text.empty()) {
        View s = line(text);
        s = trim(s.substr(0, s.find('#')));
        if (s.ends_with(';')) s = trim(s.substr(0, s.size() - 1));
        if (s.empty()) continue;
        require(s.find(';') == View::npos && !s.ends_with('\\'), "compound constraint line");
        const auto command = word(s);
        require(s.find("[set_") == View::npos && s.find('$') == View::npos, "dynamic constraint expression");
        View property = "PACKAGE_PIN", value, port;
        if (format == F::Format::XDC && command == "set_property") {
            property = word(s);
            if (property != "PACKAGE_PIN" && property != "IOSTANDARD" && property != "DIFF_TERM") {
                require(identifier(property) && property != "LOC" && !property.starts_with('-'),
                        "unsupported property options");
                continue;
            }
            value = word(s);
            require(word(s) == "[get_ports" && s.ends_with(']'), "expected one get_ports selector");
            s.remove_suffix(1);
            port = word(s);
        } else if (format == F::Format::QSF &&
                   (command == "set_location_assignment" || command == "set_instance_assignment")) {
            if (command == "set_instance_assignment") {
                require(word(s) == "-name", "missing instance property");
                if (word(s) != "IO_STANDARD") continue;
                property = "IOSTANDARD";
            }
            value = word(s);
            if (property == "PACKAGE_PIN") {
                require(value.starts_with("PIN_"), "missing PIN_ prefix");
                value.remove_prefix(4);
            }
            require(word(s) == "-to", "missing -to");
            port = word(s);
        } else if (format == F::Format::PCF && command == "set_io") {
            port = word(s);
            value = word(s);
        } else {
            // Unrelated commands survive a location edit. Do not interpret scripts.
            require(command == "create_clock" || command == "set_input_delay" || command == "set_output_delay" ||
                        command == "set_global_assignment" || command == "set_frequency",
                    "unsupported constraint command " + std::string(command));
            continue;
        }
        require(trim(s).empty() && port_name(port), "expected one named port");
        const std::string name(port);
        if (property == "PACKAGE_PIN") {
            require(identifier(value) && c.locations.emplace(name, value).second,
                    "invalid or duplicate pin for " + name);
            result.offsets.emplace(static_cast<std::size_t>(value.data() - start), name);
        } else if (property == "IOSTANDARD") {
            require(c.standards.emplace(name, standard_name(value)).second, "duplicate standard for " + name);
        } else {
            const bool on = value == "TRUE" || value == "true" || value == "1";
            require((on || value == "FALSE" || value == "false" || value == "0") &&
                        c.diff_term.emplace(name, on).second,
                    "invalid or duplicate termination for " + name);
        }
    }
    return result;
}
}  // namespace

F::Constraints F::parse(Format format, View text) {
    return scan(format, text).constraints;
}

std::string F::rewrite(Format format, View text, const Map& locations) {
    const auto parsed = scan(format, text);
    require(parsed.offsets.size() == locations.size(), "location count changed");
    std::size_t previous = 0;
    std::string out;
    for (const auto& [offset, name] : parsed.offsets) {
        require(locations.contains(name) && identifier(locations.at(name)), "invalid replacement for " + name);
        out.append(text.substr(previous, offset - previous));
        out += locations.at(name);
        previous = offset + parsed.constraints.locations.at(name).size();
    }
    out.append(text.substr(previous));
    return out;
}

std::string F::emit(Format format, const Constraints& c) {
    require(format == Format::XDC || c.diff_term.empty(), "format cannot express DIFF_TERM");
    require(format != Format::PCF || c.standards.empty(), "PCF cannot express IOSTANDARD");
    std::string out;
    for (const auto& [name, ball] : c.locations) {
        require(port_name(name) && identifier(ball), "invalid port or ball");
        if (format == Format::PCF) out += "set_io " + name + " " + ball + "\n";
        if (format == Format::QSF) out += "set_location_assignment PIN_" + ball + " -to {" + name + "}\n";
        if (format == Format::XDC) out += "set_property PACKAGE_PIN " + ball + " [get_ports {" + name + "}]\n";
    }
    for (const auto& [name, standard] : c.standards) {
        require(port_name(name) && identifier(standard), "invalid IO property");
        if (format == Format::QSF)
            out += "set_instance_assignment -name IO_STANDARD \"" + standard + "\" -to {" + name + "}\n";
        else
            out += "set_property IOSTANDARD " + standard + " [get_ports {" + name + "}]\n";
    }
    for (const auto& [name, on] : c.diff_term) {
        require(port_name(name), "invalid DIFF_TERM port");
        out += std::string("set_property DIFF_TERM ") + (on ? "TRUE" : "FALSE") + " [get_ports {" + name + "}]\n";
    }
    return out;
}

F::Issue F::issue(std::string source, std::string port, std::string pin, std::string reason) const {
    const auto it = device_.pins.find(pin);
    return {std::move(source), std::move(port), std::move(pin), it == device_.pins.end() ? "?" : it->second.bank,
            std::move(reason)};
}

F::FpgaPinExchange(Device device, Signals signals, View expected_revision)
    : device_(std::move(device)), signals_(std::move(signals)) {
    require(device_.revision == expected_revision, "device revision mismatch");
    // Identifiers cannot contain the field delimiters. Bind the package,
    // original assignment and every permission to the reviewed patch.
    std::string policy = write_manifest(Manifest::CSV, device_);
    Map baseline;
    for (const auto& [name, s] : signals_) {
        const auto pin = device_.pins.find(s.original);
        const auto context =
            name + " pin " + s.original + " bank " + (pin == device_.pins.end() ? "?" : pin->second.bank);
        require(port_name(name) && in_range(s.destination) && pin != device_.pins.end(),
                context + " invalid signal");
        if (!s.mate.empty()) {
            const auto m = signals_.find(s.mate);
            require(m != signals_.end() && m->second.mate == name && s.positive != m->second.positive &&
                        s.standard == m->second.standard && s.byte_lane == m->second.byte_lane,
                    context + " invalid logical pair");
        } else {
            require(!s.positive && s.standard != "LVDS_25" && s.standard != "DIFF_SSTL15",
                    context + " missing pair");
        }
        require(!s.dqs || !s.byte_lane.empty(), context + " missing DQS group");
        require(s.swap_group.empty() || identifier(s.swap_group), context + " invalid swap group");
        require(owners_.emplace(s.original, name).second, context + " ambiguous original pad");
        baseline.emplace(name, s.original);
        policy += name + "," + s.original + "," + s.standard + "," + s.byte_lane + "," + s.mate + "," +
                  s.swap_group + "," + std::to_string(s.clock) + std::to_string(s.positive) +
                  std::to_string(s.allow_inversion) + std::to_string(s.dqs) + "," +
                  std::to_string(s.destination.x) + "," + std::to_string(s.destination.y) + "\n";
    }
    require_clean(validate(baseline));
    policy_sha256_ = input_sha256(policy);
}

std::string F::refusal(const Signal& signal, const std::string& ball) const {
    const auto& pin = device_.pins.at(ball);
    const auto& original = device_.pins.at(signal.original);
    const auto& bank = device_.banks.at(pin.bank);
    const auto& flags = pin.capabilities;
    if (ball != signal.original && (fixed(original) || fixed(pin))) return "immutable pin";
    if (ball != signal.original && (signal.swap_group.empty() || !owners_.contains(ball) ||
                                    signals_.at(owners_.at(ball)).swap_group != signal.swap_group))
        return "outside permitted swap group";
    if (bank.vcco_mv != device_.banks.at(original.bank).vcco_mv) return "VCCO conflict";
    if (!bank.standards.contains(signal.standard)) return "unsupported IOSTANDARD " + signal.standard;
    if (signal.clock && !flags.contains("CLOCK_CAPABLE") && !flags.contains("MRCC") && !flags.contains("SRCC"))
        return "clock capability required";
    if (!signal.byte_lane.empty() && (pin.bank != original.bank || pin.byte_lane != signal.byte_lane))
        return "wrong DQS byte lane";
    if (signal.dqs && !flags.contains("DQS")) return "DQS pin required";
    if (!signal.mate.empty()) {
        if (pin.mate.empty()) return "differential pad required";
        if (signal.positive != flags.contains("DIFF_PAIR_P") && !signal.allow_inversion)
            return "polarity reversed";
    }
    return {};
}

F::Issues F::check(const Map& locations, const std::string& source) const {
    Issues issues;
    Names occupied;
    for (const auto& [name, s] : signals_) {
        if (!locations.contains(name)) issues.push_back(issue(source, name, s.original, "missing port"));
    }
    for (const auto& [name, ball] : locations) {
        auto reject = [&](const std::string& why) { issues.push_back(issue(source, name, ball, why)); };
        if (!signals_.contains(name)) {
            reject("unknown port");
            continue;
        }
        const auto& s = signals_.at(name);
        if (!device_.pins.contains(ball)) {
            reject("missing pad (was " + s.original + " in bank " + device_.pins.at(s.original).bank + ")");
            continue;
        }
        if (!occupied.insert(ball).second) reject("duplicate pad");
        const auto why = refusal(s, ball);
        if (!why.empty()) reject(why);
        if (!s.mate.empty() && (!locations.contains(s.mate) || locations.at(s.mate) != device_.pins.at(ball).mate))
            reject("split differential pair");
    }
    return issues;
}

F::Issues F::validate(const Map& locations) const {
    return check(locations, "assignment");
}

namespace {
using Point = F::Point;
struct Escape {
    Point pad, destination;
    std::int64_t length() const { return std::abs(pad.x - destination.x) + std::abs(pad.y - destination.y); }
    int side(Point q) const {
        const auto cross = std::int64_t(destination.x - pad.x) * (q.y - pad.y) -
                           std::int64_t(destination.y - pad.y) * (q.x - pad.x);
        return (cross > 0) - (cross < 0);
    }
    bool crosses(const Escape& other) const {
        return side(other.pad) * side(other.destination) < 0 && other.side(pad) * other.side(destination) < 0;
    }
};

// Score only the affected edges during a local exchange. Count each mutual
// crossing once, including those between the two legs of a differential pair.
F::Score contribution(const std::vector<Escape>& edges, const std::vector<std::size_t>& affected) {
    F::Score result;
    for (auto i : affected) {
        result.manhattan_um += edges[i].length();
        for (std::size_t j = 0; j < edges.size(); ++j) {
            if (j < i && std::find(affected.begin(), affected.end(), j) != affected.end()) continue;
            result.crossings += edges[i].crosses(edges[j]);
        }
    }
    return result;
}

struct Unit {
    std::vector<std::string> ports;
    std::vector<std::string> balls;
    std::size_t first;
};
}  // namespace

F::Score F::score(const Map& locations) const {
    require_clean(validate(locations));
    Score result;
    std::vector<Escape> edges;
    for (const auto& [port, ball] : locations) {
        const Escape edge{device_.pins.at(ball).pad, signals_.at(port).destination};
        result.manhattan_um += edge.length();
        for (const auto& previous : edges) result.crossings += edge.crosses(previous);
        edges.push_back(edge);
    }
    return result;
}

F::Map F::optimize(const Map& locations) const {
    const auto original = score(locations);
    std::vector<Unit> units;
    std::size_t first = 0;
    for (const auto& [port, s] : signals_) {
        if (!s.mate.empty() && !s.positive) continue;
        Unit u{{port}, {locations.at(port)}, first};
        if (!s.mate.empty()) {
            u.ports.push_back(s.mate);
            u.balls.push_back(locations.at(s.mate));
        }
        first += u.ports.size();
        units.push_back(std::move(u));
    }
    // Every row has an identity edge. A forbidden edge costs more than
    // the entire identity assignment, even for a two-leg unit.
    const auto forbidden = std::max<std::int64_t>(original.manhattan_um, 4000000000LL) + 1;
    const auto n = units.size();
    std::vector<std::vector<std::int64_t>> cost(n, std::vector<std::int64_t>(n, forbidden));
    std::vector<std::vector<bool>> flip(n, std::vector<bool>(n));
    for (std::size_t i = 0; i < n; ++i) {
        const auto& ports = units[i].ports;
        for (std::size_t j = 0; j < n; ++j) {
            const auto& balls = units[j].balls;
            if (ports.size() != balls.size()) continue;
            for (std::size_t reverse = 0; reverse < balls.size(); ++reverse) {
                std::int64_t distance = 0;
                for (std::size_t k = 0; k < ports.size(); ++k) {
                    const auto& ball = balls[k ^ reverse];
                    const auto& s = signals_.at(ports[k]);
                    if (!refusal(s, ball).empty()) {
                        distance = forbidden;
                        break;
                    }
                    distance += Escape{device_.pins.at(ball).pad, s.destination}.length();
                }
                if (distance < cost[i][j]) {
                    cost[i][j] = distance;
                    flip[i][j] = reverse != 0;
                }
            }
        }
    }
    const auto match = solve_hungarian(cost);
    Map candidate;
    std::vector<Escape> edges(locations.size());
    auto assign = [&](std::size_t i, std::size_t j, bool inverse) {
        const auto& u = units[i];
        for (std::size_t k = 0; k < u.ports.size(); ++k) {
            const auto& port = u.ports[k];
            const auto& ball = units[j].balls[k ^ static_cast<std::size_t>(inverse)];
            candidate[port] = ball;
            edges[u.first + k] = {device_.pins.at(ball).pad, signals_.at(port).destination};
        }
    };
    std::vector<std::size_t> order(match.assignment.begin(), match.assignment.end());
    for (std::size_t i = 0; i < n; ++i) assign(i, order[i], flip[i][order[i]]);
    if (score(candidate) >= original) {
        for (std::size_t i = 0; i < n; ++i) {
            order[i] = i;
            flip[i][i] = false;
            assign(i, i, false);
        }
    }

    // One deterministic uncrossing pass. Matching solves the additive
    // length objective exactly, while crossing count is a pairwise cost.
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            const auto a = order[i], b = order[j];
            if (cost[i][b] == forbidden || cost[j][a] == forbidden) continue;
            bool crossing = false;
            for (std::size_t k = 0; k < units[i].ports.size(); ++k)
                for (std::size_t l = 0; l < units[j].ports.size(); ++l)
                    crossing |= edges[units[i].first + k].crosses(edges[units[j].first + l]);
            if (!crossing) continue;
            std::vector<std::size_t> affected{units[i].first, units[j].first};
            if (units[i].ports.size() == 2) {
                affected.push_back(units[i].first + 1);
                affected.push_back(units[j].first + 1);
            }
            const auto before = contribution(edges, affected);
            assign(i, b, flip[i][b]);
            assign(j, a, flip[j][a]);
            if (contribution(edges, affected) < before) {
                std::swap(order[i], order[j]);
            } else {
                assign(i, a, flip[i][a]);
                assign(j, b, flip[j][b]);
            }
        }
    }
    require_clean(validate(candidate));
    return candidate;
}

F::Issues F::audit(const Snapshot& state) const {
    const auto c = parse(state.format, state.constraints);
    auto issues = check(c.locations, "constraints");
    Map board;
    for (const auto& [ball, name] : state.pcb) {
        if (!board.emplace(name, ball).second) issues.push_back(issue("PCB", name, ball, "duplicate port"));
    }
    auto compare = [&](const Map& view, const std::string& source) {
        const auto errors = check(view, source);
        issues.insert(issues.end(), errors.begin(), errors.end());
        for (const auto& [name, ball] : view) {
            if (c.locations.contains(name) && c.locations.at(name) != ball)
                issues.push_back(issue(source, name, ball, "drift from constraint pin " + c.locations.at(name)));
        }
    };
    compare(state.schematic, "schematic");
    compare(board, "PCB");
    auto property_error = [&](const std::string& name, const std::string& reason) {
        issues.push_back(
            issue("constraints", name, c.locations.contains(name) ? c.locations.at(name) : "?", reason));
    };
    for (const auto& [name, standard] : c.standards)
        if (!signals_.contains(name) || signals_.at(name).standard != standard)
            property_error(name, "IOSTANDARD conflict " + standard);
    for (const auto& [name, on] : c.diff_term)
        if (!signals_.contains(name) || (on && signals_.at(name).mate.empty()))
            property_error(name, "invalid DIFF_TERM");
    return issues;
}

std::string F::digest(const Snapshot& state) const {
    // Length-prefix arbitrary input bytes, including comments and line endings.
    std::string bytes = "fpga-v1/" + policy_sha256_ + "/" + std::to_string(static_cast<int>(state.format));
    auto field = [&](const std::string& value) { bytes += "/" + std::to_string(value.size()) + ":" + value; };
    field(state.constraints);
    for (const auto* view : {&state.schematic, &state.pcb}) {
        field(std::to_string(view->size()));
        for (const auto& [key, value] : *view) {
            field(key);
            field(value);
        }
    }
    return input_sha256(bytes);
}

namespace {
F::Snapshot updated(const F::Snapshot& state, const F::Map& target) {
    F::Snapshot out{state.format, F::rewrite(state.format, state.constraints, target), target, {}};
    for (const auto& [port, ball] : target) out.pcb.emplace(ball, port);
    return out;
}
}  // namespace

F::Patch F::propose(const Snapshot& state, const Map& target) const {
    require_clean(audit(state));
    require_clean(validate(target));
    Patch patch{digest(state), digest(updated(state, target)), {}};
    for (const auto& [port, ball] : target) {
        const auto& from = state.schematic.at(port);
        if (from != ball) patch.edits.push_back({port, from, ball});
    }
    return patch;
}

F::Patch F::propose_from_constraints(const Snapshot& state, Format format, View text) const {
    const auto incoming = parse(format, text);
    const auto current = parse(state.format, state.constraints);
    // Only the pin assignment may change. A format without a particular
    // property leaves the baseline value in force.
    for (const auto& [port, on] : incoming.diff_term) {
        if (!current.diff_term.contains(port) || current.diff_term.at(port) != on)
            require_clean(
                {issue("constraints", port, incoming.locations.contains(port) ? incoming.locations.at(port) : "?",
                       "DIFF_TERM change requires separate review")});
    }
    Snapshot proposed{format, std::string(text), incoming.locations, {}};
    for (const auto& [port, ball] : incoming.locations) proposed.pcb.emplace(ball, port);
    require_clean(audit(proposed));
    return propose(state, incoming.locations);
}

F::Patch F::propose_from_pcb(const Snapshot& state, const Map& pad_nets) const {
    Map target;
    for (const auto& [ball, port] : pad_nets) {
        if (!target.emplace(port, ball).second) require_clean({issue("PCB", port, ball, "duplicate port")});
    }
    return propose(state, target);
}

F::Snapshot F::apply(const Snapshot& state, const Patch& patch, bool undo) const {
    require(digest(state) == (undo ? patch.after_sha256 : patch.before_sha256), "stale ECO baseline");
    require_clean(audit(state));
    Map target = state.schematic;
    std::string previous;
    for (const auto& edit : patch.edits) {
        require(edit.port > previous && target.contains(edit.port) && edit.from != edit.to &&
                    target.at(edit.port) == (undo ? edit.to : edit.from),
                "invalid ECO edit for " + edit.port);
        target.at(edit.port) = undo ? edit.from : edit.to;
        previous = edit.port;
    }
    require_clean(validate(target));
    auto out = updated(state, target);
    require(digest(out) == (undo ? patch.before_sha256 : patch.after_sha256), "ECO result digest mismatch");
    return out;
}
}  // namespace kr

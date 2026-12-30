// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "ibis.hpp"

#include "kr/board_input.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>

namespace kr::ibis {
namespace {
using Fields = std::map<std::string, Card>;

struct Component {
    Fields package, pins;
    bool overrides = false;
};

struct Model {
    Fields data;
    std::map<std::string, std::vector<Card>> tables;
};

void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error("IBIS: " + message);
}

std::string lower(std::string text) {
    for (auto& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return text;
}

Card words(const std::string& line) {
    std::istringstream row(line);
    row.imbue(std::locale::classic());
    Card result;
    for (std::string word; row >> word;) result.push_back(word);
    return result;
}

double value(const std::string& word, const std::string& unit) {
    static const std::map<char, double> scales{
        {'T',1e12}, {'G',1e9}, {'M',1e6}, {'k',1e3}, {'K',1e3}, {'m',1e-3},
        {'u',1e-6}, {'n',1e-9}, {'p',1e-12}, {'f',1e-15}};
    double x{};
    const auto* end = word.data() + word.size();
    const auto [ptr, ec] = kr::from_chars_double(word.data()+word.starts_with('+'), end, x);
    std::string suffix(ptr, end);
    if (!suffix.empty() && scales.contains(suffix[0])) {
        x *= scales.at(suffix[0]);
        suffix.erase(0, 1);
    }
    check(ec == std::errc{} && std::isfinite(x) && (suffix.empty() || lower(suffix) == unit),
          "Invalid value or missing corner for " + word);
    return x;
}

const Card& field(const Fields& fields, const std::string& name) {
    check(fields.contains(name), "Missing " + name);
    return fields.at(name);
}

// Accept a closed set of keywords. Never forward file text to a simulator.
struct Library {
    std::map<std::string, Component> components;
    std::map<std::string, Model> models;

    explicit Library(std::string_view bytes) {
        std::istringstream file{std::string(bytes)};
        std::string section;
        Component* part = nullptr;
        Model* model = nullptr;
        bool version = false, ended = false;
        for (std::string line; std::getline(file, line);) {
            line = line.substr(0, line.find('|'));
            const auto first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos) continue;
            check(!ended, "Data after [End]");
            if (line[first] == '[') {
                const auto end = line.find(']', first);
                check(end != std::string::npos, "Missing ]");
                section = lower(line.substr(first+1, end-first-1));
                std::replace(section.begin(), section.end(), '_', ' ');
                auto row = words(line.substr(end+1));
                const std::string bad = "Invalid or unsupported [" + section + "]";
                if (section == "ibis ver") {
                    check(!version && row.size() == 1 && (row[0] == "3.2" || row[0] == "4.0" ||
                          row[0] == "4.1" || row[0] == "4.2" || row[0] == "5.0" || row[0] == "5.1"), bad);
                    version = true;
                } else if (section == "component") {
                    check(version && row.size() == 1, bad);
                    auto [it, fresh] = components.try_emplace(lower(row[0]));
                    check(fresh, bad);
                    part = &it->second;
                    model = nullptr;
                } else if (section == "package") {
                    check(part && row.empty() && part->package.empty(), bad);
                } else if (section == "pin") {
                    const auto names = words(lower(line.substr(end+1)));
                    check(part && part->pins.empty() && (names == Card{"signal_name", "model_name"} ||
                          names == Card{"signal_name", "model_name", "r_pin", "l_pin", "c_pin"}), bad);
                    part->overrides = names.size() == 5;
                } else if (section == "model") {
                    check(version && row.size() == 1, bad);
                    auto [it, fresh] = models.try_emplace(lower(row[0]));
                    check(fresh, bad);
                    part = nullptr;
                    model = &it->second;
                } else if (section == "voltage range" || section == "temperature range") {
                    check(model && row.size() == 3 && model->data.emplace(section, row).second, bad);
                } else if (section == "pullup" || section == "pulldown" ||
                           section == "gnd clamp" || section == "power clamp") {
                    check(model && row.empty() && model->tables.try_emplace(section).second, bad);
                } else if (section == "ramp") {
                    check(model && row.empty() && !model->data.contains("ramp"), bad);
                    model->data["ramp"] = {};
                } else if (section == "end") {
                    check(row.empty(), bad);
                    ended = true;
                } else {
                    check(section == "file name" || section == "file rev" || section == "date" ||
                          section == "manufacturer" || section == "source" || section == "copyright" ||
                          section == "notes" || section == "disclaimer", bad);
                }
                continue;
            }
            if (section == "notes" || section == "source" || section == "copyright" ||
                section == "disclaimer") continue;
            auto row = words(line);
            check(!row.empty(), "Empty row");
            const auto key = lower(row.front());
            const std::string bad = "Invalid or unsupported row in [" + section + "] for " + key;
            if (section == "pin") {
                check(row.size() == (part->overrides ? 6u : 3u) && part->pins.emplace(key, row).second, bad);
            } else if (model && model->tables.contains(section)) {
                check(row.size() == 4, bad);
                model->tables.at(section).push_back(std::move(row));
            } else {
                row.erase(row.begin());
                if (section == "package") {
                    check((key == "r_pkg" || key == "l_pkg" || key == "c_pkg") && row.size() == 3 &&
                          part->package.emplace(key, row).second, bad);
                } else {
                    const bool scalar = key == "model_type" || key == "polarity" || key == "vinl" ||
                                        key == "vinh" || key == "r_load";
                    if (scalar && row.size() == 2 && row.front() == "=") row.erase(row.begin());
                    check(model && ((section == "model" && (key == "model_type" || key == "c_comp" ||
                          key == "vinl" || key == "vinh" || key == "polarity")) ||
                          (section == "ramp" && (key == "dv/dt_r" || key == "dv/dt_f" || key == "r_load"))) &&
                          row.size() == (scalar ? 1u : 3u) && model->data.emplace(key, row).second, bad);
                }
            }
        }
        check(ended, "Missing [End]");
    }
};

Buffer select(const Library& lib, const Card& w, const std::set<std::string>& ports) {
    check(w.size() == 6 || w.size() == 9, "Expected .ibis port component pin model corner [delay width period]");
    for (std::size_t i = 1; i <= 5; ++i)
        check(w[i].find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_.+-") == std::string::npos,
              "Invalid identifier " + w[i]);
    Buffer b;
    b.port = w[1];
    b.component = w[2];
    b.pin = w[3];
    b.model = w[4];
    b.corner = w[5];
    const auto dot = b.port.find('.');
    check(ports.contains(b.port) && dot != std::string::npos && dot && b.port.substr(dot+1) == b.pin,
          "Pin does not match the PEX port " + b.port);
    check(lib.components.contains(b.component), "Unknown component " + b.component);
    const auto& part = lib.components.at(b.component);
    const auto& pin = field(part.pins, b.pin);
    check(lower(pin[2]) == b.model && lib.models.contains(b.model) &&
          b.model != "power" && b.model != "gnd" && b.model != "nc", "Unknown or incorrect pin model " + b.model);
    const auto& m = lib.models.at(b.model);
    const auto type = lower(field(m.data, "model_type")[0]);
    check((type == "input" && w.size() == 6) || (type == "output" && w.size() == 9),
          "Unsupported model type or incorrect stimulus for " + b.model);
    check(!m.data.contains("polarity") || lower(m.data.at("polarity")[0]) == "non-inverting",
          "Unsupported polarity");
    check(b.corner == "typ" || b.corner == "min" || b.corner == "max", "Expected typ, min or max");
    const unsigned col = b.corner == "typ" ? 0 : b.corner == "min" ? 1 : 2;
    auto package = [&](unsigned index, const std::string& key, const std::string& unit) {
        const bool override_pin = part.overrides && lower(pin[index]) != "na";
        return value(override_pin ? pin[index] : field(part.package, key)[col], unit);
    };
    b.resistance = package(3, "r_pkg", "ohm");
    b.inductance = package(4, "l_pkg", "h");
    b.capacitance = package(5, "c_pkg", "f");
    b.die_cap = value(field(m.data, "c_comp")[col], "f");
    b.supply = value(field(m.data, "voltage range")[col], "v");
    check(b.supply > 0 && b.resistance >= 0 && b.inductance >= 0 && b.capacitance >= 0 && b.die_cap >= 0,
          "Invalid supply or parasitic value");
    auto table = [&](const std::string& name, Table& data) {
        check(m.tables.contains(name) && m.tables.at(name).size() >= 2, "Missing or short [" + name + "]");
        for (const auto& row : m.tables.at(name)) {
            const double x = value(row[0], "v"), y = value(row[col+1], "a");
            check(data.empty() || x > data.back().first, "Unordered [" + name + "]");
            data.emplace_back(x, y);
        }
        check(data.front().first <= 0 && data.back().first >= b.supply, "Short voltage range in [" + name + "]");
    };
    if (m.tables.contains("gnd clamp")) table("gnd clamp", b.ground);
    if (m.tables.contains("power clamp")) table("power clamp", b.power);
    if (type == "input") {
        check((!b.ground.empty() || !b.power.empty()) && !m.tables.contains("pullup") &&
              !m.tables.contains("pulldown") && !m.data.contains("ramp"), "Invalid input tables");
    } else {
        if (m.data.contains("r_load"))
            check(value(m.data.at("r_load")[0], "ohm") > 0, "Invalid ramp load");
        table("pullup", b.up);
        table("pulldown", b.down);
        auto duration = [&](const std::string& key) {
            const auto& ratio = field(m.data, key)[col];
            const auto slash = ratio.find('/');
            check(slash != std::string::npos, "Missing ramp ratio");
            const double dv = value(ratio.substr(0, slash), "v"), dt = value(ratio.substr(slash+1), "s");
            check(dv > 0 && dt > 0, "Invalid ramp ratio");
            return b.supply * dt / dv;
        };
        b.rise = duration("dv/dt_r");
        b.fall = duration("dv/dt_f");
        b.delay = value(w[6], "s");
        b.width = value(w[7], "s");
        b.period = value(w[8], "s");
        check(b.delay >= 0 && b.width >= 0 && b.rise > 0 && b.fall > 0 &&
              b.period >= b.rise+b.width+b.fall, "Invalid output pulse");
    }
    return b;
}
}  // namespace

std::vector<Buffer> read(std::string_view bytes, const std::vector<Card>& bindings,
                         const std::set<std::string>& ports) {
    check(!bindings.empty(), "Specify a pin map with .ibis");
    const Library lib(bytes);
    std::vector<Buffer> buffers;
    std::map<std::string, std::string> instances;
    std::set<std::string> used;
    for (const auto& card : bindings) {
        auto b = select(lib, card, ports);
        const auto ref = b.port.substr(0, b.port.find('.'));
        check(used.insert(b.port).second && instances.emplace(ref, b.component).first->second == b.component,
              "Duplicate pin or conflicting component at " + b.port);
        buffers.push_back(std::move(b));
    }
    return buffers;
}

Current Buffer::evaluate(double voltage, double time, bool check_range) const {
    Current current;
    // IBIS defines pullup and power clamp voltage as Vcc - Vdie.
    // All four currents use the positive direction into the die.
    auto add = [&](const Table& table, bool high, double weight) {
        if (table.empty()) return;
        const double v = high ? supply-voltage : voltage;
        if (check_range && (v < table.front().first || v > table.back().first))
            throw std::runtime_error("IBIS: Voltage outside the I/V table at " + port);
        auto it = std::lower_bound(table.begin()+1, table.end(), v,
                                   [](const auto& pt, double x) { return pt.first < x; });
        if (it == table.end()) --it;
        const auto [x, y] = *(it-1);
        const double g = (it->second-y)/(it->first-x);
        current.amps += weight * (y + (v-x)*g);
        current.slope += weight * (high ? -g : g);
    };
    add(ground, false, 1);
    add(power, true, 1);
    if (!up.empty()) {
        const double t = time <= delay ? 0 : std::fmod(time-delay, period);
        const double drive = std::clamp(std::min(t/rise, (rise+width+fall-t)/fall), 0., 1.);
        add(up, true, drive);
        add(down, false, 1-drive);
    }
    return current;
}

std::string metadata(std::string_view bytes, const std::vector<Buffer>& buffers) {
    std::ostringstream out;
    out << ",\"ibis\":{\"sha256\":\"" << input_sha256(bytes) << "\",\"pins\":[";
    for (const auto& b : buffers) {
        if (&b != &buffers.front()) out << ',';
        out << "{\"port\":\"" << b.port << "\",\"component\":\"" << b.component
            << "\",\"pin\":\"" << b.pin << "\",\"model\":\"" << b.model
            << "\",\"corner\":\"" << b.corner << "\"}";
    }
    return out.str() + "]}";
}
}  // namespace kr::ibis

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_hw_fw_copilot.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <locale>
#include <sstream>
#include <string_view>

namespace kr::bringup {
namespace {
using namespace std::string_literals;

bool positive(double x) { return std::isfinite(x) && x > 0; }

bool identifier(const std::string& s) {
    return !s.empty() && s.front() >= 'A' && s.front() <= 'Z' &&
           s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == std::string::npos;
}

std::optional<unsigned> number(std::string_view s) {
    unsigned n = 0;
    auto end = s.data() + s.size();
    auto result = std::from_chars(s.data(), end, n);
    if (result.ec != std::errc{} || result.ptr != end || n > 15) return {};
    return n;
}

bool port_name(const std::string& s) {
    return s.size() >= 3 && s[0] == 'P' && s[1] >= 'A' && s[1] <= 'Z' &&
           (s.size() == 3 || s[2] != '0') && number(std::string_view(s).substr(2)).has_value();
}

struct Request {
    std::string signal, port, dma;
    std::optional<unsigned> af;
    std::optional<bool> low;
    std::optional<Pull> bias;
};

// Expand Zephyr pinctrl lists into individual records on the same line.
std::vector<std::string> records(const std::string& file, std::string line) {
    auto begin = line.find_first_not_of(" \t\r");
    line = line.substr(begin, line.find_last_not_of(" \t\r") - begin + 1);
    if (!(file.ends_with(".dts") || file.ends_with(".dtsi")) || !line.starts_with("pinctrl-0"))
        return {line};
    auto left = line.find('<');
    if (left == std::string::npos || !line.ends_with(">;")) return {line};
    std::istringstream prefix(line.substr(0, left));
    prefix.imbue(std::locale::classic());
    std::string key, equals, extra;
    if (!(prefix >> key >> equals) || key != "pinctrl-0" || equals != "=" || prefix >> extra)
        return {line};
    std::istringstream labels(line.substr(left + 1, line.size() - left - 3));
    labels.imbue(std::locale::classic());
    std::vector<std::string> result;
    for (std::string label; labels >> label;) {
        auto sep = label.rfind('_');
        if (label.front() != '&' || sep == std::string::npos || sep < 2 ||
            sep + 3 >= label.size() || label[sep + 1] != 'p') return {line};
        result.push_back(label.substr(1, sep - 1) + "-gpios = <&gpio" +
                         label.substr(sep + 2, 1) + " " + label.substr(sep + 3) + ">;");
    }
    return result.empty() ? std::vector<std::string>{line} : result;
}

// A deliberately narrow grammar. Do not infer functions from net names or
// expand arbitrary macros. Pin flags and DMA resource names are exact tokens.
std::optional<Request> parse(const std::string& file, std::string line) {
    if ((file.ends_with(".dts") || file.ends_with(".dtsi")) &&
        (line.find('=') == std::string::npos || line.find('<') == std::string::npos ||
         !line.ends_with(">;"))) return {};
    if (file.ends_with("pinmux.c") && (!line.starts_with("PINMUX(") || !line.ends_with(");"))) return {};
    if ((file.ends_with(".ioc") || file.ends_with("sdkconfig")) && line.find('=') == std::string::npos)
        return {};
    if (std::count(line.begin(), line.end(), '=') > 1 || std::count(line.begin(), line.end(), '"') == 1)
        return {};
    for (char& c : line)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    for (char& c : line)
        if (std::string_view("=<>;|(),\"-").find(c) != std::string_view::npos)
            c = c == '-' ? '_' : ' ';
    std::istringstream in(line);
    in.imbue(std::locale::classic());
    Request r;
    std::string first, word;
    in >> first;
    if (file.ends_with(".ioc") && first.ends_with(".SIGNAL")) {
        r.port = first.substr(0, first.size() - 7);
        in >> r.signal;
    } else if ((file.ends_with(".dts") || file.ends_with(".dtsi")) && first.ends_with("_GPIOS")) {
        std::string controller, pin;
        in >> controller >> pin;
        if (controller.size() != 6 || !controller.starts_with("&GPIO")) return {};
        r.port = "P"s + controller.back() + pin;
        r.signal = first.substr(0, first.size() - 6);
    } else if (file.ends_with("pinmux.c") && first == "PINMUX") {
        in >> r.signal >> r.port;
    } else {
        if (file.ends_with("board.h") && first == "#DEFINE") in >> word;
        else if (file.ends_with("sdkconfig") && first.starts_with("CONFIG_")) word = first.substr(7);
        if (!word.ends_with("_PIN")) return {};
        r.signal = word.substr(0, word.size() - 4);
        in >> r.port;
    }
    if (!identifier(r.signal) || !port_name(r.port)) return {};
    while (in >> word) {
        if (word.starts_with("GPIO_")) word.erase(0, 5);
        if (word.starts_with("AF") && !r.af) {
            r.af = number(std::string_view(word).substr(2));
            if (!r.af) return {};
        } else if (word.starts_with("DMA") && r.dma.empty() && identifier(word)) {
            r.dma = word;
        } else if (!r.low && (word == "ACTIVE_LOW" || word == "ACTIVE_HIGH")) {
            r.low = word == "ACTIVE_LOW";
        } else if (!r.bias && (word == "PULL_UP" || word == "PULL_DOWN" || word == "NOPULL")) {
            r.bias = word == "NOPULL" ? Pull::none : word == "PULL_UP" ? Pull::up : Pull::down;
        } else return {};
    }
    return r;
}

Patch new_file(std::string name, const std::string& body) {
    std::string diff = "--- /dev/null\n+++ b/" + name + "\n@@ -0,0 +1," +
                       std::to_string(std::count(body.begin(), body.end(), '\n')) + " @@\n";
    std::istringstream lines(body);
    for (std::string line; std::getline(lines, line);) diff += "+" + line + "\n";
    return {name, body, diff};
}

// Preserve verified siblings when replacing pinctrl-0 on a peripheral.
void emit(const Board& b, const std::map<std::string, Pad>& pads,
          const std::map<std::string, Assignment>& changes, Report& out) {
    auto peripheral = [&](const Assignment& a) {
        return pads.at(a.port).functions.at(a.signal).stm32_peripheral;
    };
    std::map<std::string, std::string> groups;
    for (const auto& [signal, a] : changes) {
        const auto& id = peripheral(a);
        if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos ||
            (id.front() >= '0' && id.front() <= '9')) {
            out.findings.push_back({"binding.unassessed", Severity::unassessed, a.contact,
                                    b.pins.at(a.contact).net, a.source, signal});
            return;
        }
        groups[id] = "";
    }
    auto members = changes;
    for (const auto& a : out.verified)
        if (groups.contains(peripheral(a))) members.emplace(a.signal, a);
    std::string header = "#pragma once\n";
    std::string gpio = "#include <zephyr/dt-bindings/gpio/gpio.h>\n"
                       "#include <zephyr/dt-bindings/pinctrl/stm32-pinctrl.h>\n"
                       "/ {\n    zephyr,user {\n";
    std::string mux = "&pinctrl {\n";
    for (const auto& [signal, a] : members) {
        const auto& pin = b.pins.at(a.contact);
        const std::string bias = pin.bias == Pull::none ? "NOPULL" :
                                 pin.bias == Pull::up ? "PULL_UP" : "PULL_DOWN";
        const std::string af = std::to_string(a.af);
        if (changes.contains(signal))
            header += "#define " + signal + "_PIN " + a.port + "\n#define " + signal + "_AF " + af +
                      "\n#define " + signal + "_ACTIVE_LOW " + (pin.active_low ? "1" : "0") +
                      "\n#define " + signal + "_BIAS " + bias + "\n";
        std::string label = signal;
        for (char& c : label)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        auto& refs = groups.at(peripheral(a));
        if (!refs.empty()) refs += " ";
        refs += "&hr_" + label;
        std::string node = label;
        std::replace(node.begin(), node.end(), '_', '-');
        gpio += "        " + node + "-gpios = <&gpio" + static_cast<char>(a.port[1] - 'A' + 'a') +
                " " + a.port.substr(2) + " (GPIO_ACTIVE_" + (pin.active_low ? "LOW" : "HIGH") +
                (pin.bias == Pull::none ? "" : " | GPIO_" + bias) + ")>;\n";
        mux += "    hr_" + label + ": hr-" + node + " {\n        pinmux = <STM32_PINMUX('" +
               a.port[1] + "', " + a.port.substr(2) + ", AF" + af + ")>;\n";
        if (b.nets.at(pin.net).kind == Kind::i2c) mux += "        drive-open-drain;\n";
        if (pin.bias != Pull::none)
            mux += pin.bias == Pull::up ? "        bias-pull-up;\n" : "        bias-pull-down;\n";
        mux += "    };\n";
    }
    mux += "};\n";
    for (const auto& [id, refs] : groups)
        mux += "&" + id + " {\n    pinctrl-0 = <" + refs + ">;\n    pinctrl-names = \"default\";\n};\n";
    out.patches.push_back(new_file("board.overlay", gpio + "    };\n};\n" + mux));
    out.patches.push_back(new_file("board_pinmux.h", header));
}

const Function* function(const Pad& pad, const std::string& signal) {
    auto f = pad.functions.find(signal);
    return f == pad.functions.end() || f->second.af > 15 ? nullptr : &f->second;
}

struct Audit {
    const Board& b;
    const std::map<std::string, Pad>& pads;
    Report out;
    std::map<std::string, const Rail*> rails;
    std::map<std::string, Contact> signals, ports;
    std::map<std::string, Source> sources;

    void issue(std::string code, const Contact& c, std::string detail,
               Severity level = Severity::error, Source source = {}) {
        auto p = b.pins.find(c);
        if (p != b.pins.end() && source.file.empty() && sources.contains(p->second.signal))
            source = sources.at(p->second.signal);
        out.findings.push_back({code, level, c, p == b.pins.end() ? "" : p->second.net, source, detail});
    }

    void power() {
        auto g = b.pins.find(b.ground);
        auto ground = g == b.pins.end() ? std::nullopt : resolve(b, b.ground, g->second.net);
        if (!ground || b.nets.at(ground->net).kind != Kind::ground || b.rails.empty()) {
            issue("power.reference", b.ground, "Missing ground probe or power tree");
            return;
        }
        for (const auto& r : b.rails) {
            auto sense = resolve(b, r.sense, r.net);
            auto input = r.input ? resolve(b, *r.input, r.net) : std::nullopt;
            if (!sense || b.nets.at(r.net).kind != Kind::power || (r.input && !input) ||
                !rails.emplace(r.net, &r).second || !positive(r.min_v) ||
                !(r.min_v <= r.nominal_v && r.nominal_v <= r.max_v && r.max_v < r.ovp_v) ||
                !positive(r.ovp_v) || !positive(r.initial_a) || !positive(r.limit_a) ||
                !(r.initial_a <= r.limit_a) || !positive(r.min_ground_ohms) ||
                !positive(r.max_ripple_v) || r.max_ripple_v >= r.min_v) {
                issue("power.invalid", r.input && !input ? *r.input : r.sense, r.net);
                out.checklist.clear();
                return;
            }
            out.checklist.push_back({r, *sense, *ground, input});
        }
        for (const auto& [name, net] : b.nets)
            if (net.kind == Kind::power && !rails.contains(name)) {
                issue("power.missing", {}, name);
                out.checklist.clear();
            }
    }

    bool index() {
        bool valid = true;
        for (const auto& [c, pin] : b.pins) {
            if (!b.fitted.contains(c.ref) || b.fitted.at(c.ref).empty() || c.pin.empty() ||
                c.ref.empty() || !b.nets.contains(pin.net) || pin.net.empty()) {
                issue("board.invalid_pin", c, pin.net);
                valid = false;
            }
            if (c.ref != b.mcu || pin.port.empty()) continue;
            if (!port_name(pin.port) || !ports.emplace(pin.port, c).second ||
                (!pin.signal.empty() && (!identifier(pin.signal) || !signals.emplace(pin.signal, c).second))) {
                issue("pinmux.ambiguous", c, pin.signal);
                valid = false;
            }
        }
        return valid;
    }

    void firmware(const std::vector<Firmware>& files) {
        std::map<std::string, Assignment> changes;
        std::map<std::string, std::string> claimed, dma;
        std::set<std::string> invalid;
        bool complete = true;
        for (const auto& file : files) {
            std::istringstream input(file.text);
            Source src{file.file};
            bool parsed = false;
            for (std::string line; std::getline(input, line);) {
                ++src.line;
                auto comment = line.find("//");
                if (comment != std::string::npos) line.erase(comment);
                if (line.find_first_not_of(" \r\t") == std::string::npos) continue;
                for (const auto& record : records(file.file, line)) {
                    auto req = parse(file.file, record);
                    if (!req || !signals.contains(req->signal)) {
                        issue("firmware.unassessed", {b.mcu, ""}, line, Severity::unassessed, src);
                        complete = false;
                        continue;
                    }
                    parsed = true;
                    const auto& r = *req;
                    const auto& c = signals.at(r.signal);
                    const auto& pin = b.pins.at(c);
                    if (!sources.emplace(r.signal, src).second) {
                        issue("pinmux.duplicate", c, r.signal, Severity::error, src);
                        invalid.insert(r.signal);
                    }
                    if (!pads.contains(pin.port) || !function(pads.at(pin.port), r.signal)) {
                        issue("pinmux.unassessed", c, pin.port, Severity::unassessed, src);
                        complete = false;
                        continue;
                    }
                    const auto& target = *function(pads.at(pin.port), r.signal);
                    const auto* actual = pads.contains(r.port) ? function(pads.at(r.port), r.signal) : nullptr;
                    auto collision = [&](auto& claims, const std::string& key, const std::string& code) {
                        auto [it, inserted] = claims.emplace(key, r.signal);
                        if (!inserted && it->second != r.signal) {
                            issue(code, c, key + " / " + it->second, Severity::error, src);
                            invalid.insert(it->second);
                            invalid.insert(r.signal);
                        }
                    };
                    collision(claimed, r.port, "pinmux.collision");
                    if (!r.dma.empty()) {
                        if (!actual || !actual->dma.contains(r.dma) || !target.dma.contains(r.dma)) {
                            issue("dma.unassessed", c, r.dma, Severity::unassessed, src);
                            invalid.insert(r.signal);
                        } else collision(dma, r.dma, "dma.collision");
                    }
                    bool drift = false;
                    auto mismatch = [&](const std::string& code) {
                        issue(code, c, r.signal + " on " + r.port, Severity::error, src);
                        drift = true;
                    };
                    if (!actual || (r.af && *r.af != actual->af)) mismatch("pinmux.function");
                    if (r.port != pin.port) mismatch("firmware.pin");
                    if (r.low.value_or(false) != pin.active_low) mismatch("firmware.polarity");
                    if (r.bias.value_or(Pull::none) != pin.bias) mismatch("firmware.bias");
                    Assignment a{c, r.signal, pin.port, target.af, src};
                    if (drift) changes.emplace(r.signal, a);
                    else out.verified.push_back(a);
                }
            }
            if (!parsed && complete) {
                issue("firmware.unassessed", {b.mcu, ""}, "Empty configuration", Severity::unassessed, src);
                complete = false;
            }
        }
        for (const auto& [signal, c] : signals)
            if (!sources.contains(signal)) {
                issue("firmware.missing", c, signal, Severity::unassessed);
                complete = false;
            }
        std::erase_if(out.verified, [&](const Assignment& a) {
            return !complete || invalid.contains(a.signal) || changes.contains(a.signal);
        });
        if (complete && invalid.empty() && !changes.empty()) emit(b, pads, changes, out);
    }

    void electrical() {
        std::set<Contact> terminals;
        for (const auto& pull : b.pulls) {
            if (!b.pins.contains(pull.terminal) || !b.pins.contains(pull.other) ||
                pull.terminal.ref != pull.other.ref || pull.terminal == pull.other ||
                !terminals.insert(pull.terminal).second || !positive(pull.ohms)) {
                issue("pull.unassessed", pull.terminal, "Invalid or duplicate fitted pull", Severity::unassessed);
                return;
            }
        }
        for (const auto& [port, c] : ports) {
            const auto& pin = b.pins.at(c);
            if (!pads.contains(port) || !positive(pads.at(port).max_v) || !rails.contains(pin.supply)) {
                issue("voltage.unassessed", c, port, Severity::unassessed);
                continue;
            }
            const auto& pad = pads.at(port);
            const Rail& supply = *rails.at(pin.supply);
            if (pad.clamp_above_supply_v && !positive(*pad.clamp_above_supply_v)) {
                issue("voltage.unassessed", c, "Invalid clamp rating", Severity::unassessed);
                continue;
            }
            bool high = false, low = false;
            double conductance = 0;
            auto driver = [&](const std::string& rail, const Contact& other) {
                high = true;
                if (!rails.contains(rail)) {
                    issue("voltage.unassessed", c, rail, Severity::unassessed);
                    return;
                }
                const auto& source = *rails.at(rail);
                const auto& clamp = pad.clamp_above_supply_v;
                const std::string path = other.ref + "." + other.pin + " via " + rail;
                if (source.max_v > pad.max_v ||
                    (clamp && rail != pin.supply && source.max_v > supply.min_v + *clamp))
                    issue("voltage.overdrive", c, path);
                if (rail != pin.supply && supply.switchable && !pin.isolated_when_off &&
                    clamp && source.max_v > *clamp)
                    issue("backpower.clamp", c, path);
            };
            for (const auto& [other, p] : b.pins) {
                if (other == c || p.net != pin.net) continue;
                if (p.drives_high) driver(p.supply, other);
                low |= p.drives_low_at_boot;
                const auto& a = pin.signal;
                const auto& z = p.signal;
                if ((a.ends_with("_TX") && z.ends_with("_TX")) ||
                    (a.ends_with("_RX") && z.ends_with("_RX")) ||
                    (a.ends_with("_SDA") && z.ends_with("_SCL")) ||
                    (a.ends_with("_SCL") && z.ends_with("_SDA")))
                    issue("serial.swap", c, other.ref + "." + other.pin + " " + z);
            }
            for (const auto& pull : b.pulls) {
                if (b.pins.at(pull.terminal).net != pin.net) continue;
                const auto& rail = b.pins.at(pull.other).net;
                if (b.nets.at(rail).kind == Kind::ground) low = true;
                else {
                    driver(rail, pull.terminal);
                    conductance += 1 / pull.ohms;
                }
            }
            if (pad.strap_high && (*pad.strap_high ? low : high))
                issue("boot.strap", c, *pad.strap_high ? "Expected high" : "Expected low");
            const auto& net = b.nets.at(pin.net);
            if (net.kind != Kind::i2c) continue;
            if (!conductance) issue("i2c.missing_pull", c, pin.signal);
            else if (!positive(net.min_pull_ohms) || !positive(net.max_pull_ohms) ||
                     net.min_pull_ohms > net.max_pull_ohms)
                issue("i2c.unassessed", c, pin.signal, Severity::unassessed);
            else if (1 / conductance < net.min_pull_ohms || 1 / conductance > net.max_pull_ohms)
                issue("i2c.impedance", c, pin.signal, Severity::warning);
        }
    }
};
} // namespace

std::optional<Anchor> resolve(const Board& b, const Contact& c, const std::string& net) {
    auto p = b.pins.find(c);
    if (c.ref.empty() || c.pin.empty() || net.empty() || !b.fitted.contains(c.ref) ||
        b.fitted.at(c.ref).empty() || !b.nets.contains(net) || p == b.pins.end() ||
        p->second.net != net || !p->second.accessible) return {};
    auto a = *p->second.accessible;
    if (!std::isfinite(a.x_mm) || !std::isfinite(a.y_mm) ||
        (a.layer != "F.Cu" && a.layer != "B.Cu")) return {};
    return Anchor{c, net, a};
}

Report analyse(const Board& b, const Database& db, const std::vector<Firmware>& files) {
    const auto part = b.fitted.find(b.mcu);
    const auto model = part == b.fitted.end() ? db.end() : db.find(part->second);
    const std::map<std::string, Pad> empty;
    Audit a{b, model == db.end() ? empty : model->second, {}, {}, {}, {}, {}};
    a.power();
    if (a.index()) {
        if (a.pads.empty() || a.signals.empty())
            a.issue("mcu.unassessed", {b.mcu, ""}, part == b.fitted.end() ? b.mcu : part->second,
                    Severity::unassessed);
        else {
            a.firmware(files);
            if (!a.out.checklist.empty()) a.electrical();
        }
    }
    return a.out;
}

} // namespace kr::bringup

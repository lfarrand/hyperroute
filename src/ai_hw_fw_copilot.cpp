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

bool tree(const std::string& file) {
    return file.ends_with(".dts") || file.ends_with(".dtsi") || file.ends_with(".overlay");
}

// Expand Zephyr pinctrl lists into individual records on the same line.
std::vector<std::string> records(const std::string& file, std::string line) {
    if (!tree(file) || !line.starts_with("pinctrl-0"))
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
        if (label.front() != '&' ||
            label.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_", 1) != label.npos ||
            sep == std::string::npos || sep < 2 || sep + 3 >= label.size() || label[sep + 1] != 'p') return {line};
        result.push_back(label.substr(1, sep - 1) + "-gpios = <&gpio" +
                         label.substr(sep + 2, 1) + " " + label.substr(sep + 3) + ">;");
    }
    return result.empty() ? std::vector<std::string>{line} : result;
}

std::string trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r");
    return first == s.npos ? "" : s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

bool named(const std::string& file, const std::string& base) {
    return file == base || file.ends_with("/" + base);
}

// Each format has its own separators. Never discard arbitrary punctuation.
std::optional<Request> parse(const std::string& file, std::string line) {
    Request r;
    auto take = [&](char sep) {
        auto at = line.find(sep);
        if (at == line.npos) return std::string{};
        auto token = trim(line.substr(0, at));
        line = trim(line.substr(at + 1));
        return token;
    };
    auto word = [&]() {
        auto at = line.find_first_of(" \t");
        auto token = line.substr(0, at);
        line = at == line.npos ? "" : trim(line.substr(at));
        return token;
    };
    const bool mux = named(file, "pinmux.c");
    const bool dts = tree(file);
    if (dts) {
        auto key = take('=');
        if (!key.ends_with("-gpios") || !line.starts_with("<&gpio") || !line.ends_with(">;")) return {};
        r.signal = key.substr(0, key.size() - 6);
        for (char& c : r.signal) {
            if (c == '-') c = '_';
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        line = trim(line.substr(1, line.size() - 3));
        auto gpio = word();
        if (gpio.size() != 6 || gpio.back() < 'a' || gpio.back() > 'z') return {};
        r.port = "P"s + static_cast<char>(gpio.back() - 'a' + 'A') + word();
        if (line.starts_with('(')) {
            if (!line.ends_with(')')) return {};
            line = trim(line.substr(1, line.size() - 2));
            if (line.empty()) return {};
        }
    } else if (file.ends_with(".ioc")) {
        auto key = take('=');
        if (!key.ends_with(".Signal")) return {};
        r.port = key.substr(0, key.size() - 7);
        r.signal = word();
    } else if (mux) {
        if (!line.starts_with("PINMUX(") || !line.ends_with(");")) return {};
        line = trim(line.substr(7, line.size() - 9));
        if (line.ends_with(',')) return {};
        r.signal = take(',');
        if (line.find(',') == line.npos) r.port.swap(line);
        else r.port = take(',');
        if (r.port.find_first_of(" \t") != r.port.npos) return {};
    } else {
        std::string key;
        if (named(file, "board.h") && word() == "#define") key = word();
        else if (named(file, "sdkconfig") && line.starts_with("CONFIG_")) {
            line.erase(0, 7);
            key = take('=');
            if (line.starts_with('"') && line.ends_with('"') && line.size() >= 2)
                line = line.substr(1, line.size() - 2);
        }
        if (!key.ends_with("_PIN")) return {};
        r.signal = key.substr(0, key.size() - 4);
        r.port = word();
    }
    if (!identifier(r.signal) || !port_name(r.port)) return {};
    while (!line.empty()) {
        std::string flag;
        if (mux || dts) {
            const char sep = mux ? ',' : '|';
            if (line.ends_with(sep)) return {};
            if (line.find(sep) != line.npos) flag = take(sep);
            else flag.swap(line);
        } else flag = word();
        if (dts && !flag.starts_with("GPIO_")) return {};
        if (flag.starts_with("GPIO_")) {
            flag.erase(0, 5);
            if (flag.starts_with("AF") || flag.starts_with("DMA")) return {};
        }
        if (flag.starts_with("AF") && !r.af) {
            r.af = number(std::string_view(flag).substr(2));
            if (!r.af || flag != "AF" + std::to_string(*r.af)) return {};
        } else if (flag.starts_with("DMA") && r.dma.empty() && identifier(flag)) {
            r.dma = flag;
        } else if (!r.low && (flag == "ACTIVE_LOW" || flag == "ACTIVE_HIGH")) {
            r.low = flag == "ACTIVE_LOW";
        } else if (!r.bias && (flag == "PULL_UP" || flag == "PULL_DOWN" || flag == "NOPULL")) {
            r.bias = flag == "NOPULL" ? Pull::none : flag == "PULL_UP" ? Pull::up : Pull::down;
        } else return {};
    }
    return r;
}

bool safe_name(const std::string& name) {
    if (name.empty() || name.front() == '/' || name.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-+") != name.npos)
        return false;
    for (const auto& part : std::filesystem::path(name))
        if (part == "." || part == ".." || part.empty()) return false;
    return name.find("//") == name.npos;
}

std::string bias_name(Pull pull) {
    return pull == Pull::none ? "NOPULL" : pull == Pull::up ? "PULL_UP" : "PULL_DOWN";
}

// Keep unmodified lines, comments, indentation and the last line terminator.
Patch update(const Firmware& file, const std::map<unsigned, std::string>& replacements) {
    std::istringstream input(file.text);
    std::string body, diff;
    unsigned n = 0;
    for (std::string line; std::getline(input, line);) {
        ++n;
        const std::string marker = input.eof() ? "\n\\ No newline at end of file\n" : "\n";
        if (replacements.contains(n)) {
            const auto start = line.find_first_not_of(" \t");
            const auto end = line.substr(0, line.find("//")).find_last_not_of(" \t\r");
            const auto next = line.substr(0, start) + replacements.at(n) + line.substr(end + 1);
            diff += "-" + line + marker + "+" + next + marker;
            body += next;
        } else {
            diff += " " + line + marker;
            body += line;
        }
        if (!input.eof()) body += "\n";
    }
    const auto count = std::to_string(n);
    return {file.file, body, "--- a/" + file.file + "\n+++ b/" + file.file +
                             "\n@@ -1," + count + " +1," + count + " @@\n" + diff};
}

std::string correction(const std::string& file, const std::string& line, const Request& r,
                       const Pin& pin, unsigned af) {
    const auto polarity = pin.active_low ? "GPIO_ACTIVE_LOW"s : "GPIO_ACTIVE_HIGH"s;
    const auto bias = bias_name(pin.bias);
    if (tree(file)) {
        return trim(line.substr(0, line.find('='))) + " = <&gpio" +
               static_cast<char>(pin.port[1] - 'A' + 'a') + " " + pin.port.substr(2) + " (" +
               polarity + (pin.bias == Pull::none ? "" : " | GPIO_" + bias) + ")>;";
    }
    const bool mux = named(file, "pinmux.c");
    const auto sep = mux ? ", "s : " "s;
    std::string args = pin.port;
    if (mux || r.af) args += sep + "AF" + std::to_string(af);
    if (!r.dma.empty()) args += sep + r.dma;
    if (r.low || pin.active_low) args += sep + polarity;
    if (r.bias || pin.bias != Pull::none) args += sep + "GPIO_" + bias;
    if (mux) return "PINMUX(" + r.signal + ", " + args + ");";
    if (named(file, "board.h")) return "#define " + r.signal + "_PIN " + args;
    if (args != pin.port) return {};
    if (file.ends_with(".ioc")) return args + ".Signal=" + r.signal;
    return "CONFIG_" + r.signal + "_PIN=\"" + args + "\"";
}

// Replace only an indexed phandle. Keep the order of the other pins.
bool replace_label(std::string& line, const Request& r, const Pin& pin, const Function& target) {
    auto label = [](std::string name) {
        for (auto& ch : name)
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        return name;
    };
    if (pin.active_low || pin.bias != Pull::none ||
        target.zephyr_label != label(r.signal + "_" + pin.port)) return false;
    const auto old = "&" + label(r.signal + "_" + r.port);
    const auto at = line.find(old);
    if (at == line.npos || line.find_first_of(" \t>", at) != at + old.size()) return false;
    line.replace(at + 1, old.size() - 1, target.zephyr_label);
    return true;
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
        const std::string bias = bias_name(pin.bias);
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
        if (b.nets.at(pin.net).kind == Kind::i2c || b.nets.at(pin.net).open_drain) mux += "        drive-open-drain;\n";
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
            if ((rails.empty() && !r.input) ||
                (!r.requires_rail.empty() && !rails.contains(r.requires_rail))) {
                issue("power.sequence", r.sense, "Check the input and the rail order for " + r.net);
                out.checklist.clear();
                return;
            }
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
            if (c.ref != b.mcu) continue;
            if (pin.port.empty()) {
                if (!pin.signal.empty()) {
                    issue("pinmux.unassessed", c, "Supply the MCU port.", Severity::unassessed);
                    valid = false;
                }
                continue;
            }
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
        bool complete = true, writable = true;
        std::map<std::string, std::map<unsigned, std::string>> edits;
        std::set<std::string> paths;
        for (const auto& file : files) {
            if (!paths.insert(file.file).second) {
                issue("firmware.duplicate", {b.mcu, ""}, "Supply one snapshot per file.",
                      Severity::error, {file.file});
                writable = false;
            }
            if (!safe_name(file.file) || file.text.find('\0') != file.text.npos) {
                issue("firmware.unassessed", {b.mcu, ""}, "Supply a local text file.",
                      Severity::unassessed, {file.file});
                complete = false;
                continue;
            }
            std::istringstream input(file.text);
            Source src{file.file};
            bool parsed = false;
            std::string peripheral;
            bool grouped = false, names = false;
            for (std::string line; std::getline(input, line);) {
                ++src.line;
                auto comment = line.find("//");
                if (comment != std::string::npos) line.erase(comment);
                line = trim(line);
                if (line.empty() || (named(file.file, "board.h") && line == "#pragma once")) continue;
                if (tree(file.file)) {
                    if (peripheral.empty() && line.starts_with('&') && line.ends_with('{')) {
                        auto id = trim(line.substr(1, line.size() - 2));
                        if (!id.empty() && id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == id.npos) {
                            peripheral = id;
                            grouped = names = false;
                            continue;
                        }
                    }
                    if (!peripheral.empty() && grouped && line == "};") {
                        peripheral.clear();
                        continue;
                    }
                    if (!peripheral.empty() && !names && line == "pinctrl-names = \"default\";") {
                        names = true;
                        continue;
                    }
                }
                const bool group = line.starts_with("pinctrl-0");
                const bool invalid_group = !peripheral.empty() && (!group || grouped);
                if (group) grouped = true;
                for (const auto& record : records(file.file, line)) {
                    const auto req = parse(file.file, record);
                    if (invalid_group || !req || !signals.contains(req->signal)) {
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
                        issue("pinmux.unassessed", c, "Index " + b.fitted.at(b.mcu) + " " +
                              pin.port + " " + r.signal, Severity::unassessed, src);
                        complete = false;
                        continue;
                    }
                    const auto& target = *function(pads.at(pin.port), r.signal);
                    if (!peripheral.empty() && target.stm32_peripheral != peripheral) {
                        issue("binding.unassessed", c, peripheral, Severity::unassessed, src);
                        complete = false;
                        continue;
                    }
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
                    if (drift) {
                        changes.emplace(r.signal, a);
                        auto& next = edits[file.file][src.line];
                        if (group) {
                            if (next.empty()) next = line;
                            if (!replace_label(next, r, pin, target)) writable = false;
                        } else {
                            next = correction(file.file, line, r, pin, target.af);
                            if (next.empty()) writable = false;
                        }
                    } else out.verified.push_back(a);
                }
            }
            if (!peripheral.empty() || (!parsed && complete)) {
                issue("firmware.unassessed", {b.mcu, ""}, "Incomplete configuration", Severity::unassessed, src);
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
        if (complete && invalid.empty() && !changes.empty()) {
            emit(b, pads, changes, out);
            if (writable && !out.patches.empty())
                for (const auto& file : files)
                    if (edits.contains(file.file)) out.updates.push_back(update(file, edits.at(file.file)));
        }
    }

    void modes() {
        for (const auto& state : b.off_states) {
            bool bound = rails.contains(state.rail);
            std::map<std::string, Contact> contacts;
            for (const auto& line : state.lines) {
                for (const auto& device : line.pins) {
                    const auto dot = device.name.find('.');
                    Contact c{device.name.substr(0, dot), device.name.substr(dot + 1)};
                    if (dot == device.name.npos || !b.pins.contains(c) ||
                        b.pins.at(c).net != line.net || b.pins.at(c).supply != state.rail) {
                        bound = false;
                        break;
                    }
                    contacts.emplace(device.name, c);
                    contacts.emplace(line.net, c);
                }
            }
            if (!bound) {
                issue("backpower.unassessed", {}, "Check the off-state pins on " + state.rail,
                      Severity::unassessed);
                continue;
            }
            auto result = backpower::audit({&state, 1}).front();
            for (const auto& f : result.findings) {
                const auto c = contacts.contains(f.subject) ? contacts.at(f.subject) : rails.at(state.rail)->sense;
                issue(f.code, c, state.mode + " / " + f.subject,
                      result.assessed ? Severity::error : Severity::unassessed);
            }
            out.off_states.push_back(std::move(result));
        }
    }

    void steps() {
        auto number_text = [](double x) {
            char buffer[64];
            const auto last = std::to_chars(buffer, buffer + sizeof(buffer), x).ptr;
            return std::string(buffer, last);
        };
        for (std::size_t i = 0; i < out.checklist.size(); ++i) {
            const auto& check = out.checklist[i];
            if (check.sense.citation().empty() || check.ground.citation().empty() ||
                (check.input && check.input->citation().empty())) {
                out.steps.clear();
                return;
            }
            out.steps.push_back({PowerAction::resistance, i, check.sense,
                "Disconnect power. Check for at least " + number_text(check.bounds.min_ground_ohms) +
                " ohms to " + check.ground.citation() + ". Stop if the resistance is lower."});
        }
        for (std::size_t i = 0; i < out.checklist.size(); ++i) {
            const auto& check = out.checklist[i];
            const auto& r = check.bounds;
            if (check.input)
                out.steps.push_back({PowerAction::supply, i, *check.input,
                    "With the output off, set the current limit to " + number_text(r.initial_a) +
                    " A and the voltage trip to " + number_text(r.ovp_v) +
                    " V. Increase the voltage from zero to " + number_text(r.nominal_v) +
                    " V. Stop if the supply reaches the current limit."});
            out.steps.push_back({PowerAction::measure, i, check.sense,
                "Check for " + number_text(r.min_v) + " to " + number_text(r.max_v) +
                " V. Do not exceed " + number_text(r.limit_a) + " A or " +
                number_text(r.max_ripple_v) + " V peak-to-peak ripple. Disconnect power on failure."});
        }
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
                // A live driver can energize a later rail before its supply starts.
                if (rail != pin.supply && (supply.switchable || &source < &supply) && !pin.isolated_when_off &&
                    clamp && source.max_v > *clamp)
                    issue("backpower.clamp", c, path);
            };
            if (b.nets.at(pin.net).kind == Kind::power) driver(pin.net, c);
            for (const auto& [other, p] : b.pins) {
                if (other == c || p.net != pin.net) continue;
                if (p.drives_high) driver(p.supply, other);
                low |= p.drives_low_at_boot;
                auto role = [](const std::string& name) {
                    return name.substr(name.rfind('_') + 1);
                };
                const auto a = role(pin.signal);
                const auto& z = p.signal;
                const auto peer = role(z);
                if (((a == "TX" || a == "RX") && a == peer) ||
                    (a == "SDA" && peer == "SCL") || (a == "SCL" && peer == "SDA") ||
                    (a == "MOSI" && peer == "MISO") || (a == "MISO" && peer == "MOSI"))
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
            const auto bus = net.kind == Kind::i2c;
            if (!bus && net.kind != Kind::reset && !net.open_drain) continue;
            if (!conductance) issue(bus ? "i2c.missing_pull" : "open_drain.missing_pull", c, pin.signal);
            else if (!bus && net.min_pull_ohms == 0 && net.max_pull_ohms == 0) continue;
            else if (!positive(net.min_pull_ohms) || !positive(net.max_pull_ohms) ||
                     net.min_pull_ohms > net.max_pull_ohms)
                issue(bus ? "i2c.unassessed" : "open_drain.unassessed", c, pin.signal, Severity::unassessed);
            else if (1 / conductance < net.min_pull_ohms || 1 / conductance > net.max_pull_ohms)
                issue(bus ? "i2c.impedance" : "open_drain.impedance", c, pin.signal, Severity::warning);
        }
    }
};
} // namespace

Status Report::status() const {
    if (std::ranges::any_of(findings, [](const auto& f) { return f.severity == Severity::unassessed; }))
        return Status::unassessed;
    return findings.empty() ? Status::verified : Status::error;
}

std::string Anchor::citation() const {
    auto valid = [](const std::string& label) {
        return !label.empty() && label.size() <= 128 && label.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_+-/@%~") == label.npos;
    };
    if (!valid(contact.ref) || !valid(contact.pin)) return {};
    return "[" + contact.ref + ".pin" + contact.pin + "]";
}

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

std::optional<std::string> configured_signal(const Firmware& file, const std::string& port) {
    std::istringstream lines(file.text);
    std::map<std::string, std::string> ports;
    std::set<std::string> signals;
    for (std::string line; std::getline(lines, line);) {
        line = trim(line);
        if (line.empty() || line.starts_with("//")) continue;
        for (const auto& record : records(file.file, line)) {
            auto req = parse(file.file, record);
            if (!req || !ports.emplace(req->port, req->signal).second ||
                !signals.insert(req->signal).second) return {};
        }
    }
    if (!ports.contains(port)) return {};
    return ports.at(port);
}

Report analyse(const Board& b, const Database& db, const std::vector<Firmware>& files) {
    const auto part = b.fitted.find(b.mcu);
    const auto model = part == b.fitted.end() ? db.end() : db.find(part->second);
    const std::map<std::string, Pad> empty;
    Audit a{b, model == db.end() ? empty : model->second, {}, {}, {}, {}, {}};
    a.power();
    const bool indexed = a.index();
    if (a.pads.empty() || a.signals.empty()) {
        const auto key = part == b.fitted.end() ? b.mcu : part->second;
        a.issue("mcu.unassessed", {b.mcu, ""}, "Add the exact fitted part and pin table for " + key,
                Severity::unassessed, {"pinmux:" + key});
    } else if (indexed) {
        a.firmware(files);
        if (!a.out.checklist.empty()) {
            a.electrical();
            a.modes();
        }
    }
    if (a.out.findings.empty()) a.steps();
    else a.out.checklist.clear();
    if (a.out.status() == Status::unassessed) {
        a.out.verified.clear();
        a.out.patches.clear();
        a.out.updates.clear();
    }
    return a.out;
}

} // namespace kr::bringup

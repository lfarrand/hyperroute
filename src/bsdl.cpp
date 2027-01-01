// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dft_coverage.hpp"
#include "kr/boundary_scan_ict_proof.hpp"

#include <algorithm>
#include <charconv>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

void require(bool valid) {
    if (!valid) throw std::invalid_argument("Check the BSDL entity, ports, package map and boundary cells.");
}

// VHDL identifiers are case insensitive. Tokenize quoted attribute values separately
// so a comment or an unrelated attribute cannot supply declarations.
class Tokens {
public:
    explicit Tokens(std::string_view text) : rest(text) { advance(); }

    bool done() const { return token.empty(); }
    bool accept(std::string_view value) {
        if (token != value) return false;
        advance();
        return true;
    }
    void expect(std::string_view value) { require(accept(value)); }
    std::string word() {
        require(!done() && name_char(token.front()));
        require(token.size() <= 256);
        auto value = token;
        advance();
        return value;
    }
    int number() {
        const auto value = word();
        int n = 0;
        auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, n);
        require(parsed.ec == std::errc{} && parsed.ptr == end);
        return n;
    }
    std::string package_name() {
        require(token.starts_with('"'));
        const auto name = token.substr(1, token.size() - 2);
        Tokens value(name);
        auto id = value.word();
        require(value.done());
        advance();
        return id;
    }
    std::string literal() {
        std::string value;
        do {
            require(token.starts_with('"'));
            value.append(token, 1, token.size() - 2);
            advance();
        } while (accept("&"));
        expect(";");
        return value;
    }
    void advance() {
        for (;;) {
            rest.remove_prefix(std::min(rest.size(), rest.find_first_not_of(" \t\n\r")));
            if (!rest.starts_with("--")) break;
            rest.remove_prefix(std::min(rest.size(), rest.find_first_of("\r\n")));
        }
        token.clear();
        if (rest.empty()) return;
        if (rest.front() == '"') {
            const auto end = rest.find('"', 1);
            require(end != rest.npos);
            token = rest.substr(0, end + 1);
            rest.remove_prefix(end + 1);
        } else if (name_char(rest.front())) {
            while (!rest.empty() && name_char(rest.front())) {
                char c = rest.front();
                token += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
                rest.remove_prefix(1);
            }
        } else {
            token = rest.front();
            rest.remove_prefix(1);
        }
    }

private:
    static bool name_char(char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    }
    std::string_view rest;
    std::string token;
};

struct Port {
    std::string mode;
    bool vector = false;
    int first = 0;
    int last = 0;
};

using Ports = std::map<std::string, Port>;

void read_ports(Tokens& t, Ports& ports) {
    t.expect("(");
    do {
        std::vector<std::string> names;
        do { names.push_back(t.word()); } while (t.accept(","));
        t.expect(":");
        Port port;
        port.mode = t.word();
        require(port.mode == "IN" || port.mode == "OUT" || port.mode == "INOUT" ||
                port.mode == "BUFFER" || port.mode == "LINKAGE");
        port.vector = t.accept("BIT_VECTOR");
        if (port.vector) {
            t.expect("(");
            port.first = t.number();
            const bool down = t.accept("DOWNTO");
            if (!down) t.expect("TO");
            port.last = t.number();
            require(down ? port.first >= port.last : port.first <= port.last);
            t.expect(")");
        } else {
            t.expect("BIT");
        }
        for (const auto& name : names) require(ports.emplace(name, port).second);
    } while (t.accept(";"));
    t.expect(")");
    t.expect(";");
}

struct Binding {
    std::string pin;
    std::string mode;
};

using PinMap = std::map<std::string, Binding>;

PinMap package_map(Tokens t, const Ports& ports, bool complete) {
    PinMap map;
    std::set<std::string> used, mapped;
    do {
        const auto name = t.word();
        require(ports.contains(name) && mapped.insert(name).second);
        const auto& port = ports.at(name);
        t.expect(":");
        const bool group = t.accept("(");
        int index = port.first;
        for (;;) {
            auto pin = t.word();
            require(used.insert(pin).second);
            // A linkage group can name several supply pins. It has no scan endpoint.
            if (port.mode != "LINKAGE") {
                auto signal = name;
                if (port.vector) signal += "(" + std::to_string(index) + ")";
                map.emplace(signal, Binding{std::move(pin), port.mode});
            }
            if (!group || !t.accept(",")) break;
            if (port.vector) {
                require(index != port.last);
                index += port.first > port.last ? -1 : 1;
            } else {
                require(port.mode == "LINKAGE");
            }
        }
        if (group) t.expect(")");
        require(index == port.last);
    } while (t.accept(","));
    require(t.done());
    if (complete)
        for (const auto& [name, port] : ports) require(port.mode == "LINKAGE" || mapped.contains(name));
    return map;
}

bool supported_cell(std::string_view type) {
    return (type.size() == 4 && type.starts_with("BC_") && type[3] >= '1' && type[3] <= '9') ||
           type == "BC_10";
}

void read_cells(Tokens t, const PinMap& map, BoundaryScanModel& model, scan::Register* reg) {
    std::set<int> indices, controls, required;
    do {
        const int index = t.number();
        require(indices.insert(index).second);
        t.expect("(");
        const auto type = t.word();
        t.expect(",");
        std::string port = t.accept("*") ? "*" : t.word();
        if (t.accept("(")) {
            port += "(" + std::to_string(t.number()) + ")";
            t.expect(")");
        }
        t.expect(",");
        const auto function = t.word();
        t.expect(",");
        const auto safe = t.word();
        const bool gated = t.accept(",");
        int control = -1, disable = -1;
        std::string result;
        if (gated) {
            control = t.number();
            t.expect(",");
            disable = t.number();
            require(disable <= 1);
            t.expect(",");
            result = t.word();
        }
        t.expect(")");
        if (reg) {
            require(index < reg->length && (port == "*" || map.contains(port)));
            const auto pin = port == "*" ? std::string{} : map.at(port).pin;
            reg->cells.emplace(index, scan::Cell{type, port, pin, function, safe, result, control, disable});
            continue;
        }
        if (!supported_cell(type)) continue;
        if (function == "CONTROL" || function == "CONTROLR") controls.insert(index);
        const bool bidir = function == "BIDIR";
        const bool drive = bidir || function == "OUTPUT2" || (function == "OUTPUT3" && gated);
        const bool sense = bidir || function == "INPUT" || function == "OBSERVE_ONLY";
        if (!drive && !sense) continue;
        if (gated) required.insert(control);
        require(map.contains(port));
        const auto& binding = map.at(port);
        require(!drive || binding.mode != "IN");
        auto& access = model.pins[binding.pin];
        access.control |= drive;
        access.observe |= sense;
    } while (t.accept(","));
    for (int control : required) require(controls.contains(control));
    require(t.done());
}

void opcodes(Tokens t, scan::Register& reg) {
    do {
        const auto name = t.word();
        t.expect("(");
        const auto bits = t.word();
        require(reg.opcodes.emplace(name, bits).second);
        t.expect(")");
    } while (t.accept(","));
    require(t.done());
}

BoundaryScanModel parse(std::string_view text, scan::Register* reg) {
    Tokens t(text);
    while (!t.done() && !t.accept("ENTITY")) t.advance();
    BoundaryScanModel model;
    model.entity = t.word();
    t.expect("IS");
    Ports ports;
    std::map<std::string, std::string> packages;
    std::string package, pins, cells;
    bool mapped = false;
    while (!t.accept("END")) {
        require(!t.done());
        if (t.accept("PORT")) {
            require(ports.empty());
            read_ports(t, ports);
        } else if (t.accept("PHYSICAL_PIN_MAP")) {
            require(package.empty());
            t.expect(":");
            t.expect("STRING");
            t.expect(":");
            t.expect("=");
            package = t.package_name();
        } else if (t.accept("CONSTANT")) {
            const auto name = t.word();
            t.expect(":");
            if (!t.accept("PIN_MAP_STRING")) continue;
            t.expect(":");
            t.expect("=");
            require(packages.emplace(name, t.literal()).second);
        } else if (t.accept("ATTRIBUTE")) {
            const bool mapping = t.accept("PIN_MAP");
            const bool boundary = !mapping && t.accept("BOUNDARY_REGISTER");
            if (reg && !mapping && !boundary) {
                const auto key = t.word();
                if (key != "BOUNDARY_LENGTH" && key != "INSTRUCTION_LENGTH" && key != "INSTRUCTION_OPCODE")
                    continue;
                t.expect("OF");
                t.expect(model.entity);
                t.expect(":");
                t.expect("ENTITY");
                t.expect("IS");
                if (key == "INSTRUCTION_OPCODE") {
                    require(reg->opcodes.empty());
                    opcodes(Tokens(t.literal()), *reg);
                } else {
                    int& length = key == "BOUNDARY_LENGTH" ? reg->length : reg->ir_length;
                    require(!length);
                    length = t.number();
                    require(length > 0 && length <= 65536);
                    t.expect(";");
                }
                continue;
            }
            if (!mapping && !boundary) continue;
            t.expect("OF");
            t.expect(model.entity);
            t.expect(":");
            t.expect("ENTITY");
            t.expect("IS");
            if (mapping) {
                require(!mapped);
                mapped = true;
                if (t.accept("PHYSICAL_PIN_MAP")) t.expect(";");
                else {
                    pins = t.literal();
                    require(!pins.empty());
                }
            } else {
                require(cells.empty());
                cells = t.literal();
            }
        } else {
            t.advance();
        }
    }
    t.accept("ENTITY");
    t.accept(model.entity);
    t.expect(";");
    require(t.done() && mapped);
    if (pins.empty()) {
        if (package.empty() && packages.size() == 1) package = packages.begin()->first;
        require(packages.contains(package));
        pins = packages.at(package);
    }
    const auto bindings = package_map(Tokens(pins), ports, reg != nullptr);
    if (reg) {
        require(reg->length && reg->ir_length && !bindings.empty());
        reg->entity = model.entity;
        for (const auto& [name, binding] : bindings) reg->modes.emplace(binding.pin, binding.mode);
    }
    if (!reg || !cells.empty()) read_cells(Tokens(cells), bindings, model, reg);
    return model;
}

}  // namespace

BoundaryScanModel read_bsdl(std::string_view text) {
    return parse(text, nullptr);
}

scan::Register scan::parse_bsdl(std::string_view text) {
    Register reg;
    parse(text, &reg);
    return reg;
}

}  // namespace kr

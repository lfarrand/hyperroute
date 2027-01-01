// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/ai_bringup_test_gen.hpp"

#include "kr/ai_bom_datasheet_indexer.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/part_data.hpp"
#include "kr/schematic_writer.hpp"

#include <fstream>
#include <stdexcept>

namespace kr::bringup {
namespace {
namespace fs = std::filesystem;

Report refuse(std::string code, std::string file, std::string detail, Contact contact = {},
              std::string net = {}) {
    Report out;
    out.findings.push_back({code, Severity::unassessed, contact, net, {file}, detail});
    return out;
}

// Check the name before the first file operation. Do not search include paths.
std::string read_local(const fs::path& directory, const std::string& name) {
    const fs::path relative(name);
    if (relative.has_root_path() || relative.empty() || relative.lexically_normal() != relative ||
        name.find_first_of("\\:") != name.npos)
        throw std::invalid_argument("Use a local project file name.");
    const auto path = directory / relative;
    if (!bom_datasheet::local_path(path) || !fs::is_regular_file(path))
        throw std::invalid_argument("Supply a regular local file.");
    const auto size = fs::file_size(path);
    if (size > 32 * 1024 * 1024) throw std::invalid_argument("The file exceeds 32 MiB.");
    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size)) ||
        input.peek() != std::char_traits<char>::eof() || input.bad() || bytes.find('\0') != bytes.npos)
        throw std::invalid_argument("Supply a complete text file.");
    return bytes;
}

Report inspect_sheet(const ExtractedSchematicNetlist& sheet, const std::string& file, Board& b, bool strict) {
    std::map<Contact, SchematicComponentPin> pins;
    b.pulls.clear();
    for (const auto& part : sheet.components) {
        if (part.dnp) continue;
        const auto& ref = part.reference;
        if (strict && b.fitted.contains(ref) && b.fitted.at(ref) != part.value)
            return refuse("schematic.bom", file, "Check the fitted part.", {ref, ""});
        if (ref == b.mcu && (!b.fitted.contains(ref) || b.fitted.at(ref) != part.value))
            return refuse("schematic.part", file, "Check the exact fitted MCU part.", {ref, ""});
        for (const auto& pin : part.pins) {
            Contact c{ref, pin.number};
            if (!pins.emplace(c, pin).second)
                return refuse("schematic.duplicate", file, "Check the pin number.", c);
            if (!b.nets.contains(pin.net_name)) continue;
            if (pin.electrical_type == "open_collector") b.nets.at(pin.net_name).open_drain = true;
            if (ref == b.mcu && !b.pins.contains(c))
                return refuse("schematic.missing", file, "Supply the MCU pin record.", c, pin.net_name);
        }
        if (!ref.starts_with('R') || part.pins.size() != 2) continue;
        for (unsigned i : {0u, 1u}) {
            const auto& a = part.pins[i];
            const auto& z = part.pins[1 - i];
            if (!b.nets.contains(a.net_name) || !b.nets.contains(z.net_name)) continue;
            auto supply = [&](const std::string& net) {
                auto kind = b.nets.at(net).kind;
                return kind == Kind::power || kind == Kind::ground;
            };
            if (supply(a.net_name) || !supply(z.net_name)) continue;
            auto value = parse_passive_value(part.value, ref);
            if (!value || !value->resistance_ohm)
                return refuse("pull.unassessed", file, "Supply the resistance.", {ref, a.number});
            b.fitted.try_emplace(ref, part.value);
            b.pins.try_emplace(Contact{ref, a.number}, Pin{a.net_name});
            b.pins.try_emplace(Contact{ref, z.number}, Pin{z.net_name});
            b.pulls.push_back({{ref, a.number}, {ref, z.number}, *value->resistance_ohm});
        }
    }
    for (auto& [c, pin] : b.pins) {
        if (!pins.contains(c) || pins.at(c).net_name != pin.net)
            return refuse("schematic.net", file, "Check the fitted pin and net.", c, pin.net);
        const auto& name = pins.at(c).name;
        if (c.ref == b.mcu && !pin.port.empty() && name != pin.port)
            return refuse("schematic.port", file, "Check the MCU port.", c, pin.net);
        if (c.ref != b.mcu && pin.signal.empty()) pin.signal = name;
    }
    return {};
}
} // namespace

Guide generate_project(const BenchProject& project, Board board, const Database& db) {
    Guide blocked;
    try {
        const auto sheet = extract_schematic_netlist_memory(project.root_sheet, project.sheets);
        const auto status = inspect_sheet(sheet, project.root_sheet, board, true);
        if (status.findings.empty()) return generate_on_pcb(project.pcb, board, db, project.firmware);
        for (const auto& f : status.findings) blocked.refusals.push_back(f.code + " " + f.detail);
    } catch (const std::exception& error) {
        blocked.refusals.push_back(error.what());
    }
    return blocked;
}

Report analyse_project(const Project& project, Board b, const Database& db) {
    std::string file;
    try {
        auto load = [&](const std::string& name) {
            file = name;
            return read_local(project.directory, name);
        };
        std::map<std::string, std::string> sheets;
        sheets.emplace(project.root_sheet, load(project.root_sheet));
        for (const auto& name : project.child_sheets) sheets.emplace(name, load(name));
        file = project.root_sheet;
        const auto sheet = extract_schematic_netlist_memory(file, sheets);
        auto status = inspect_sheet(sheet, file, b, false);
        if (!status.findings.empty()) return status;
        const auto pcb = read_dsn(load(project.pcb_dsn));
        if (!pcb.pins_not_found.empty())
            return refuse("pcb.missing", file, "Resolve the PCB pins.");
        std::map<Contact, std::size_t> pads;
        for (std::size_t i = 0; i < pcb.pads.size(); ++i) {
            const auto& pad = pcb.pads[i];
            Contact c{pad.ref, pad.pin};
            if (b.pins.contains(c) && !pads.emplace(c, i).second)
                return refuse("pcb.duplicate", file, "Select a unique pad.", c);
        }
        for (auto& [c, pin] : b.pins) {
            if (!pads.contains(c))
                return refuse("pcb.missing", file, "Add the pad.", c, pin.net);
            const auto& pad = pcb.pads.at(pads.at(c));
            if (pad.net < 0 || pcb.nets.at(pad.net).name != pin.net)
                return refuse("pcb.net", file, "Check the pad net.", c, pin.net);
            if (!pin.accessible) continue;
            auto& probe = *pin.accessible;
            const auto layer = pcb.layer_index(probe.layer);
            if (layer < 0 || !pad.on_layer(layer))
                return refuse("pcb.layer", file, "Check the probe surface.", c, pin.net);
            probe.x_mm = pad.pos.x / 1000;
            probe.y_mm = pad.pos.y / 1000;
            probe.pad_index = pads.at(c);
        }
        std::vector<Firmware> files;
        for (const auto& name : project.firmware) files.push_back({name, load(name)});
        auto result = analyse(b, db, files);
        if (result.findings.empty() && result.steps.empty())
            return refuse("pcb.citation", project.pcb_dsn, "Use unambiguous probe labels.");
        return result;
    } catch (const std::exception& e) {
        return refuse("project.unassessed", file, e.what());
    }
}
} // namespace kr::bringup

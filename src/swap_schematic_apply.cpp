// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/swap_schematic_apply.hpp"

#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include "kr/board_input.hpp"
#include "kr/schematic_writer.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

namespace fs = std::filesystem;
using Sheets = std::map<std::string, std::string>;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument("schematic swap: " + message);
}

std::string read_file(const fs::path& file) {
    std::ifstream stream;
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream.open(file, std::ios::binary | std::ios::ate);
    std::string bytes(static_cast<std::size_t>(stream.tellg()), '\0');
    stream.seekg(0);
    stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}

void write_file(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream stream;
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream.open(file, std::ios::binary);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.close();
}

const KiCadSExpr& one(const KiCadSExpr& node, const char* key) {
    const auto children = node.find_all(key);
    require(children.size() == 1, std::string("missing or ambiguous ") + key);
    return *children.front();
}

std::string field(const KiCadSExpr& node, const char* key) {
    return one(node, key).atom_at(1);
}

std::string property(const KiCadSExpr& node, const std::string& key) {
    std::string result;
    for (const auto* prop : node.find_all("property")) {
        if (prop->atom_at(1) != key) continue;
        require(result.empty(), "ambiguous " + key);
        result = prop->atom_at(2);
    }
    require(!result.empty(), "missing " + key);
    return result;
}

// The item 260 reader exposes the two directions, but ignores the duplicate
// top-level list consumed by other tools. Reject conflicting instructions.
void check_summary(std::string_view json, const SwapChangeRecord& record) {
    detail::JsonValue document;
    std::string error;
    require(detail::StrictJsonParser(json).parse(document, error), "invalid change record");
    require(document.obj_val.contains("final_assignments"), "missing assignment summary");
    const auto& summary = document.obj_val.at("final_assignments");
    const auto& assignments = record.forward.final_assignments;
    require(summary.kind == detail::JsonValue::Kind::Array && summary.arr_val.size() == assignments.size(),
            "incomplete assignment summary");
    for (std::size_t i = 0; i < assignments.size(); ++i) {
        const auto& row = summary.arr_val[i].obj_val;
        const auto& pin = assignments[i];
        const auto matches = [&](const char* key, const std::string& value) {
            const auto it = row.find(key);
            return it != row.end() && it->second.kind == detail::JsonValue::Kind::String &&
                   it->second.str_val == value;
        };
        require(row.size() == 4 && matches("ref", pin.ref) && matches("pad", pin.pad) &&
                matches("old_net", pin.old_net) && matches("new_net", pin.new_net),
                "assignment summary disagrees with forward direction");
    }
}

// Resolve each child exactly once before the item 400 traversal. A repeated
// file would edit every instance of that sheet, including unapproved units.
void check_tree(const std::string& root, const Sheets& sheets) {
    std::vector<std::string> pending{root};
    std::set<std::string> seen;
    while (!pending.empty()) {
        const auto file = pending.back();
        pending.pop_back();
        require(seen.insert(file).second && sheets.contains(file), "unknown or repeated sheet " + file);
        const auto tree = parse_kicad_sexpr(sheets.at(file));
        std::set<std::string> child_ids;
        for (const auto* child : tree.find_all("sheet")) {
            const auto id = field(*child, "uuid");
            require(!id.empty() && child_ids.insert(id).second, "missing or duplicate child sheet UUID");
            const auto name = property(*child, "Sheetfile");
            const fs::path path(name);
            require(!path.has_root_path(), "absolute child sheet path");
            pending.push_back((fs::path(file).parent_path() / path).lexically_normal().generic_string());
        }
    }
    require(seen.size() == sheets.size(), "unused sheet in approval");
}

SchematicNetlist pins_of(const ExtractedSchematicNetlist& netlist) {
    SchematicNetlist result;
    for (const auto& c : netlist.components) {
        for (const auto& pin : c.pins) {
            SchematicNetlistPin entry{c.reference, pin.number, pin.net_name, pin.name, pin.electrical_type};
            auto [it, added] = result.pins.emplace(SwapPad{c.reference, pin.number}, entry);
            require(added || it->second.net == entry.net, "conflicting shared pin");
        }
    }
    return result;
}

struct Terminal {
    SwapGate gate;
    std::string file;
    std::string prefix;
    std::string library;
    std::string type;
    std::set<std::string> unit_pins;
};

using Terminals = std::map<SwapPad, Terminal>;

Terminals locate(const ExtractedSchematicNetlist& netlist, const Sheets& sheets,
                 const std::map<SwapPad, SwapGate>& approved) {
    Terminals result;
    for (const auto& c : netlist.components) {
        const auto moving = [&](const auto& pin) { return approved.contains({c.reference, pin.number}); };
        if (std::none_of(c.pins.begin(), c.pins.end(), moving)) continue;
        const auto tree = parse_kicad_sexpr(sheets.at(c.sheetfile));
        const KiCadSExpr* symbol = nullptr;
        for (const auto* s : tree.find_all("symbol")) {
            if (field(*s, "uuid") != c.uuid) continue;
            require(!symbol, "duplicate symbol UUID");
            symbol = s;
        }
        require(symbol && !c.uuid.empty(), "missing symbol");
        const auto& instance = one(one(one(*symbol, "instances"), "project"), "path");
        const auto unit = field(*symbol, "unit");
        const auto path = "/" + netlist.root_uuid + c.path.substr(0, c.path.rfind('/'));
        require(instance.atom_at(1) == path && field(instance, "reference") == c.reference &&
                field(instance, "unit") == unit, "inconsistent symbol instance");
        const auto lib = field(*symbol, "lib_id");
        std::set<std::string> common;
        for (const auto* def : one(tree, "lib_symbols").find_all("symbol")) {
            if (def->atom_at(1) != lib) continue;
            for (const auto* part : def->find_all("symbol")) {
                const auto& name = part->atom_at(1);
                const auto style = name.rfind('_');
                if (style == std::string::npos || !name.substr(0, style).ends_with("_0")) continue;
                for (const auto* pin : part->find_all("pin")) common.insert(field(*pin, "number"));
            }
        }
        std::set<std::string> members;
        for (const auto& pin : c.pins)
            if (!common.contains(pin.number)) members.insert(pin.number);
        for (const auto& pin : c.pins) {
            if (!moving(pin)) continue;
            const SwapPad pad{c.reference, pin.number};
            const auto& gate = approved.at(pad);
            require(gate.reference == c.reference && gate.sheet_path == path && gate.unit > 0 &&
                    std::to_string(gate.unit) == unit, "wrong gate identity");
            require(members.contains(pin.number) && pin.electrical_type != "power_in" &&
                    pin.electrical_type != "power_out", "shared or supply pin");
            require(result.emplace(pad, Terminal{gate, c.sheetfile, c.sheetname, lib,
                                                 pin.electrical_type, members}).second,
                    "ambiguous moving pin");
        }
    }
    require(result.size() == approved.size(), "missing moving pin");
    return result;
}

void check_units(const SwapContract& contract, const SwapRecord& swap, const Terminals& terminals) {
    require(terminals.size() == swap.moves.size(), "incomplete gate identities");
    for (const auto& move : swap.moves) {
        require(terminals.contains(move.from) && terminals.contains(move.to), "unapproved terminal");
        const auto& a = terminals.at(move.from);
        const auto& b = terminals.at(move.to);
        require(a.library == b.library && a.type == b.type, "unequal terminals");
        for (const auto& group : contract.groups) {
            if (group.ref != move.from.first) continue;
            for (const auto& unit : group.units) {
                std::set<std::string> pads;
                for (const auto& [role, pin] : unit.terminals) pads.insert(pin);
                if (!pads.contains(move.from.second)) continue;
                if (group.type == SwapUnitType::Pins) {
                    require(a.gate == b.gate, "pin swap crosses units");
                } else {
                    require(group.type == SwapUnitType::Channels && a.gate != b.gate &&
                            pads == a.unit_pins, "not a complete gate");
                }
            }
        }
    }
}

// Try each matching label by UUID on a private copy. Accept it only if it
// changes exactly this pin. In particular, never rename a project-wide net.
Sheets edit(const std::string& root, const Sheets& sheets, const Terminals& terminals,
            const SwapChangeDirection& direction) {
    auto result = sheets;
    for (const auto& assignment : direction.final_assignments) {
        const SwapPad pad{assignment.ref, assignment.pad};
        const auto& terminal = terminals.at(pad);
        auto& text = result.at(terminal.file);
        const auto tree = parse_kicad_sexpr(text);
        auto expected = pins_of(extract_schematic_netlist_memory(root, result));
        require(expected.pins.at(pad).net == assignment.old_net, "wrong original net");
        expected.pins.at(pad).net = assignment.new_net;
        std::string selected;
        for (const auto& node : tree.items) {
            if (!node.is_list || (node.head() != "global_label" && node.head() != "label")) continue;
            const std::string prefix = node.head() == "label" ? terminal.prefix : "";
            if (prefix + node.atom_at(1) != assignment.old_net || !assignment.new_net.starts_with(prefix)) continue;
            SchematicLabelUpdate update;
            update.kind = node.head();
            update.target_uuid = field(node, "uuid");
            update.text = assignment.new_net.substr(prefix.size());
            SchematicEditSpec edits;
            edits.update_labels.push_back(update);
            const auto trial = apply_schematic_edits(text, edits);
            require(trial.updated_count == 1, "ambiguous label");
            const auto original = std::exchange(text, trial.updated_text);
            const auto actual = pins_of(extract_schematic_netlist_memory(root, result));
            text = original;
            if (actual.pins.size() != expected.pins.size()) continue;
            if (!std::all_of(expected.pins.begin(), expected.pins.end(), [&](const auto& entry) {
                    return actual.pins.at(entry.first).net == entry.second.net;
                })) continue;
            require(selected.empty(), "ambiguous connection");
            selected = trial.updated_text;
        }
        require(!selected.empty(), "no independently editable label for " + pad.first + "." + pad.second);
        text = std::move(selected);
    }
    return result;
}

void check_parity(const SchematicNetlist& netlist, const KiCadPcb& pcb) {
    const auto comparison = compare_schematic_netlist_with_board(netlist, pcb);
    if (!comparison.matched) throw std::invalid_argument(comparison.differences.front().message);
}

}  // namespace

SwapSchematicApproval apply_swap_to_schematic(
    const fs::path& source_board, const fs::path& destination, std::string_view contract_json,
    const SwapSchematicApproval& approval, const SwapSchematicVerifier& verify) {
    require(source_board.extension() == ".kicad_pcb" && !destination.filename().empty() &&
            !fs::exists(destination) && verify, "invalid source, destination or verifier");
    const auto record = parse_swap_change_record_json(approval.change_json);
    const auto bytes = read_file(source_board);
    require(record.accepted && record.board_sha256_before == input_sha256(bytes) &&
            approval.contract_sha256 == input_sha256(contract_json), "unapproved or stale board or contract");
    check_summary(approval.change_json, record);
    const auto root = source_board.stem().string() + ".kicad_sch";
    const auto dir = source_board.parent_path();
    Sheets sheets;
    for (const auto& [name, hash] : approval.sheet_sha256) {
        const fs::path path(name);
        require(name.find('\0') == std::string::npos && !path.has_root_path() && path.extension() == ".kicad_sch" &&
                path.lexically_normal().generic_string() == name && !name.starts_with("../"),
                "unsafe sheet filename");
        auto& text = sheets[name];
        text = read_file(dir / path);
        require(input_sha256(text) == hash, "stale sheet " + name);
    }
    const auto pcb = read_kicad_pcb(bytes);
    const auto contract = parse_swap_contract_json(contract_json);
    const auto verified = verify_swap_permutation(pcb, contract, record.forward.moves);
    require(verified.accepted && !verified.final_assignments.empty(), "ineligible permutation");
    check_tree(root, sheets);
    const auto source = extract_schematic_netlist_memory(root, sheets);
    require(!source.root_uuid.empty(), "missing root sheet UUID");
    check_parity(pins_of(source), pcb);
    const auto terminals = locate(source, sheets, approval.gates);
    check_units(contract, verified, terminals);

    std::string board;
    const auto canonical = build_swap_change_record(pcb, verified, &board, false);
    require(canonical.accepted && format_swap_change_record_json(record) == format_swap_change_record_json(canonical),
            "change record differs from verified permutation");
    const auto changed = edit(root, sheets, terminals, canonical.forward);
    const auto after = read_kicad_pcb(board);
    check_parity(pins_of(extract_schematic_netlist_memory(root, changed)), after);

    std::string restored;
    const auto reverse = build_swap_change_record(
        after, verify_swap_permutation(after, contract, canonical.inverse.moves), &restored, false);
    require(reverse.accepted && restored == bytes && edit(root, changed, terminals, reverse.forward) == sheets,
            "inverse does not restore original bytes");
    auto inverse = approval;
    inverse.change_json = format_swap_change_record_json(reverse);
    for (const auto& [name, text] : changed) inverse.sheet_sha256.at(name) = input_sha256(text);

    auto stage = destination;
    stage += ".staging";
    require(fs::create_directory(stage), "staging directory already exists");
    try {
        const auto staged_board = stage / source_board.filename();
        write_file(staged_board, board);
        for (const auto& [name, text] : changed) write_file(stage / name, text);
        for (const auto* ext : {".kicad_pro", ".kicad_dru"}) {
            const auto name = source_board.stem().string() + ext;
            if (fs::exists(dir / name)) fs::copy_file(dir / name, stage / name);
        }
        const auto checks = verify(staged_board);
        require(checks.erc_clean && checks.drc_clean && checks.schematic_parity_clean &&
                checks.copper_netlist_clean, "ERC, DRC, schematic parity or copper check failed");
        check_parity(parse_kicad_schematic_netlist(checks.exported_netlist), after);
        require(read_file(staged_board) == board && read_file(source_board) == bytes, "board changed during checks");
        for (const auto& [name, text] : changed)
            require(read_file(stage / name) == text && read_file(dir / name) == sheets.at(name),
                    "sheet changed during checks");
        require(!fs::exists(destination), "destination appeared during checks");
        fs::rename(stage, destination);
    } catch (...) {
        fs::remove_all(stage);
        throw;
    }
    return inverse;
}

}  // namespace kr

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/design_block.hpp"

#include "kr/copper_connected.hpp"
#include "kr/native_board_model.hpp"
#include "kr/schematic_writer.hpp"

#include <map>
#include <stdexcept>

namespace kr {

void check_design_block(const ExtractedSchematicNetlist& schematic, const NativeBoardModel& model,
                        std::string_view sheet_path) {
    auto member = [&](std::string_view path) {
        const auto slash = path.rfind('/');
        return slash != path.npos && path.substr(0, slash) == sheet_path;
    };
    std::map<std::string, const KiCadFootprint*> footprints;
    for (const auto& fp : model.pcb.footprints) {
        const auto* node = model.pcb.root.items.at(fp.top_level_index).find("path");
        if (!node) continue;
        const auto& path = node->atom_at(1);
        if (member(path) && !footprints.emplace(path, &fp).second)
            throw std::invalid_argument("Duplicate block footprint path " + path);
    }
    std::map<std::string, std::string> nets, inverse;
    for (const auto& part : schematic.components) {
        if (!member(part.path)) continue;
        const auto entry = footprints.find(part.path);
        if (entry == footprints.end()) throw std::invalid_argument("Missing footprint " + part.path);
        const auto& fp = *entry->second;
        footprints.erase(entry);
        if (fp.reference != part.reference || fp.library_id != part.footprint || fp.value != part.value ||
            fp.dnp != part.dnp)
            throw std::invalid_argument("Wrong block variant " + part.reference);
        std::map<std::string, std::string> pads;
        for (const auto& pad : fp.pads) {
            if (!pad.pad_number.empty() && !pads.emplace(pad.pad_number, pad.net_name).second)
                throw std::invalid_argument("Ambiguous pad " + fp.reference);
        }
        for (const auto& pin : part.pins) {
            auto pad = pads.extract(pin.number);
            if (!pad || pad.mapped().empty() || pin.net_name.empty())
                throw std::invalid_argument("Unbound pin " + fp.reference + "." + pin.number);
            if (nets.emplace(pin.net_name, pad.mapped()).first->second != pad.mapped() ||
                inverse.emplace(pad.mapped(), pin.net_name).first->second != pin.net_name)
                throw std::invalid_argument("Split or merged net " + pin.net_name);
        }
        if (!pads.empty()) throw std::invalid_argument("Extra pad " + fp.reference);
    }
    if (nets.empty() || !footprints.empty()) throw std::invalid_argument("Incomplete block path");
    // Edge clearance alone does not reject an entire channel outside the board.
    const auto& board = model.board;
    for (const auto& pad : board.pads) {
        if (pad.net >= 0 && inverse.contains(board.nets.at(pad.net).name) &&
            board.pad_place(pad) != PadPlace::OnBoard)
            throw std::invalid_argument("DRC: pad crosses the board edge " + pad.ref);
    }
    for (const auto& zone : model.pcb.zones) {
        if (!inverse.contains(zone.net_name)) continue;
        for (auto p : zone.outline_um) {
            if (!board.inside_outline({p.x, -p.y}))
                throw std::invalid_argument("DRC: zone outside the board " + zone.uuid);
        }
    }
    RouteResult result;
    result.nets.resize(board.nets.size());
    for (const auto& [name, logical] : inverse) {
        const int index = board.net_index(name);
        if (index < 0 || board.nets.at(index).pads.empty() || !copper_connected(board, result, index, true))
            throw std::invalid_argument("Open block net " + logical);
    }
}

}  // namespace kr

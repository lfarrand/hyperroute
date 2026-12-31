// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/channel_arrays.hpp"
#include "kr/dru_rules.hpp"
#include "kr/schematic_writer.hpp"
#include "kr/zone_refill_preview.hpp"

#include <filesystem>
#include <map>
#include <set>

namespace kr {

using RoomNames = std::map<std::string, std::string>;
struct ChannelInstance {
    std::string path;
    ChannelArraySlice slice;
    RoomNames refs, nets; // logical role -> flattened name
    std::set<std::string> shared = {};
};
struct RepeatSheet {
    std::string expression;
    std::vector<std::string> refs, nets;
    int count = 0; // N
    std::string ref_format = "{ref}_CH{index}", net_format = "{net}_CH{index}";
    std::set<std::string> shared = {};
};
std::vector<ChannelInstance> compile_channels(const RepeatSheet &sheet);

struct ChannelMapping {
    RoomNames refs, nets;
};
ChannelMapping channel_mapping(const ChannelInstance &from, const ChannelInstance &to);

// Quote one exact room name for the rule engine and the workbook.
std::string room_scope(std::string_view name);

struct BoardRoom {
    std::string name, binding; // channel path or design block
    std::vector<Vec2> boundary_um;
    RoomNames overrides = {};
    std::string scope() const;
    RuleAreaSpec rule_area() const;
    bool contains(Vec2 point) const;
    bool contains(const Shape &shape) const;
    bool contains(const KiCadArc &arc) const;
    bool contains(const KiCadPad &pad) const;
    bool contains(const KiCadVia &via) const;
    bool contains(const KiCadSegment &track) const;
    bool contains(const KiCadZone &zone) const;
};

struct RoomTarget {
    ChannelInstance channel;
    BoardRoom room;
    Vec2 anchor_um;        // image of the source anchor
    int quarter_turns = 0; // positive from +X towards +Y
    bool flip = false;     // reflect X before rotation and reverse the copper stack
};

// Each result is a new, independent fragment. Commit the entire returned vector
// together. Nothing in the source or the destination board is edited on failure.
std::vector<KiCadPcb> copy_room_formats(const ChannelInstance &from, const BoardRoom &source, Vec2 anchor_um,
                                        const KiCadPcb &fragment, const std::vector<RoomTarget> &targets,
                                        const std::vector<std::string> &copper = {"F.Cu", "B.Cu"});

struct DesignSnippet {
    std::string schematic, pcb; // native fragment documents
    BoardRoom room;
    RoomNames pin_nets; // "reference.pad" -> net
};
// Digest covers the entire length-framed payload. Substitution is single pass.
// Paste requires an exact pin/net contract after parameter expansion.
std::string archive_snippet(const DesignSnippet &snippet);
DesignSnippet paste_snippet(std::string_view archive, const RoomNames &parameters, const RoomNames &expected_pin_nets);

struct RepeatCircuit {
    RepeatSheet sheet;  // Leave refs and nets empty to derive them from the pins.
    std::vector<SchematicComponent> parts;
    Vec2 origin_um{}, size_um{}, pitch_um{};
};

struct RoomChannel {
    BoardRoom room;
    ChannelArraySlice slice;
    std::map<std::string, SchematicComponent> parts;  // Role to compiled component.
    RoomNames nets;  // Pin net in the template to physical net.
    std::set<std::string> shared;
};

// Use one sheet definition for each range. Replace room boundaries for manual rooms.
std::vector<RoomChannel> compile_circuits(const std::vector<RepeatCircuit>& sheets);

struct RoomTransform {
    Vec2 offset_um{};  // Rotate about (0,0) first. Then add the offset.
    int quarter_turns = 0;  // From +X towards +Y in board coordinates.
    Vec2 apply(Vec2 point) const;
};

struct CircuitTarget {
    RoomChannel channel;
    RoomTransform transform;
};

struct RoomCommand {
    std::string before, after;
    std::string apply(std::string_view board, bool undo = false) const;
};

// The destination footprints must exist. The target rooms must have no routed copper.
RoomCommand copy_room_formats(const ZoneRefillInput& board, const RoomChannel& source,
                              const std::vector<CircuitTarget>& targets,
                              const ZoneRefillRunner& runner = kicad_zone_runner());

// For a regular array, align the first vertex of every room with that of the source.
RoomCommand copy_room_formats(const ZoneRefillInput& board, const std::vector<RoomChannel>& channels,
                              size_t source_index, const ZoneRefillRunner& runner = kicad_zone_runner());

struct SnippetPaste {
    std::string schematic;  // New sheet document.
    RoomCommand pcb;
};

// Store one complete leaf sheet and its board in each local library file.
void save_design_snippet(const std::filesystem::path& file, const std::string& schematic,
                         const ZoneRefillInput& board, const ZoneRefillRunner& runner = kicad_zone_runner());
SnippetPaste paste_design_snippet(const std::filesystem::path& file, const ZoneRefillInput& destination,
                                  const RoomNames& refs, const RoomNames& nets, RoomTransform transform,
                                  const ZoneRefillRunner& runner = kicad_zone_runner());

}  // namespace kr

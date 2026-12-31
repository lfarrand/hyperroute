// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/channel_arrays.hpp"
#include "kr/dru_rules.hpp"

#include <map>
#include <set>

namespace kr {
using RoomNames = std::map<std::string, std::string>;
struct ChannelInstance {
    std::string path;
    ChannelArraySlice slice;
    RoomNames refs, nets; // logical role -> flattened name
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

struct BoardRoom {
    std::string name, binding; // channel path or design block
    std::vector<Vec2> boundary_um;
    RoomNames overrides = {};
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
} // namespace kr

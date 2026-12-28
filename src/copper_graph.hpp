// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Physical copper contact graph and Dijkstra path search shared by item 203
// (protection_audit.cpp) and item 344 (ground_join_audit.cpp).

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/protection_audit.hpp"

namespace kr::detail {

using CopperLayerMask = std::uint64_t;

struct CopperPiece {
    Shape shape;
    CopperLayerMask layers = 0;
    bool certain = true;  // False: the copper can be smaller than this shape.
    Box box;
};

enum class CopperObjectType { Pad, Track, Arc, Via, Zone, Graphic };

const char* copper_object_text(CopperObjectType type);

struct CopperNode {
    CopperObjectType type = CopperObjectType::Graphic;
    int part = -1;  // Index in CopperGraph::parts for a pad (or -1 for non-pad).
    std::string ref;
    std::string pad;
    std::string net;
    std::string uuid;
    CopperLayerMask layers = 0;
    bool unfilled_zone = false;  // The outline can only join copper of its own net.
    Vec2 pos;
    Box box;
    std::vector<CopperPiece> copper;

    void add(Shape shape, CopperLayerMask mask, bool certain) {
        const Box b = shape.bbox();
        if (mask == 0 || b.empty()) return;
        layers |= mask;
        box.add(b);
        copper.push_back({std::move(shape), mask, certain, b});
    }
};

struct CopperPart {
    const KiCadFootprint* footprint = nullptr;
    bool unique_ref = true;
    bool same_numbers_joined = false;                     // KiCad: duplicate_pad_numbers_are_jumpers
    std::vector<std::vector<std::string>> jumper_groups;  // KiCad: jumper_pad_groups
    std::vector<std::vector<std::string>> net_tie_groups; // KiCad: net_tie_pad_groups
    std::vector<int> nodes;
    std::map<std::string, std::vector<int>> pads;
};

struct CopperEdge {
    int to = -1;
    bool certain = true;
    int part = -1;  // The part with this internal path. -1 for a copper contact.
};

using CopperLinks = std::vector<std::vector<CopperEdge>>;

struct CopperGraph {
    std::vector<std::string> layer_names;
    std::vector<CopperPart> parts;
    std::vector<CopperNode> nodes;
    CopperLinks contacts;

    // A hub joins all pads of a part that has no data (or a shared shield hub beyond parts).
    int hub(int part) const { return static_cast<int>(nodes.size()) + part; }
    bool is_hub(int id) const { return id >= static_cast<int>(nodes.size()); }
    std::size_t size() const { return nodes.size() + parts.size(); }
};

struct CopperReach {
    int possible = -1;  // Number of possible links on the path. -1: not reached.
    int hops = 0;
    int previous = -1;
    CopperEdge edge;
};

void add_copper_link(CopperLinks& links, int a, int b, bool certain, int part);
CopperGraph build_copper_graph(const KiCadPcb& pcb);
// Rebuild physical contacts for an existing set of nodes (including DC copper).
void find_copper_contacts(CopperGraph& graph);

// Find the paths with the smallest number of possible links, then the smallest number of links.
std::vector<CopperReach> search_copper_graph(
    const CopperGraph& graph,
    const CopperLinks& links,
    const std::vector<int>& from,
    const std::vector<bool>* blocked_nodes = nullptr,
    const std::set<std::pair<int, int>>* blocked_contacts = nullptr);

std::string copper_layer_text(const CopperGraph& graph, CopperLayerMask layers);

std::vector<ProtectionPathStep> read_copper_path(
    const CopperGraph& graph,
    const std::vector<CopperReach>& reach,
    int to);

}  // namespace kr::detail

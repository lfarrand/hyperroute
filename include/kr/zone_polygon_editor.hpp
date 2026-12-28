// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"
#include "kr/kicad_pcb.hpp"

#include <optional>
#include <string>
#include <vector>

namespace kr {

// All coordinates and distances are in nm. The last edge goes back to the first point.
struct ZonePolygon {
    using Ring = std::vector<exact::Point>;
    std::string net;
    std::vector<std::string> layers;
    int priority = 0;
    int clearance = 200000;
    int thermal_gap = 250000;
    int thermal_bridge_width = 300000;
    std::string connect_pads = "thermal";
    Ring outline;
    std::vector<Ring> cutouts;
    static constexpr bool fill_stale = true;
    bool operator==(const ZonePolygon&) const = default;
};

// Keep the exact board bytes for undo. Refuse to overwrite a later change.
class ZonePolygonCommand {
public:
    static constexpr bool fill_stale = true;
    void undo(std::string& board) const;
    void redo(std::string& board) const;

private:
    friend class ZonePolygonEditor;
    ZonePolygonCommand() = default;
    std::string before_, after_;
};

class ZonePolygonEditor {
public:
    // To change a zone, supply its index in KiCadPcb::zones.
    explicit ZonePolygonEditor(const KiCadPcb& board, std::optional<std::size_t> index = {});
    // Use the draft to set rules or change individual points.
    ZonePolygon& draft();
    void start_cutout();
    void add_vertex(exact::Point cursor, bool free_angle = false);
    // Supply the current Shift state for each event. The preview includes the closing
    // edge and, if necessary, one more corner. An optional cursor shows the next click.
    ZonePolygon preview(bool free_angle = false, std::optional<exact::Point> cursor = {}) const;
    void finish_ring(bool free_angle = false);
    void cancel();
    // Call redo to apply the command. A failed check leaves the draft open.
    ZonePolygonCommand commit();

private:
    std::string source_;
    std::optional<std::size_t> index_;
    std::optional<ZonePolygon> draft_;
    bool drawing_ = false;
};

}  // namespace kr

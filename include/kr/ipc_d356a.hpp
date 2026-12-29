// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct KiCadPcb;

// Physical coordinates in nm, Y up. R is the clockwise IPC angle in degrees.
// Empty net means an isolated site. The mask bits mean covered, front=1, back=2.
struct IpcD356aPoint {
    enum class Kind { ViaSpan = 307, Through = 317, Surface = 327, Tooling = 367 };
    Kind kind = Kind::Surface;
    std::string net, reference, pin;
    std::int64_t x_nm = 0, y_nm = 0;
    std::int64_t width_nm = 0, height_nm = 0;  // zero height for round, both zero for buried
    std::int64_t drill_nm = 0;                // minor diameter for an unplated slot
    int rotation = 0;
    int access = 0;  // 0 both, 1 front, 2 back. For 307 the span is authoritative.
    int mask = 0;
    int first_layer = 0, last_layer = 0;  // 307 only, one-based copper order
    auto operator<=>(const IpcD356aPoint&) const = default;
};

struct IpcD356aNetlist {
    int copper_layers = 2;
    std::vector<IpcD356aPoint> points;
};

// Fixed 80-column subset. Throws std::invalid_argument on unsupported or lossy
// records. The board adapter rounds once to the metric (1 um) grid relative to
// the auxiliary origin. Direct integer input must already be on that grid.
std::string export_ipc_d356a(const KiCadPcb& board);
std::string export_ipc_d356a(const IpcD356aNetlist& netlist);
IpcD356aNetlist parse_ipc_d356a(std::string_view text);

struct PanelCamInstance {
    std::string id;
    IpcD356aNetlist golden;
    std::int64_t dx_nm = 0, dy_nm = 0;
    int rotation = 0;  // physical placement, counterclockwise 0, 90, 180 or 270
    bool mirror = false;  // negate X and exchange faces before rotation
};

struct PanelCamAudit {
    std::size_t matched = 0;
    std::vector<std::string> errors;
    bool equivalent() const { return errors.empty(); }
};

// Panel references/pins are local, connected nets are "instance-id/local-net".
// Each actual net must identify one electrical island. No extra sites allowed.
// This audits the given electrical test records, not Gerber or drill artwork.
PanelCamAudit verify_panel_cam_equivalence(const std::vector<PanelCamInstance>& instances,
                                           const IpcD356aNetlist& panel);

}  // namespace kr

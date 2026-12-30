// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"

#include <map>
#include <string_view>

namespace kr {

// Optional assembly data keyed by the selected variant's reference.
struct GerberX3Bom {
    std::string manufacturer, mpn, supplier, supplier_part;
    std::optional<double> height_mm;
};

struct GerberX3Options {
    AssemblyVariantOptions assembly;
    std::map<std::string, GerberX3Bom> bom;
    std::optional<Vec2> origin_um;  // Board frame. Default is the drill origin.
};

struct GerberX3Files {
    std::string top, bottom, sha256;  // sha256sum sidecar for top.gbr and bottom.gbr
};

struct GerberX3Pin {
    std::string number, name;
    Vec2 position_um;
};

// Both faces are viewed from above, X right and Y up relative to the drill origin.
// Rotation is the X3 angle. On the back it differs from the board angle by 180 degrees.
struct GerberX3Component {
    std::string reference, side, mount, value, footprint, library;
    GerberX3Bom bom;
    Vec2 centroid_um;
    double rotation_deg = 0;
    std::vector<GerberX3Pin> pins;
    std::optional<Vec2> pin1_um;  // 1 or A1
    Box outline_um;
    std::string outline_kind;
};

struct GerberX3Layer {
    std::string side, same_coordinates;
    int copper_layer = 0;
    std::vector<GerberX3Component> components;
};

struct GerberX3Exporter {
    // Pass the assembled panel board for already transformed, uniquely named instances.
    static GerberX3Files write(const KiCadPcb& pcb, const GerberX3Options& options = {});
};

struct GerberX3Parser {
    // Parse one complete component layer from bytes. Invalid or unsupported input throws.
    static GerberX3Layer parse(std::string_view bytes);
};

struct GerberX3Finding {
    std::string reference, field, expected, actual;
    std::optional<double> delta;  // actual minus expected, micrometres or degrees
};

struct GerberX3Verifier {
    // Item 488 variant CPL (board mm, Y down) or Ref,Val,Package,PosX,PosY,Rot,Side
    // (drill-relative mm, Y up). Both use native board angles and unmirrored X.
    // An omitted CPL requests a board-only comparison. Empty findings means a match.
    static std::vector<GerberX3Finding> verify(const KiCadPcb& pcb, const GerberX3Layer& top,
        const GerberX3Layer& bottom, std::optional<std::string_view> cpl = std::nullopt,
        const GerberX3Options& options = {});
};

}  // namespace kr

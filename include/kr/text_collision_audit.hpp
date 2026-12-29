// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace kr {

struct KiCadSExpr;
namespace schematic { struct Sheet; struct Stroke; }

struct DrawingBounds {
    std::string id;
    double left, top, right, bottom;
    bool text;
};

// Preserve the source and font metrics when the schematic reader resolves an instance.
struct DrawingTextStyle {
    std::string id, face;
    double width = 0, height = 0, thickness = 0;
    bool mirror = false;
};

DrawingTextStyle drawing_text_style(const KiCadSExpr& node, const std::string& owner, bool schematic);
std::string drawing_object_id(const KiCadSExpr& node, const std::string& owner = {});

struct TextCollision {
    std::string first, second, svg;
};

struct DrawingAudit {
    std::string scope;  // Full sheet instance path, F.Fab or B.Fab
    std::vector<TextCollision> collisions;
    std::vector<std::string> unavailable;
};

struct TextCollisionAudit {
    std::vector<DrawingAudit> drawings;
    std::vector<std::filesystem::path> inputs;
    bool passed() const;
    std::string json() const;
};

// Read only. An incomplete drawing cannot pass even when it has no known collisions.
TextCollisionAudit audit_text_collisions(const std::filesystem::path& input);
// An exporter can draw the same glyph strokes that the audit checked.
DrawingAudit audit_sheet(const schematic::Sheet& sheet, std::vector<DrawingBounds>& bounds,
                         std::vector<schematic::Stroke>* glyph_strokes = nullptr);

}  // namespace kr

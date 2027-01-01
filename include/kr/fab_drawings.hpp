// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct FabStroke {
    double ax, ay, bx, by, width;
    unsigned rgb;
};

struct FabDrawings {
    double width_mm = 0, height_mm = 0;
    std::map<std::string, std::vector<FabStroke>> strokes;  // Same paths as the vector files.
    std::map<std::string, std::string> svg;  // Sheet name to standalone SVG.
    std::string pdf;                        // Same sheets in template order.
    std::string record;                     // Save as drawing.json for the next comparison.
    std::vector<std::string> issues, changed;
    bool releasable() const { return issues.empty(); }
};

// Supply the saved board bytes and the version 1 kr_drawing.json template.
// A blocked drawing is for review only. Invalid inputs throw std::invalid_argument.
FabDrawings make_fab_drawings(std::string_view board, std::string_view drawing_template,
                              std::string_view approved_record = {});

}  // namespace kr

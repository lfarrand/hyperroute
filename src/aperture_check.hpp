// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gerber_reader.hpp"

namespace kr::detail {

struct ApertureReport {
    std::string json;
    bool different = false;
    bool unknown = false;
};

ApertureReport check_apertures(const std::string& board, const std::filesystem::path& folder);

// Use the viewer's command checks and the reader's planar arrangement. An opening
// is the dark image even on a negative mask file. Never build a copper layer.
void check_plot_commands(std::string_view source, InputBudget& budget);
void check_drill_commands(std::string_view source, InputBudget& budget);
std::vector<Shape> plot_image(const std::vector<GerberShapeOp>& ops, const std::vector<Shape>& erase,
                              InputBudget& budget);
std::string plot_json_string(std::string_view text);

}  // namespace kr::detail

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <functional>

#include "kr/gui_theme.hpp"
#include "kr/order_file_gate.hpp"

namespace kr {

// One instance per review. The host supplies the previous manifest, classification
// decisions and optional signing callback. Rescan deliberately starts a new review.
struct GuiOrderCheckPanel {
    explicit GuiOrderCheckPanel(const std::filesystem::path& root, OrderScanOptions options = {});

    OrderScanOptions scan;
    OrderFileGate gate;
    OrderExportOptions output;
    std::array<char, 1024> destination{};
    std::array<char, 256> note{};
    std::array<char, 128> filter{};
    std::string selected, message, exported_manifest;
    double next_check = 0;
};

void draw_order_check_panel(GuiOrderCheckPanel& panel, const GuiThemeTokens& theme,
                            const std::function<void()>& browse = {});

}  // namespace kr

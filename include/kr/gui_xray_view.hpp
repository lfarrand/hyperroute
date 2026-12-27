// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"
#include "kr/gui_quick_view.hpp"

#include <array>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

using XrayTriangle = std::array<Vec2, 3>;
std::vector<XrayTriangle> xray_triangulate(const std::vector<Vec2>& points);
std::string xray_sibling(std::string net);

enum class XrayKind { Pour, Track, Pad, Via };

struct XrayCopper {
    XrayKind kind;
    std::string net;
    Shape shape;  // KiCad world coordinates, micrometres
    std::vector<XrayTriangle> triangles;
};

struct XrayLayer {
    std::string name;
    std::vector<XrayCopper> copper;
};

struct XrayBoard {
    std::vector<XrayLayer> layers;  // front first
    struct Via { XrayCopper item; std::vector<std::string> span; };
    std::vector<Via> vias;
    std::set<std::string> nets;
    Box bounds;

    bool load_text(std::string_view text, std::string& error);
    bool load_file(const std::string& path, std::string& error);
};

struct XrayDraw {
    const XrayCopper* item;
    const std::string* layer;
    bool focused;
    float alpha;
};

struct XrayView {
    XrayBoard before, after;
    std::string net, sibling;
    std::set<std::string> hidden;
    GuiCamera2D camera;
    bool compare = false;
    bool dark = false;
    bool needs_fit = true;
    int all_opacity = 45;
    int context_opacity = 28;

    bool load_comparison(const std::string& path, std::string& error);
    std::set<std::string> nets() const;
    bool spotlight(const std::string& name, bool pair = false);
    void set_opacity(int percent);
    int opacity() const { return net.empty() ? all_opacity : context_opacity; }
    void fit(float pane_width, float pane_height);
    std::vector<XrayDraw> composite(const XrayBoard& board) const;
    std::string pick(const XrayBoard& board, Vec2 point_um, double tolerance_um) const;
};

}  // namespace kr

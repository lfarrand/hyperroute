// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/text_collision_audit.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr::schematic {

// Sheet coordinates in mm, with Y down. The camera origin is the center of the viewport.
struct Point {
    double x = 0, y = 0;
    Point operator+(Point p) const { return {x + p.x, y + p.y}; }
    Point operator-(Point p) const { return {x - p.x, y - p.y}; }
    Point operator*(double scale) const { return {x * scale, y * scale}; }
};

struct Camera {
    Point center;
    double scale = 0;
    Point project(Point p) const { return (p - center) * scale; }
    void zoom(Point cursor, double factor);
};

enum class Ink { Symbol, Wire, Bus, Label, Sheet, Note, Junction };
enum class Fill { None, Solid, Background };

struct Stroke {
    Ink ink;
    std::vector<Point> points;
    double width = 0.1524;
    Fill fill = Fill::None;
    // A positive radius denotes a circle, or a circular arc from start to end, in radians.
    double radius = 0, start = 0, end = 0;
    std::string id = {};
};

struct Text {
    Ink ink;
    Point at;
    std::string value;
    double height;
    bool vertical;
    double align_x, align_y;  // 0 at the left/top, 1 at the right/bottom
    DrawingTextStyle style = {};
};

struct Pin {
    Point contact, body;
    std::string reference, symbol_id, number, name;
    int unit;
    std::string electrical_type = {};
};

struct Sheet {
    std::string name, path;
    std::size_t parent = 0;
    std::vector<Stroke> strokes;
    std::vector<Text> texts;
    std::vector<Pin> pins;
    std::vector<std::string> issues;
    Camera camera;
    std::filesystem::path file = {};

    void fit(Point viewport);
    // Return all nearest pins so that successive clicks can select stacked pins.
    std::vector<std::size_t> hits(Point cursor, double tolerance) const;
};

// Resolve one sheet in memory. Include hidden contacts for electrical checks.
Sheet resolve_sheet(const KiCadSExpr& root, const std::string& project);

class Viewer {
public:
    void open(const std::filesystem::path& file);
    void open_memory(const std::string& root, const std::map<std::string, std::string>& files);
    const Sheet& current() const { return sheets_.at(index_); }
    const std::vector<Sheet>& sheets() const { return sheets_; }
    Sheet& current() { return sheets_.at(index_); }
    void visit(std::size_t index);
    void back() { visit(current().parent); }
    void pick(Point cursor, double tolerance);
    const Pin* selected() const;

private:
    void replace(const std::filesystem::path& file, std::vector<Sheet> sheets);
    std::filesystem::path file_;
    std::vector<Sheet> sheets_;
    std::size_t index_ = 0;
    std::optional<std::size_t> selected_;
};

}  // namespace kr::schematic

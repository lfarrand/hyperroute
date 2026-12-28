// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Export the viewer strokes and check points without a window.
#include "kr/gui_schematic.hpp"

#include <cmath>
#include <exception>
#include <iomanip>
#include <iostream>
#include <stdexcept>

using namespace kr::schematic;

namespace {
void region(const char* kind, Point p) {
    std::cout << "<region kind=\"" << kind << "\" x=\"" << p.x << "\" y=\"" << p.y << "\"/>\n";
}

void stroke(const Stroke& s) {
    const auto p = s.points.at(0);
    if (s.ink == Ink::Junction) region("junction", p);
    const bool solid = s.fill == Fill::Solid;
    const char* fill = solid ? "black" : s.fill == Fill::Background ? "white" : "none";
    std::cout << "<g fill=\"" << fill << "\" stroke=\""
              << (solid && s.radius > 0 ? "none" : "black") << "\" stroke-width=\"" << s.width << "\">";
    if (s.radius > 0 && s.start == s.end) {
        std::cout << "<circle cx=\"" << p.x << "\" cy=\"" << p.y << "\" r=\"" << s.radius << "\"/>";
    } else {
        std::cout << "<polyline points=\"";
        if (s.radius > 0) {
            const auto steps = std::ceil(std::abs(s.end - s.start) * std::sqrt(s.radius / 0.01));
            for (double i = 0; i <= steps; ++i) {
                const auto a = s.start + (s.end - s.start) * i / steps;
                std::cout << p.x + s.radius * std::cos(a) << ',' << p.y + s.radius * std::sin(a) << ' ';
            }
        } else {
            for (auto q : s.points) std::cout << q.x << ',' << q.y << ' ';
        }
        std::cout << "\"/>";
    }
    std::cout << "</g>\n";
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc != 2) throw std::invalid_argument("Supply one root schematic.");
    Viewer viewer;
    viewer.open(argv[1]);
    std::cout << std::setprecision(15) << "<scene>\n";
    for (const auto& sheet : viewer.sheets()) {
        if (sheet.path.find_first_not_of("/0123456789abcdef-") != std::string::npos)
            throw std::invalid_argument("Invalid sheet UUID path.");
        std::cout << "<sheet path=\"" << sheet.path << "\" texts=\"" << sheet.texts.size()
                  << "\" issues=\"" << sheet.issues.size() << "\">\n";
        for (const auto& pin : sheet.pins) region("pin", pin.contact);
        for (const auto& s : sheet.strokes) stroke(s);
        std::cout << "</sheet>\n";
    }
    std::cout << "</scene>\n";
    return std::cout ? 0 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

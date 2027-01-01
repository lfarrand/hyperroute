// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "assisted_fixture.hpp"
#include "kr/gui_document.hpp"

namespace kr::detour_fixture {

struct Sample {
    std::ostringstream out;
    int count = 0;

    Sample() {
        out << R"((kicad_pcb (version 20260206)(generator "pcbnew")
(general(thickness 1.6))
(layers (0 "F.Cu" signal)(2 "B.Cu" signal)(25 "Edge.Cuts" user))
(setup(stackup(layer "F.Cu"(type "copper")(thickness 0.035))
(layer "dielectric 1"(type "core")(thickness 1.53)(epsilon_r 4.2))
(layer "B.Cu"(type "copper")(thickness 0.035))))
(gr_rect(start 0 0)(end 30 20)(stroke(width 0.05)(type default))(fill no)(layer "Edge.Cuts"))
)";
    }

    void pad(const std::string& net, double x, double y, const char* layer = "F.Cu") {
        out << "(footprint \"Test\"(layer \"F.Cu\")(at " << x << " " << y
            << ")(property \"Reference\" \"U" << ++count << "\")"
            << "(pad \"1\" smd rect(at 0 0)(size 0.5 0.5)(layers \"" << layer << "\")(net \"" << net << "\")))\n";
    }

    void line(const std::string& net, double x, double y, double u, double v, bool lock = false,
              const char* layer = "F.Cu") {
        out << "(segment(start " << x << " " << y << ")(end " << u << " " << v
            << ")(width 0.2)(layer \"" << layer << "\")(net \"" << net << "\")"
            << (lock ? "(locked yes)" : "") << ")\n";
    }

    void hole(const std::string& net, double x, bool lock = false) {
        out << "(via(at " << x << " 10)(size 0.6)(drill 0.3)(layers \"F.Cu\" \"B.Cu\")(net \""
            << net << "\")" << (lock ? "(locked yes)" : "") << ")\n";
    }

    void detour(double y = 15) {
        pad("A", 5, 10);
        pad("A", 25, 10);
        line("A", 5, 10, 5, y);
        line("A", 5, y, 25, y);
        line("A", 25, y, 25, 10);
    }

    void jump(bool forced = false) {
        pad("A", 5, 10);
        pad("A", 25, 10, forced ? "B.Cu" : "F.Cu");
        line("A", 5, 10, 5.7, 10);
        hole("A", 5.7);
        line("A", 5.7, 10, forced ? 25 : 24, 10, false, "B.Cu");
        if (!forced) {
            hole("A", 24);
            line("A", 24, 10, 25, 10);
        }
    }

    void cross(const std::string& net = "B", double x = 7, bool lock = false) {
        pad(net, x, 8);
        pad(net, x, 12);
        line(net, x, 8, x, 12, lock);
    }

    void loop(const std::string& net, int x) {
        pad(net, x, 8);
        pad(net, x + 2, 8);
        line(net, x, 8, x, 12);
        line(net, x, 12, x + 2, 12);
        line(net, x + 2, 12, x + 2, 8);
    }

    GuiDesign get() const { return {out.str() + ")\n", assisted_fixture::project().project_json, {}, {}}; }
};

}  // namespace kr::detour_fixture

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_ghost_diff_preview.hpp"
#include "kr/input_sha256.hpp"
#include "kr/schematic_writer.hpp"

#include <sstream>

namespace kr::assisted_fixture {
inline std::string replace(std::string input, const std::string& from, const std::string& to) {
    return input.replace(input.find(from), from.size(), to);
}

// Generated native board. The dense case routes 28 additional banks of
// 40 test points each. The pair has a real filled reference and package skew.
inline std::string routed(bool dense) {
    std::ostringstream s;
    s << R"((kicad_pcb (version 20260206)(general (thickness 1.55))
(layers (0 "F.Cu" signal))";
    for (int i = 1; i <= 8; ++i) s << "(" << 2*i+2 << " \"In" << i << ".Cu\" power)";
    s << R"((2 "B.Cu" signal)(25 "Edge.Cuts" user))
(setup (stackup (layer "F.Cu" (type "copper")(thickness 0.035)))";
    for (int i = 1; i <= 9; ++i) {
        s << "(layer \"dielectric " << i << "\" (type \"core\")(thickness 0.12)(epsilon_r 4.2))";
        if (i < 9) s << "(layer \"In" << i << ".Cu\" (type \"copper\")(thickness 0.035))";
    }
    s << R"((layer "B.Cu"(type "copper")(thickness 0.035))))
(gr_rect (start 0 0)(end 50 65)(stroke(width 0.05)(type default))(fill no)(layer "Edge.Cuts"))
(zone (net "GND")(layer "In1.Cu")
(polygon (pts (xy 1 1)(xy 49 1)(xy 49 64)(xy 1 64)))
(filled_polygon (layer "In1.Cu")(pts (xy 1 1)(xy 49 1)(xy 49 64)(xy 1 64))))
(footprint "IC"(layer "F.Cu")(at 5 5)(property "Reference" "U1")
(pad "3" smd rect(at 1 1.5)(size 0.4 0.4)(layers "F.Cu")(net "CLK"))
(pad "1" smd rect(at 0 0)(size 0.3 0.2)(layers "F.Cu")(net "TX_P")(die_delay 2))
(pad "2" smd rect(at 0 0.4)(size 0.3 0.2)(layers "F.Cu")(net "TX_N")(die_delay 1)))
(footprint "IC"(layer "F.Cu")(at 35 5)(property "Reference" "U2")
(pad "3" smd rect(at -1 1.5)(size 0.4 0.4)(layers "F.Cu")(net "CLK"))
(pad "1" smd rect(at 0 0)(size 0.3 0.2)(layers "F.Cu")(net "TX_P"))
(pad "2" smd rect(at 0 0.4)(size 0.3 0.2)(layers "F.Cu")(net "TX_N")))
(segment (start 5 5)(end 35 5)(width 0.2)(layer "F.Cu")(net "TX_P"))
(segment (start 5 5.4)(end 35 5.4)(width 0.2)(layer "F.Cu")(net "TX_N"))
(segment (start 6 6.5)(end 34 6.5)(width 0.21)(layer "F.Cu")(net "CLK"))
(via (at 41 7)(size 0.6)(drill 0.3)(layers "F.Cu" "B.Cu")(net "GND"))
(footprint "Cap"(layer "F.Cu")(at 38 9)(property "Reference" "C1")
(fp_rect (start -0.5 -0.5)(end 0.5 0.5)(layer "F.CrtYd")(width 0.05))
(pad "1" smd rect(at 0 0)(size 0.4 0.4)(layers "F.Cu")(net "VDD")))
(footprint "Cap"(layer "F.Cu")(at 42 9)(property "Reference" "C2")
(pad "3" smd rect(at -1 -2)(size 0.4 0.4)(layers "F.Cu")(net "GND"))
(pad "1" smd rect(at 0 0)(size 0.4 0.4)(layers "F.Cu")(net "VDD")))
(footprint "Load"(layer "F.Cu")(at 18 10)(property "Reference" "U3")
(pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "LOAD")))
)";
    if (dense) s << R"((segment(start 38 9)(end 42 9)(width 0.2)(layer "F.Cu")(net "VDD")))";
    for (int row = 0; dense && row < 28; ++row) {
        const double y = 13 + 1.8 * row;
        for (int pin = 0; pin < 40; ++pin) {
            s << "(footprint \"TP\"(layer \"F.Cu\")(at " << 4+pin << ' ' << y
              << ")(property \"Reference\" \"TP" << row*40+pin << "\")"
              << "(pad \"1\" smd circle(at 0 0)(size 0.35 0.35)(layers \"F.Cu\")(net \"D" << row << "\")))\n";
        }
        s << "(segment(start 4 " << y << ")(end 43 " << y
          << ")(width 0.2)(layer \"F.Cu\")(net \"D" << row << "\"))\n";
    }
    return s.str() + ")";
}

inline std::string sheet(bool pullup) {
    SchematicProjectSpec spec;
    auto& root = spec.root_sheet;
    if (pullup) {
        auto& resistor = root.symbols.emplace_back();
        resistor.lib_id = "Device:R";
        resistor.reference = "R1";
        resistor.value = "10k";
        resistor.x_mm = resistor.y_mm = 50.8;
        for (double y : {46.99, 54.61}) {
            auto& wire = root.wires.emplace_back();
            wire.x1_mm = 50.8;
            wire.x2_mm = 63.5;
            wire.y1_mm = wire.y2_mm = y;
            auto& label = root.labels.emplace_back();
            label.text = y < 50 ? "VCC" : "RESET";
            label.x_mm = 63.5;
            label.y_mm = y;
        }
    }
    auto bytes = generate_schematic_project(spec).front().content;
    // Leave room between the value text and resistor body.
    return pullup ? replace(bytes, "(at 53.34 52.07", "(at 57.15 52.07") : bytes;
}

inline GhostProject project() {
    return {R"({"board":{"design_settings":{"rules":{"min_clearance":0.1}}},)"
            R"("net_settings":{"classes":[{"name":"Default","clearance":0.1}]}})", {},
            {{"TX_P", "TX_N", 200, 200, 25, 100, 25, 1.1, .16}}, 2, .45, .12, "out", 0, 4, 2000,
            [](const GhostDesign& d) {
                const bool pullup = d.schematic.find("RESET") != std::string::npos;
                std::string deck = "V1 vdd 0 3\nR1 vdd out 10k\nR2 out 0 10k\n";
                if (pullup) deck += "R3 vdd out 10k\n";
                return GhostModels{d.sha256(), deck + ".op\n.probe out\n", {{"U3", pullup ? .2 : .1}}};
            }};
}

inline ai_provenance::ReviewTurn turn(const GhostDesign& live) {
    ai_provenance::ReviewTurn t;
    t.runtime.model_pack_id = "offline";
    t.runtime.model_pack_sha256 = input_sha256("model");
    t.runtime.board_sha256 = input_sha256(live.pcb);
    t.prompt_sha256 = input_sha256("apply a scoped edit");
    return t;
}

inline GhostDesign design(bool dense = false) { return {routed(dense), sheet(false), {}}; }

// Move only the middle span. Keep both clock pads connected.
inline std::string move_clock(const std::string& pcb) {
    return replace(pcb, "(start 6 6.5)(end 34 6.5)",
        R"((start 6 6.5)(end 7 5.8)(width 0.21)(layer "F.Cu")(net "CLK"))
(segment(start 7 5.8)(end 33 5.8)(width 0.21)(layer "F.Cu")(net "CLK"))
(segment(start 33 5.8)(end 34 6.5))");
}

inline GhostEdit widen(const GhostDesign& live) {
    return {GhostDomain::Copper, live.sha256(), replace(live.pcb, "(width 0.21)", "(width 0.24)")};
}

} // namespace kr::assisted_fixture

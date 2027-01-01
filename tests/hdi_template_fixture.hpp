// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once
#include "kr/hdi_via_templates.hpp"

#include <sstream>

namespace krtest {
using HdiKind = kr::ViaStructureKind;

inline kr::HdiViaTemplates hdi_library() {
    kr::HdiViaTemplates lib;
    lib.build = kr::HdiBuild::TwoPlusN;
    lib.presses = lib.max_stack = 2;
    lib.width_nm = 200000;
    lib.min_stagger_nm = 500000;
    lib.ipc4761_vii = true;
    lib.reference = "GND";
    lib.templates = {
        {"A", {HdiKind::StackedMicrovia, 400000, 150000, 300000}},
        {"B", {HdiKind::StaggeredMicrovia, 400000, 150000, 300000, {600000, 0}}},
        {"C", {HdiKind::VIPPO, 400000, 150000, 300000}},
        {"D", {HdiKind::DifferentialWithReturnVias, 400000, 150000, 300000, {}, {0, 2000000}, {0, -2000000}}}};
    return lib;
}

inline std::string hdi_fixture(int layers, HdiKind kind, const kr::HdiViaTemplates& lib = hdi_library()) {
    std::ostringstream file;
    file << R"((kicad_pcb (version 20260206) (generator "pcbnew")
        (layers (0 "F.Cu" signal))";
    for (int i = 1; i < layers - 1; ++i)
        file << "(" << 2 * i + 2 << " \"In" << i << ".Cu\" signal)";
    file << R"((2 "B.Cu" signal) (25 "Edge.Cuts" user)) (setup (stackup )";
    for (int i = 0; i < layers; ++i) {
        const auto name = i == 0 ? "F.Cu" : i == layers - 1 ? "B.Cu" : "In" + std::to_string(i) + ".Cu";
        file << "(layer \"" << name << R"(" (type "copper") (thickness 0.035)))";
        if (i + 1 < layers)
            file << "(layer \"dielectric " << i + 1 << "\" (type \""
                 << (i < 2 || i >= layers - 3 ? "prepreg" : "core")
                 << R"(") (thickness 0.075) (material "FR4")))";
    }
    file << R"())
        (gr_rect (start 0 0) (end 22 15) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
        (property "HdiVIPPO" "allow") (property "HdiTemplates" )" << kr::quote_kicad_string(lib.to_json()) << ")\n";
    const bool pair = kind == HdiKind::DifferentialWithReturnVias;
    file << R"((net 1 "DATA_P"))";
    if (pair) file << R"((net 2 "DATA_N") (net 3 "GND"))";
    const auto path = [&](int y, int net, const char* name) {
        const int x = kind == HdiKind::VIPPO ? 8 : net == 3 ? 1 : 3;
        const auto exit = kind == HdiKind::StaggeredMicrovia ? "8.6" : "8";
        for (int at : {x, 18}) {
            file << "(footprint \"Pin\" (layer \"F.Cu\") (at " << at << " " << y << ")"
                 << "(property \"Reference\" \"J" << y << "-" << at << "\" (at 0 0) (layer \"F.SilkS\") (hide yes))"
                 << "(pad \"1\" ";
            if (at == x) file << R"(smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu"))";
            else file << R"(thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers "*.Cu" "*.Mask"))";
            file << " (net " << net << " \"" << name << "\")))\n";
        }
        if (x != 8) file << "(segment (start " << x << " " << y << ") (end 8 " << y
                         << ") (width 0.2) (layer \"F.Cu\") (net " << net << "))\n";
        file << "(segment (start " << exit << " " << y << ") (end 18 " << y
             << ") (width 0.2) (layer \"In2.Cu\") (net " << net << "))\n";
    };
    path(5, 1, "DATA_P");
    if (pair) {
        path(7, 2, "DATA_N");
        path(3, 3, "GND");
        path(9, 3, "GND");
        file << R"((segment (start 1 3) (end 1 9) (width 0.2) (layer "F.Cu") (net 3)))";
    }
    return file.str() + ")\n";
}
}  // namespace krtest

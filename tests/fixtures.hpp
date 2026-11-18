// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Synthetic Specctra boards for tests. Units: um, resolution um 10.
#include <sstream>
#include <string>
#include <vector>

namespace krtest {

struct Comp {
    std::string image, ref;
    double x, y;
    std::string side = "front";
    double rot = 0;
};

struct NetDef {
    std::string name;
    std::vector<std::string> pins;
};

struct BoardSpec {
    double w = 20000, h = 10000;   // outline size
    int layers = 2;
    double width = 250, clearance = 200;
    std::vector<Comp> comps;
    std::vector<NetDef> nets;
    std::string extra_structure;   // e.g. keepouts
    std::string extra_library;     // extra images/padstacks
    std::string classes;           // extra (class ...) entries
    std::string wiring;
    bool with_via = true;
};

inline std::string layer_name(int i, int n) {
    if (i == 0) return "F.Cu";
    if (i == n - 1) return "B.Cu";
    return "In" + std::to_string(i) + ".Cu";
}

inline std::string make_dsn(const BoardSpec& s) {
    std::ostringstream o;
    o << "(pcb test.dsn\n  (parser (string_quote \")\n (space_in_quoted_tokens on) (host_cad \"test\"))\n";
    o << "  (resolution um 10)\n  (unit um)\n  (structure\n";
    for (int i = 0; i < s.layers; ++i) o << "    (layer " << layer_name(i, s.layers) << " (type signal) (property (index " << i << ")))\n";
    o << "    (boundary (path pcb 0  0 0  " << s.w << " 0  " << s.w << " " << s.h << "  0 " << s.h << "  0 0))\n";
    std::string via = "Via[0-" + std::to_string(s.layers - 1) + "]_600:300_um";
    if (s.with_via) o << "    (via \"" << via << "\")\n";
    o << "    (rule (width " << s.width << ") (clearance " << s.clearance << ") (clearance 50 (type smd_smd)))\n";
    o << s.extra_structure << "  )\n";
    o << "  (placement\n";
    for (const auto& c : s.comps)
        o << "    (component " << c.image << " (place " << c.ref << " " << c.x << " " << c.y << " " << c.side << " " << c.rot << "))\n";
    o << "  )\n  (library\n";
    o << "    (image THT2 (pin Round[A]Pad_1600_um 1 -2540 0) (pin Round[A]Pad_1600_um 2 2540 0))\n";
    o << "    (image SMD2 (pin Rect[T]Pad_800x1000_um 1 -1000 0) (pin Rect[T]Pad_800x1000_um 2 1000 0))\n";
    o << "    (image TP1 (pin Round[A]Pad_1600_um 1 0 0))\n";
    o << "    (image SMD1 (pin Rect[T]Pad_800x1000_um 1 0 0))\n";
    o << s.extra_library;
    o << "    (padstack Round[A]Pad_1600_um";
    for (int i = 0; i < s.layers; ++i) o << " (shape (circle " << layer_name(i, s.layers) << " 1600))";
    o << " (attach off))\n";
    o << "    (padstack Rect[T]Pad_800x1000_um (shape (rect F.Cu -400 -500 400 500)) (attach off))\n";
    o << "    (padstack \"" << via << "\"";
    for (int i = 0; i < s.layers; ++i) o << " (shape (circle " << layer_name(i, s.layers) << " 600))";
    o << " (attach off))\n  )\n  (network\n";
    for (const auto& n : s.nets) {
        o << "    (net \"" << n.name << "\" (pins";
        for (const auto& p : n.pins) o << " " << p;
        o << "))\n";
    }
    o << s.classes;
    o << "  )\n  (wiring\n" << s.wiring << "  )\n)\n";
    return o.str();
}


// A thin net T whose two pads sit either side of a wall, and a wide-clearance net W pinned
// beside the wall's far end. T's only way round passes W; the short way through the gap
// between the wall and W crosses W. Beside W, one column (21 cells of 50 um from W's
// centre-line) is clean both ways; one cell nearer, T's own vertices are still clean but
// W's wider padded disk reaches T's copper: a reverse-only conflict.
inline BoardSpec reverse_conflict_board(double w_len) {
    const double wx = 36000, wy = 7000, wc = 720;
    BoardSpec s;
    s.w = 40000;
    s.h = 14000;
    s.layers = 1;
    s.with_via = false;
    s.extra_library =
        "    (image TPs (pin Small 1 0 0))\n    (padstack Small (shape (circle F.Cu 250)) (attach off))\n"
        "    (image TPw (pin Tiny 1 0 0))\n    (padstack Tiny (shape (circle F.Cu 60)) (attach off))\n";
    // W's tiny pads give it one terminal each, so it stays on x = 36 mm; three pads (two
    // connections) make T the endgame's choice when both are in conflict.
    s.comps = {{"TPw", "W1", wx, wy - w_len / 2}, {"TPw", "W2", wx, wy + w_len / 2}, {"TPw", "W3", wx, wy},
               {"TPs", "T1", 5000, 5000}, {"TPs", "T2", 5000, 9000}};
    s.nets = {{"T", {"T1-1", "T2-1"}}, {"W", {"W1-1", "W3-1", "W2-1"}}};
    s.classes = "    (class hv W (rule (width 250) (clearance 720)))\n";
    const double tip = wx - (125 + wc + 60);  // the wall stops one clearance short of W
    const double outer = wx + 1050 + 350;     // a wall right of the clean column
    std::ostringstream ko;
    ko << "    (keepout \"\" (polygon F.Cu 0  -10 " << wy - 500 << " " << tip << " " << wy - 500 << " " << tip << " " << wy + 500
       << " -10 " << wy + 500 << "))\n";
    ko << "    (keepout \"\" (polygon F.Cu 0  " << outer << " -10 40010 -10 40010 14010 " << outer << " 14010))\n";
    s.extra_structure = ko.str();
    return s;
}

}  // namespace krtest

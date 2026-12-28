// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/gui_schematic_view.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <fstream>

namespace probe_test {
namespace fs = std::filesystem;
struct Files {
    fs::path dir = fs::temp_directory_path() /
        ("kr-probe-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path root = dir / "radio.kicad_sch", channel = dir / "channel.kicad_sch";
    fs::path board = dir / "radio.kicad_pcb", netlist = dir / "radio.net";
    kr::GuiCrossProbe probe;

    static void write(const fs::path& path, const std::string& data) {
        std::ofstream out(path, std::ios::binary);
        out << data;
        out.close();
        REQUIRE(out.good());
    }

    static std::string bytes(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        REQUIRE(in.good());
        return {std::istreambuf_iterator<char>(in), {}};
    }

    Files() {
        REQUIRE(fs::create_directory(dir));
        write(root, R"((kicad_sch (uuid root)
          (sheet (uuid a) (at 0 0) (size 10 5)
            (property "Sheetname" "Left" (at 0 0)) (property "Sheetfile" "channel.kicad_sch" (at 0 5)))
          (sheet (uuid b) (at 20 0) (size 10 5)
            (property "Sheetname" "Right" (at 20 0)) (property "Sheetfile" "channel.kicad_sch" (at 20 5)))))");
        write(channel, R"((kicad_sch (uuid channel)
          (lib_symbols (symbol "IC"
            (symbol "IC_1_1" (pin input line (at -5 0 0) (length 2) (name "IN") (number "1"))
                             (pin input line (at -5 5 0) (length 2) (name "EN") (number "2")))
            (symbol "IC_2_1" (pin input line (at 5 0 180) (length 2) (name "B") (number "3")))))
          (symbol (lib_id "IC") (uuid chip) (at 10 10 0) (unit 1)
            (property "Reference" "U?" (at 10 10))
            (instances (project "radio" (path "/root/a" (reference "U1") (unit 1))
                                        (path "/root/b" (reference "U1") (unit 1)))))
          (label "SIG" (at 5 10 0))))");
        write(board, R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
          (net "/Left/SIG") (net "/Right/SIG")
          (footprint "IC" (layer "F.Cu") (at 10 10) (path "/A/chip") (property "Reference" "U1")
            (pad "1" smd rect (at -2 0) (size 1 1) (layers "F.Cu") (net "/Left/SIG"))
            (pad "1" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net "/Left/SIG"))
            (pad "2" smd circle (at 0 3) (size 1 1) (layers "F.Cu") (net "/Left/SIG")))
          (footprint "IC" (layer "B.Cu") (at 30 10) (path "/b/chip") (property "Reference" "U1")
            (pad "1" smd circle (at 2 0) (size 1 1) (layers "B.Cu") (net "/Right/SIG")))
          (segment (start 8 10) (end 12 10) (width 0.3) (layer "F.Cu") (net "/Left/SIG"))
          (via (at 12 10) (size 1) (drill 0.4) (layers "F.Cu" "B.Cu") (net "/Left/SIG"))
          (arc (start 14 7) (mid 17 4) (end 20 7) (width 0.4) (layer "F.Cu") (net "/Left/SIG"))
          (zone (net "/Right/SIG") (layer "B.Cu")
            (polygon (pts (xy 25 12) (xy 29 12) (xy 29 15) (xy 25 15))))))");
        probe.open(root);
        probe.resize({800, 400});
        REQUIRE(probe.viewer().sheets().size() == 3);
        REQUIRE(probe.viewer().sheets()[1].pins.size() == 2);
    }
    ~Files() {
        std::error_code ec;
        fs::remove_all(dir, ec);
        CHECK_FALSE(ec);
    }

    const kr::GuiPcbObject& object(kr::GuiPcbKind kind, std::size_t index = 0, std::size_t pad = 0) {
        for (auto id : probe.pcb().draw_order()) {
            const auto& obj = probe.pcb().object(id);
            if (obj.kind == kind && obj.index == index && obj.pad == pad) return obj;
        }
        throw std::runtime_error("No such PCB object.");
    }
};
}  // namespace probe_test

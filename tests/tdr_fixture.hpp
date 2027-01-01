// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace krtest {
struct TdrFiles {
    std::filesystem::path dir = std::filesystem::temp_directory_path() /
        ("kr-tdr-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::path board = dir / "board.kicad_pcb", request = dir / "tdr.json", paths = dir / "paths.json";

    TdrFiles() {
        if (!std::filesystem::create_directory(dir)) throw std::runtime_error("Cannot create TDR fixture");
        std::ofstream(board) << R"((kicad_pcb (version 20241229) (generator "test")
          (general (thickness 0.27))
          (layers (0 "F.Cu" signal) (31 "B.Cu" power) (44 "Edge.Cuts" user))
          (setup (stackup
            (layer "F.Cu" (type "copper") (thickness 0.035))
            (layer "dielectric 1" (type "core") (thickness 0.2) (material "FR4") (epsilon_r 4.2))
            (layer "B.Cu" (type "copper") (thickness 0.035))))
          (net 0 "") (net 1 "CLK")
          (gr_rect (start 0 0) (end 30 10) (stroke (width 0.1)) (layer "Edge.Cuts"))
          (footprint "Test:IC" (layer "F.Cu") (at 5 5)
            (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))
            (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "CLK") (uuid "launch")))
          (footprint "Test:IC" (layer "F.Cu") (at 25 5)
            (property "Reference" "U2" (at 0 0 0) (layer "F.SilkS"))
            (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "CLK") (uuid "load")))
          (segment (start 25 5) (end 5 5) (width 0.36) (layer "F.Cu") (net 1) (uuid "track"))
        ))";
        std::ofstream(paths) << R"({"schema_version":1,"xsignals":[{"name":"CLK","start_pin":"U1-1","end_pin":"U2-1"}]})";
        std::ofstream(dir / "capture.csv") << "time_ps,z_ohm\n5,50\n125,67\n245,50\n";
        std::ofstream(request) << R"({"schema_version":1,"name":"CLK","planes":["B.Cu"],"material_reference_hz":1e9,"rise_ps":15,
          "shape":"gaussian","levels":"10-90","reference_ohm":50,"load_ohm":50,
          "velocity_uncertainty_fraction":0.05,"capture":"capture.csv","plane_offset_ps":5,
          "blocks":[{"uuid":"track","offset_mm":9.75,"slot_mm":0.5,"series_nh":0.8},{"uuid":"load","shunt_pf":0.35}]})";
    }

    ~TdrFiles() { std::filesystem::remove_all(dir); }
};
} // namespace krtest

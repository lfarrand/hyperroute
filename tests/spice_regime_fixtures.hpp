// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/input_sha256.hpp"
#include "kr/pex_extract.hpp"
#include "kr/schematic_writer.hpp"

#include <locale>
#include <sstream>
#include <stdexcept>

namespace kr::regime {

struct Fixture {
    std::string name, mode, deck;
    ExtractedSchematicNetlist schematic{};
    std::string pex{};
    PexReductionSummary reduction{};
};

inline constexpr auto transient = ".tran 0.5e-9 1.6e-8\n";

inline Fixture tiny() {
    Fixture f{"tiny", "tran", std::string(".probe in out\n") + transient};
    auto part = [&](std::string ref, std::string value, std::string a, std::string b) {
        SchematicComponent c;
        c.reference = ref;
        c.value = value;
        c.pins = {{"1", "", "", a}, {"2", "", "", b}};
        f.schematic.components.push_back(c);
    };
    part("V1", "pulse(0 .02 2n 4n 4n 4n 20n)", "in", "0");
    part("R1", "1k", "in", "out");
    part("C1", "2p", "out", "0");
    f.schematic.root_sha256 = input_sha256("item640-tiny-rc-v1");
    return f;
}

// Extract a physical two-section feed. TICER must preserve its response
// while driving the entire coupled lattice, including the far-end probe.
inline KiCadPcb feed() {
    return read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "regime")
      (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
      (net 0 "") (net 1 "SIG")
      (gr_rect (start -1 -1) (end 3 1) (stroke (width 0.1)) (layer "Edge.Cuts"))
      (footprint "Test:Pad" (layer "F.Cu") (at 0 0) (property "Reference" "J1")
        (pad "1" smd rect (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net 1 "SIG")))
      (footprint "Test:Pad" (layer "F.Cu") (at 2 0) (property "Reference" "J2")
        (pad "1" smd rect (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net 1 "SIG")))
      (segment (start 0 0) (end 1 0) (width 0.2) (layer "F.Cu") (net 1))
      (segment (start 1 0) (end 2 0) (width 0.2) (layer "F.Cu") (net 1))))");
}

inline Fixture mesh(bool full, bool ticer) {
    const int side = full ? 10 : 7, plane = side*side, nodes = plane*(full ? 20 : 21);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "V1 in 0 ac 1 pulse(0 .02 2n 4n 4n 4n 20n)\nRdrive in J1.1 10\nRport J2.1 n0 1\n";
    for (int i = 0; i < nodes; ++i) {
        out << "C" << i << " n" << i << " 0 20f\n";
        auto edge = [&](int offset) {
            out << "R" << offset << '_' << i << " n" << i << " n" << i-offset << " 10\n"
                << "Cc" << offset << '_' << i << " n" << i << " n" << i-offset << " 5f\n";
        };
        if (i%side) edge(1);
        if (i%plane >= side) edge(side);
        if (i >= plane) edge(plane);
    }
    out << "Rend n" << nodes-1 << " 0 50\n.probe n0 n" << nodes-1 << '\n';
    Fixture f{"pex", "tran", out.str() + transient};
    PexOptions options;
    options.skin_effect = options.extract_inductance = options.extract_coupling = false;
    const auto board = feed();
    const auto exact = extract_pex(board, options);
    if (!exact.ok) throw std::runtime_error(exact.error);
    f.pex = format_pex_spice_subckt(exact);
    if (ticer) {
        options.reduce_tau_ps = 1;
        options.reduce_transient_deck = f.deck;
        options.reduce_full_scale_v = .02;
        const auto reduced = extract_pex(board, options);
        if (!reduced.ok) throw std::runtime_error(reduced.error);
        f.reduction = reduced.reduction;
        if (!f.reduction.nodes_eliminated || !f.reduction.transient_checked ||
            !(f.reduction.transient_peak_v <= f.reduction.transient_limit_v))
            throw std::runtime_error("Missing TICER parity");
    }
    return f;
}

// Five rails, staggered straps and distributed Norton supplies. Bounded
// width keeps the 250k-row job within the portable LU fill budget.
inline Fixture pdn(std::size_t rows) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "Rload n0 0 5\nIstep n1 0 pulse(0 .1 2n 4n 4n 4n 20n)\n";
    for (std::size_t i = 0; i < rows-1; ++i) {
        if (i >= 5) out << "Rv" << i << " n" << i << " n" << i-5 << ' ' << 8+i%7 << "m\n";
        if (i%5 && i%7 != 3) out << "Rh" << i << " n" << i << " n" << i-1 << " 20m\n";
        if (i%31 == 0) out << "Rs" << i << " n" << i << " 0 .05\nIs" << i << " 0 n" << i << " 20\n";
        if (i%13 == 0) out << "C" << i << " n" << i << " 0 1n\n";
        if (i%11 == 0) out << "I" << i << " n" << i << " 0 .01\n";
    }
    out << ".probe n0 n1 n" << rows-2 << "\n.op\n";
    return {"pdn", "op", out.str()};
}

// Each neighboring pair has a bidirectional resistor. A controlled
// current adds 10 uS to just one direction, too small to cancel 10 mS.
// Thus all non-ground unknowns belong to one irreducible block.
inline Fixture active(bool full) {
    const int count = full ? 10000 : 1025;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "Iin 0 n0 pulse(0 .0002 2n 4n 4n 4n 20n)\n";
    for (int i = 0; i < count; ++i) {
        out << "R" << i << " n" << i << " 0 1k\nC" << i << " n" << i << " 0 1p\n";
        if (i) out << "Ra" << i << " n" << i << " n" << i-1 << " 100\n"
                   << "G" << i << " n" << i << " 0 n" << i-1 << " 0 10u\n";
    }
    out << ".probe n0 n3\n.tran 0.125e-9 1.6e-8\n";
    return {"active", "tran", out.str()};
}

}  // namespace kr::regime

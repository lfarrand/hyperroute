// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Item 370. The route command has no DSN argument.
#include "kr/bus_router.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/native_board_model.hpp"
#include "kr/ses_writer.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace kr;

void route(const NativeBoardModel& m, const char* output, const char* session) {
    auto opt = m.options();
    opt.threads = 12;
    const auto result = route_board(m.board, opt);
    const auto issues = verify_routes(m.board, result, opt);
    std::ofstream pcb(output, std::ios::binary), ses(session, std::ios::binary);
    pcb << write_routed_kicad_pcb(m.board, result, m.pcb, true);
    write_ses(ses, m.board, result, "native", "native.kicad_pcb");
    pcb.close();
    ses.close();
    if (!pcb || !ses) throw std::runtime_error("Cannot write the routed board or session");
    std::cout << result.connections_routed << ',' << result.connections << ',' << issues.size() << '\n';
}

void compare(const NativeBoardModel& m, const Board& d) {
    const auto& b = m.board;
    int rules = 0, pins = 0, order = 0, offset = 0, rounded = 0;
    int roundrect = 0, custom = 0, npth = 0, masks = 0, outlines = 0;
    for (const auto& f : m.pcb.footprints) {
        for (const auto& p : f.pads) {
            roundrect += p.pad_shape == "roundrect";
            custom += p.pad_shape == "custom";
            npth += p.pad_type == "np_thru_hole";
        }
    }
    for (const auto& k : d.keepouts) masks += k.kind == Keepout::Kind::Mask;
    const auto native_masks = std::count_if(b.keepouts.begin(), b.keepouts.end(),
                                            [](const auto& k) { return k.kind == Keepout::Kind::Mask; });
    for (const auto& pc : d.pad_clearances) outlines += pc.uuid.starts_with("HR_OUTLINE_V1_");
    for (std::size_t i = 0; i < d.nets.size(); ++i) {
        const auto& n = d.nets[i];
        const int j = b.net_index(n.name);
        if (j < 0) throw std::runtime_error("Missing native net " + n.name);
        const auto& t = b.nets.at(j);
        const auto& dv = d.vias.at(n.via);
        const auto& bv = b.vias.at(t.via);
        order += static_cast<int>(i) != j;
        pins += n.pads.size() != t.pads.size();
        rules += n.width != t.width || n.clearance != t.clearance || dv.diameter != bv.diameter ||
                 dv.drill != bv.drill;
        for (int id : n.pads) {
            auto point = d.pads.at(id).pos;
            double distance = 1e10;
            for (int q : t.pads) distance = std::min(distance, norm(point - b.pads.at(q).pos));
            if (distance <= 1e-5) continue;
            if (distance < 1) {
                ++rounded;
                continue;
            }
            bool drill = false;
            for (const auto& f : m.pcb.footprints) {
                for (const auto& p : f.pads) {
                    if (p.net_name == n.name && norm(p.drill_offset_um) > 0 &&
                        norm(point - Vec2{p.position_um.x, -p.position_um.y}) < 1) drill = true;
                }
            }
            if (!drill) throw std::runtime_error("Unexplained pad displacement on " + n.name);
            ++offset;
        }
    }
    if (b.layers.size() != d.layers.size() || b.boundaries.size() != d.boundaries.size() ||
        b.cutouts.size() != d.cutouts.size() || b.nets.size() != d.nets.size() ||
        b.vias.size() != d.vias.size() || b.planes.size() != d.planes.size() ||
        b.fixed_wires.size() != d.fixed_wires.size() || b.fixed_vias.size() != d.fixed_vias.size() ||
        b.default_width != d.default_width || b.default_clearance != d.default_clearance)
        throw std::runtime_error("Different model totals or default rules");
    for (std::size_t i = 0; i < b.layers.size(); ++i)
        if (b.layers[i].name != d.layers[i].name) throw std::runtime_error("Different layer names");
    std::cout << "layers,nets,via_types,cutouts,dsn_edge_points,native_edge_points,dsn_pads,native_pads,"
                 "dsn_keepouts,native_keepouts,dsn_pad_rules,native_pad_rules,dsn_custom_outlines,dsn_masks,"
                 "native_masks,roundrect,custom,npth,net_rule_diffs,net_pad_count_diffs,net_index_diffs,"
                 "offset_pins,rounded_pins\n"
              << b.layers.size() << ',' << b.nets.size() << ',' << b.vias.size() << ',' << b.cutouts.size()
              << ',' << d.boundaries.at(0).size() << ',' << b.boundaries.at(0).size()
              << ',' << d.pads.size() << ',' << b.pads.size() << ',' << d.keepouts.size() << ',' << b.keepouts.size()
              << ',' << d.pad_clearances.size() << ',' << b.pad_clearances.size() << ',' << outlines << ',' << masks
              << ',' << native_masks << ',' << roundrect << ',' << custom << ',' << npth << ',' << rules
              << ',' << pins << ',' << order
              << ',' << offset << ',' << rounded << '\n';
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc == 5 && std::string_view(argv[1]) == "route")
        route(kr::load_native_board_for_routing(argv[2]), argv[3], argv[4]);
    else if (argc == 4 && std::string_view(argv[1]) == "compare")
        compare(kr::load_native_board_for_routing(argv[2]), kr::read_dsn(kr::read_file(argv[3])));
    else
        throw std::invalid_argument("Use route INPUT.kicad_pcb OUTPUT.kicad_pcb OUTPUT.ses or compare INPUT.kicad_pcb INPUT.dsn");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

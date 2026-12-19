// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Functional checks for the three named-net fixtures. No router or KiCad process.
#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <tuple>

namespace {
using namespace kr;

template<class T, class Key>
bool same(const std::vector<T>& a, const std::vector<T>& b, Key key) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [&](const T& x, const T& y) { return key(x) == key(y); });
}

auto pad_key(const KiCadPad& p) {
    return std::tie(p.footprint_ref, p.pad_number, p.uuid, p.net_id, p.net_name, p.pad_type,
                    p.pad_shape, p.position_um.x, p.position_um.y, p.local_position_um.x,
                    p.local_position_um.y, p.rotation_deg, p.size_um.x, p.size_um.y, p.drill_um,
                    p.drill_offset_um.x, p.drill_offset_um.y, p.copper_layers, p.package_length_um,
                    p.package_delay_ps, p.pin_function, p.pin_type, p.locked, p.zone_connect);
}

auto track_key(const KiCadSegment& s) {
    return std::tie(s.start_um.x, s.start_um.y, s.end_um.x, s.end_um.y, s.width_um, s.layer,
                    s.net_id, s.net_name, s.uuid, s.locked);
}

// Compare the model of these fixtures. Byte offsets can change after a property edit.
std::string difference(const KiCadPcb& a, const KiCadPcb& b) {
    auto board = [](const KiCadPcb& p) {
        return std::tie(p.format_version, p.generator, p.generator_version, p.uses_named_nets,
                        p.stackup.board_thickness_um, p.warnings);
    };
    if (board(a) != board(b)) return "board";
    if (a.stackup.has_stackup || b.stackup.has_stackup || !a.vias.empty() || !b.vias.empty() ||
        !a.zones.empty() || !b.zones.empty()) return "fixture outside the checked model";
    if (!same(a.layers, b.layers, [](const KiCadLayer& l) {
            return std::tie(l.id, l.canonical_name, l.user_name, l.raw_type, l.kind,
                            l.is_copper, l.copper_order);
        })) return "layer";
    if (!same(a.nets, b.nets, [](const KiCadNet& n) { return std::tie(n.id, n.name); }))
        return "net";
    if (!same(a.properties, b.properties, [](const KiCadBoardProperty& p) {
            return std::tie(p.key, p.value);
        })) return "property";
    if (!same(a.footprints, b.footprints, [](const KiCadFootprint& f) {
            return std::tie(f.library_id, f.reference, f.value, f.layer, f.uuid, f.position_um.x,
                            f.position_um.y, f.rotation_deg, f.locked);
        })) return "footprint";
    for (std::size_t i = 0; i < a.footprints.size(); ++i) {
        const auto& fp = a.footprints[i];
        if (!same(fp.pads, b.footprints[i].pads, pad_key)) return "pad on " + fp.reference;
    }
    if (!same(a.segments, b.segments, track_key)) return "segment";
    if (!same(a.arcs, b.arcs, [](const KiCadArc& arc) {
            return std::tuple_cat(track_key(arc), std::tie(arc.mid_um.x, arc.mid_um.y));
        })) return "arc";
    return {};
}

void check(const KiCadPcb& expected, const KiCadPcb& actual) {
    const auto field = difference(expected, actual);
    if (!field.empty()) throw std::runtime_error("readback mismatch: " + field);
}

void roundtrip(const std::string& path) {
    auto board = read_kicad_pcb_file(path);
    if (board.nets.empty() || board.footprints.empty() || board.footprints.front().pads.empty() ||
        !board.properties.empty()) throw std::runtime_error("unexpected fixture contents");

    const auto text = board.write_with_edits({});
    if (text != board.raw_text) throw std::runtime_error("unchanged write differs");
    check(board, read_kicad_pcb(text));
    std::cout << "readback unchanged\n";

    // Exercise both insertion and replacement. Set the expected value independently.
    int mode = 0;
    for (const std::string value : {"A", "B (rev 2)", "Label \"C\" \\ test"}) {
        KiCadEditSet edits;
        edits.upsert_properties.push_back({"Revision", value});
        auto& pad = board.footprints.front().pads.front();
        edits.set_pad_zone_connect.push_back({pad.footprint_ref, pad.pad_number, mode, pad.position_um});
        auto actual = read_kicad_pcb(board.write_with_edits(edits));
        board.properties = {{"Revision", value}};
        pad.zone_connect = mode;
        check(board, actual);
        board = std::move(actual);
        std::cout << "readback edit " << mode << '\n';
        ++mode;
    }
}

void refusal() {
    try {
        (void)read_kicad_pcb("(kicad_sch (version 20250114))");
    } catch (const ParseError& e) {
        if (std::string_view(e.what()).find("kicad_sch") == std::string_view::npos) throw;
        std::cout << "refused kicad_sch\n";
        return;
    }
    throw std::runtime_error("accepted a schematic as a board");
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2 && argc != 3) {
        std::cerr << "Usage: fuzz_kicad_pcb BOARD [READBACK] | --refusal\n";
        return 2;
    }
    try {
        if (argc == 3) {
            check(kr::read_kicad_pcb_file(argv[1]), kr::read_kicad_pcb_file(argv[2]));
        } else if (std::string_view(argv[1]) == "--refusal") {
            refusal();
        } else {
            roundtrip(argv[1]);
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << argv[1] << ": " << e.what() << '\n';
        return 1;
    }
}

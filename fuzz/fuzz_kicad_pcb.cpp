// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Functional checks for native board files. No router or KiCad process.
#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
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

bool same_stackup(const KiCadStackup& a, const KiCadStackup& b) {
    auto key = [](const KiCadStackup& s) {
        return std::tie(s.has_stackup, s.board_thickness_um, s.copper_finish,
                        s.dielectric_constraints, s.missing_fields);
    };
    return key(a) == key(b) &&
           same(a.copper_layers, b.copper_layers, [](const StackupCopperLayer& l) {
               return std::tie(l.layer_id, l.copper_order, l.stackup_index, l.canonical_name,
                               l.type, l.thickness_um);
           }) &&
           same(a.dielectrics, b.dielectrics, [](const StackupDielectricLayer& l) {
               return std::tie(l.stackup_index, l.sublayer_index, l.name, l.type, l.material,
                               l.thickness_um, l.epsilon_r, l.loss_tangent,
                               l.upper_copper_layer, l.lower_copper_layer);
           }) &&
           same(a.solder_masks, b.solder_masks, [](const StackupMaskLayer& l) {
               return std::tie(l.stackup_index, l.name, l.type, l.material, l.thickness_um,
                               l.epsilon_r, l.loss_tangent);
           });
}

bool same_zone(const KiCadZone& a, const KiCadZone& b) {
    auto key = [](const KiCadZone& z) {
        return std::tie(z.name, z.net_name, z.net_id, z.uuid, z.layers, z.is_keepout, z.priority,
                        z.clearance_um, z.min_thickness_um, z.thermal_gap_um, z.thermal_bridge_width_um,
                        z.connect_pads_mode, z.hatch_pitch_um, z.island_removal_mode);
    };
    auto point = [](const Vec2& v) { return std::tie(v.x, v.y); };
    auto polygon = [](const KiCadFilledPolygon& f) {
        const auto& box = f.bbox_um;
        return std::tie(f.layer, f.net_name, f.zone_uuid, f.is_island, box.x0, box.y0, box.x1, box.y1);
    };
    return key(a) == key(b) && same(a.outline_um, b.outline_um, point) &&
           std::equal(a.filled_polygons.begin(), a.filled_polygons.end(),
                      b.filled_polygons.begin(), b.filled_polygons.end(),
                      [&](const auto& x, const auto& y) {
                          return polygon(x) == polygon(y) && same(x.pts_um, y.pts_um, point);
                      });
}

// Byte offsets can change after a property edit.
std::string difference(const KiCadPcb& a, const KiCadPcb& b) {
    auto board = [](const KiCadPcb& p) {
        return std::tie(p.format_version, p.generator, p.generator_version, p.uses_named_nets,
                        p.warnings);
    };
    if (board(a) != board(b)) return "board";
    if (!same_stackup(a.stackup, b.stackup)) return "stackup";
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
    if (!same(a.vias, b.vias, [](const KiCadVia& v) {
            return std::tie(v.position_um.x, v.position_um.y, v.size_um, v.drill_um, v.via_type,
                            v.start_layer, v.end_layer, v.span_layers, v.net_name, v.net_id, v.uuid,
                            v.locked, v.free, v.remove_unused_layers, v.keep_end_layers, v.filled,
                            v.capped, v.backdrill_start_layer, v.backdrill_end_layer,
                            v.backdrill_size_um, v.padstack_raw);
        })) return "via";
    if (!std::equal(a.zones.begin(), a.zones.end(), b.zones.begin(), b.zones.end(), same_zone))
        return "zone";
    return {};
}

void check(const KiCadPcb& expected, const KiCadPcb& actual) {
    const auto field = difference(expected, actual);
    if (!field.empty()) throw std::runtime_error("readback mismatch: " + field);
}

void roundtrip(KiCadPcb board, const std::filesystem::path& copies = {}) {
    if (board.nets.empty()) throw std::runtime_error("no nets to check");
    if (!copies.empty() && !std::filesystem::create_directory(copies))
        throw std::runtime_error("output directory already exists");

    const auto text = board.write_with_edits({});
    if (text != board.raw_text) throw std::runtime_error("unchanged write differs");
    check(board, read_kicad_pcb(text));
    std::cout << "readback unchanged\n";

    // Exercise both insertion and replacement. Set the expected value independently.
    int mode = 0;
    for (const std::string value : {"A", "B (rev 2)", "Label \"C\" \\ test"}) {
        KiCadEditSet edits;
        edits.upsert_properties.push_back({"Revision", value});
        auto fp = std::find_if(board.footprints.begin(), board.footprints.end(),
                               [](const auto& f) { return !f.pads.empty(); });
        if (fp == board.footprints.end()) throw std::runtime_error("no pad to edit");
        auto& pad = fp->pads.front();
        edits.set_pad_zone_connect.push_back({pad.footprint_ref, pad.pad_number, mode, pad.position_um});
        auto actual = read_kicad_pcb(board.write_with_edits(edits));
        auto property = std::find_if(board.properties.begin(), board.properties.end(),
                                     [](const auto& p) { return p.key == "Revision"; });
        if (property == board.properties.end()) board.properties.push_back({"Revision", value});
        else property->value = value;
        pad.zone_connect = mode;
        check(board, actual);
        if (!copies.empty()) {
            std::ofstream stream(copies / (std::to_string(mode) + ".kicad_pcb"), std::ios::binary);
            stream.exceptions(std::ios::failbit | std::ios::badbit);
            stream << actual.raw_text;
            stream.close();
        }
        board = std::move(actual);
        std::cout << "readback edit " << mode << '\n';
        ++mode;
    }
}

// The geometry fixtures use whole micrometres and quarter turns.
// Report the physical pads separately, including pads with the same number.
void geometry(const KiCadPcb& board) {
    std::cout << std::setprecision(17);
    std::cout << "copper";
    for (const auto& layer : board.copper_layer_names()) std::cout << ' ' << layer;
    std::cout << '\n';
    for (const auto& net : board.nets)
        if (!net.name.empty()) std::cout << "net " << net.name << '\n';
    for (const auto& p : board.properties)
        std::cout << "property " << p.key << '=' << p.value << '\n';
    for (const auto& fp : board.footprints) {
        std::cout << "part " << fp.reference << ' ' << fp.layer << ' ' << fp.position_um.x
                  << ' ' << fp.position_um.y << ' ' << fp.rotation_deg << '\n';
        for (const auto& pad : fp.pads) {
            if (pad.zone_connect)
                std::cout << "zone_connect " << fp.reference << ' ' << pad.pad_number << ' '
                          << *pad.zone_connect << '\n';
            std::cout << "pad " << fp.reference << ' ' << pad.pad_number << ' ' << pad.net_name
                      << ' ' << pad.position_um.x << ' ' << pad.position_um.y << ' '
                      << pad.size_um.x << ' ' << pad.size_um.y << ' '
                      << std::fmod(pad.rotation_deg + 360, 360)
                      << ' ' << pad.pad_shape << ' ' << pad.drill_um;
            for (const auto& layer : pad.copper_layers) std::cout << ' ' << layer;
            std::cout << '\n';
        }
    }
    for (const auto& a : board.arcs) {
        std::cout << "arc " << a.net_name << ' ' << a.layer << ' ' << a.start_um.x << ' '
                  << a.start_um.y << ' ' << a.mid_um.x << ' ' << a.mid_um.y << ' '
                  << a.end_um.x << ' ' << a.end_um.y << ' ' << a.width_um << '\n';
    }
    for (const auto& s : board.segments) {
        std::cout << "segment " << s.net_name << ' ' << s.layer << ' ' << s.start_um.x << ' '
                  << s.start_um.y << ' ' << s.end_um.x << ' ' << s.end_um.y << ' ' << s.width_um << '\n';
    }
}

void move_sensor(KiCadPcb board, const std::filesystem::path& copies) {
    auto fp = std::find_if(board.footprints.begin(), board.footprints.end(),
                           [](const auto& f) { return f.reference == "U1"; });
    if (fp == board.footprints.end()) throw std::runtime_error("missing U1");
    const auto& node = board.root.items.at(fp->top_level_index);
    const auto* at = node.find("at");
    if (!at || at->size() < 3) throw std::runtime_error("missing U1 position");

    // Change only the two coordinates of the footprint, not a child pad or label.
    auto raw = board.raw_text.substr(node.byte_start, node.byte_end - node.byte_start);
    raw.replace(at->items[1].byte_start - node.byte_start,
                at->items[2].byte_end - at->items[1].byte_start, "14.25 12.5");
    KiCadEditSet edits;
    edits.replace_top_level_raw.emplace_back(fp->top_level_index, raw);
    const auto text = board.write_with_edits(edits);
    const auto actual = read_kicad_pcb(text);

    const Vec2 target{14250, 12500};
    const auto delta = target - fp->position_um;
    fp->position_um = target;
    for (auto& pad : fp->pads) pad.position_um = pad.position_um + delta;
    check(board, actual);

    if (!std::filesystem::create_directory(copies))
        throw std::runtime_error("output directory already exists");
    std::ofstream stream(copies / "moved.kicad_pcb", std::ios::binary);
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream << text;
    stream.close();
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
    const std::string_view command = argc > 1 ? argv[1] : "";
    const bool copies = command == "--copies" || command == "--move";
    const bool report = command == "--geometry";
    if ((copies && (argc != 4 || !*argv[3])) || (report && argc != 3) ||
        (!copies && !report && argc != 2 && argc != 3)) {
        std::cerr << "Usage: fuzz_kicad_pcb BOARD [READBACK] | --copies BOARD NEW_DIR | --refusal\n"
                     "       fuzz_kicad_pcb --move BOARD NEW_DIR | --geometry BOARD\n";
        return 2;
    }
    try {
        if (command == "--move") {
            move_sensor(read_kicad_pcb_file(argv[2]), argv[3]);
        } else if (report) {
            geometry(read_kicad_pcb_file(argv[2]));
        } else if (copies) {
            KiCadPcb input;
            try {
                input = read_kicad_pcb_file(argv[2]);
            } catch (const ParseError& e) {
                // Only an initial parse error is a refusal. A bad edit is a failure.
                std::cerr << argv[2] << ": refused: " << e.what() << '\n';
                return 3;
            }
            roundtrip(std::move(input), argv[3]);
        } else if (argc == 3) {
            check(kr::read_kicad_pcb_file(argv[1]), kr::read_kicad_pcb_file(argv[2]));
        } else if (command == "--refusal") {
            refusal();
        } else {
            roundtrip(read_kicad_pcb_file(argv[1]));
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << ((copies || report) ? argv[2] : argv[1]) << ": " << e.what() << '\n';
        return 1;
    }
}

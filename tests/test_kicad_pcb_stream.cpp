// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <utility>

#include "kr/kicad_pcb_stream.hpp"

using namespace kr;

namespace {

bool equal_point(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }

void same_path(const std::vector<Vec2>& a, const std::vector<Vec2>& b) {
    REQUIRE(a.size() == b.size());
    CHECK(std::equal(a.begin(), a.end(), b.begin(), equal_point));
}

void same_net(const auto& a, const auto& b) {
    CHECK(a.net_id == b.net_id);
    CHECK(a.net_name == b.net_name);
    CHECK(a.uuid == b.uuid);
    CHECK(a.byte_start == b.byte_start);
    CHECK(a.byte_end == b.byte_end);
}

void same_track(const KiCadSegment& a, const KiCadSegment& b) {
    same_net(a, b);
    CHECK(a.layer == b.layer);
    CHECK(a.width_um == b.width_um);
    CHECK(a.locked == b.locked);
    CHECK(equal_point(a.start_um, b.start_um));
    CHECK(equal_point(a.end_um, b.end_um));
}

void same_footprint(const KiCadFootprint& a, const KiCadFootprint& b) {
    CHECK(a.library_id == b.library_id);
    CHECK(a.reference == b.reference);
    CHECK(a.value == b.value);
    CHECK(a.layer == b.layer);
    CHECK(a.uuid == b.uuid);
    CHECK(a.locked == b.locked);
    CHECK(equal_point(a.position_um, b.position_um));
    CHECK(a.rotation_deg == b.rotation_deg);
    REQUIRE(a.pads.size() == b.pads.size());
    for (std::size_t i = 0; i < a.pads.size(); ++i) {
        const auto& p = a.pads[i];
        const auto& q = b.pads[i];
        same_net(p, q);
        CHECK(p.footprint_ref == q.footprint_ref);
        CHECK(p.pad_number == q.pad_number);
        CHECK(p.pad_shape == q.pad_shape);
        CHECK(p.pad_type == q.pad_type);
        CHECK(p.rotation_deg == q.rotation_deg);
        CHECK(p.locked == q.locked);
        CHECK(equal_point(p.position_um, q.position_um));
        CHECK(equal_point(p.local_position_um, q.local_position_um));
        CHECK(equal_point(p.size_um, q.size_um));
        CHECK(equal_point(p.drill_offset_um, q.drill_offset_um));
        CHECK(equal_point(p.drill_size_um, q.drill_size_um));
        CHECK(p.drill_um == q.drill_um);
        CHECK(p.drill_is_oval == q.drill_is_oval);
        CHECK(p.copper_layers == q.copper_layers);
        CHECK(p.has_layer_list == q.has_layer_list);
        CHECK(p.roundrect_rratio == q.roundrect_rratio);
    }
}

void same_zone(const KiCadZone& a, const KiCadZone& b) {
    same_net(a, b);
    CHECK(a.name == b.name);
    CHECK(a.layers == b.layers);
    CHECK(a.is_keepout == b.is_keepout);
    same_path(a.outline_um, b.outline_um);
    REQUIRE(a.cutouts_um.size() == b.cutouts_um.size());
    for (std::size_t i = 0; i < a.cutouts_um.size(); ++i) same_path(a.cutouts_um[i], b.cutouts_um[i]);
    REQUIRE(a.filled_polygons.size() == b.filled_polygons.size());
    for (std::size_t i = 0; i < a.filled_polygons.size(); ++i) {
        const auto& p = a.filled_polygons[i];
        const auto& q = b.filled_polygons[i];
        CHECK(p.net_name == q.net_name);
        CHECK(p.zone_uuid == q.zone_uuid);
        CHECK(p.layer == q.layer);
        CHECK(p.is_island == q.is_island);
        same_path(p.pts_um, q.pts_um);
    }
}

std::vector<KiCadDisplayRecord> collect(std::string text) {
    std::vector<KiCadDisplayRecord> records;
    auto stats = visit_kicad_pcb(text, [&](KiCadDisplayRecord r) { records.push_back(std::move(r)); });
    CHECK(stats.input_bytes == text.size());
    // Replace the input after the parser releases its node array.
    std::fill(text.begin(), text.end(), '!');
    return records;
}

void compare(const std::string& text) {
    auto records = collect(text);
    const auto board = read_kicad_pcb(text);
    REQUIRE(records.size() + 1 == board.root.size());
    std::size_t fp = 0, via = 0, seg = 0, arc = 0, zone = 0;
    for (std::size_t i = 0; i < records.size(); ++i) {
        auto& r = records[i];
        const auto& node = board.root.items[i + 1];
        REQUIRE(r.kind == node.head());
        CHECK(r.byte_start == node.byte_start);
        CHECK(r.byte_end == node.byte_end);
        CHECK(r.line == node.line);
        CHECK(r.top_level_index == i + 1);
        if (r.kind == "footprint" || r.kind == "module") {
            same_footprint(std::get<KiCadFootprint>(r.geometry), board.footprints.at(fp++));
        } else if (r.kind == "segment") {
            same_track(std::get<KiCadSegment>(r.geometry), board.segments.at(seg++));
        } else if (r.kind == "arc") {
            auto& a = std::get<KiCadArc>(r.geometry);
            auto& b = board.arcs.at(arc++);
            same_track(a, b);
            CHECK(equal_point(a.mid_um, b.mid_um));
        } else if (r.kind == "via") {
            auto& a = std::get<KiCadVia>(r.geometry);
            auto& b = board.vias.at(via++);
            same_net(a, b);
            CHECK(equal_point(a.position_um, b.position_um));
            CHECK(a.size_um == b.size_um);
            CHECK(a.drill_um == b.drill_um);
            CHECK(a.via_type == b.via_type);
            CHECK(a.locked == b.locked);
            CHECK(a.start_layer == b.start_layer);
            CHECK(a.end_layer == b.end_layer);
            CHECK(a.span_layers == b.span_layers);
            CHECK(a.backdrill_size_um == b.backdrill_size_um);
            CHECK(a.backdrill_start_layer == b.backdrill_start_layer);
            CHECK(a.backdrill_end_layer == b.backdrill_end_layer);
        } else if (r.kind == "zone") {
            same_zone(std::get<KiCadZone>(r.geometry), board.zones.at(zone++));
        } else CHECK(std::holds_alternative<std::monostate>(r.geometry));
    }
    CHECK(fp == board.footprints.size());
    CHECK(seg == board.segments.size());
    CHECK(arc == board.arcs.size());
    CHECK(via == board.vias.size());
    CHECK(zone == board.zones.size());
}

std::string refusal(auto read) {
    try {
        read();
    } catch (const ParseError& error) {
        return std::string("parse ") + error.what();
    } catch (const std::invalid_argument& error) {
        return std::string("argument ") + error.what();
    }
    return {};
}

void reject(const std::string& text, UnknownBoardToken policy = UnknownBoardToken::Reject) {
    INFO(text.substr(0, 120));
    const auto expected = refusal([&] { read_kicad_pcb(text, policy); });
    REQUIRE_FALSE(expected.empty());
    int calls = 0;
    CHECK(refusal([&] { visit_kicad_pcb(text, [&](auto) { ++calls; }, policy); }) == expected);
    CHECK(calls == 0);
}

std::size_t full_node_bytes(const KiCadSExpr& node) {
    auto bytes = node.items.capacity() * sizeof(KiCadSExpr);
    for (const auto& child : node.items) bytes += full_node_bytes(child);
    return bytes;
}

}  // namespace

TEST_CASE("Display records agree with the native board fixtures", "[item465]") {
    for (const auto* name : {"front", "back", "layers", "stackup-vias-zones"}) {
        CAPTURE(name);
        std::ifstream file(std::string(KR_SOURCE_DIR) + "/tests/fixtures/native-" + name + ".kicad_pcb",
                           std::ios::binary);
        REQUIRE(file.good());
        compare(std::string(std::istreambuf_iterator<char>(file), {}));
    }
}

TEST_CASE("Display records own their text and use the complete net table", "[item465]") {
    const std::string body = R"pcb(
 # Ignore a closing bracket and a quote ) "
 (module "A\"B" locked (fp_text reference "J\\2") (fp_text value "a\tb\nc\rd\q") (at 1 2 45)
   (pad 1 thru_hole roundrect (at 4 5 30) (size 2 3) (roundrect_rratio 0.25)
     (drill oval 1 2 (offset 1 0)) (net 12) (layers "F&B.Cu") (die_length 1) (die_delay 3)))
 (footprint "B" (at 0 0 180) (property "Value" "B") (pad 2 smd circle (net "12") (layers "*In.Cu")))
 (footprint "C" (at 0 0 270) (pad 3 smd rect (net "added")))
 (segment (start 1 2) (end 3 4) (width 1) (layer F.Cu) (net 12) (locked no) (tstamp "S"))
 (arc (start 0 0) (mid 1 1) (end 2 0) (width 1) (layer F.Cu) (net "added") (locked yes))
 (via micro (layers B.Cu F.Cu) (backdrill (layers B.Cu In1.Cu) (size 1)) (net 12))
 (via (layers L1 L2) (net 8 "local"))
 (zone (net 12) (layers "*.Cu") (uuid "Z") (polygon (pts)) (polygon (pts (xy 0 0) (xy 1 1)))
   (polygon (pts (arc (start 0 0) (mid 1 1) (end 2 0)) (xy 1 0)))
   (filled_polygon (island) (pts (xy 0 0) (xy 0 1) (xy 1 0))))
 (zone (net_name "fallback") (layer "F.Mask") (keepout))
 (gr_text "line
2")
 (layers (2 B.Cu signal) (0 F.Cu signal) (4 In1.Cu signal))
)pcb";
    const std::string nets = R"pcb((net 12 "A\"B\\net") (net 3 "12"))pcb";
    compare("(kicad_pcb " + body + nets + ")");
    compare("(kicad_pcb " + nets + body + ")");
    auto records = collect("(kicad_pcb " + body + nets + ")");
    const auto& fp = std::get<KiCadFootprint>(records.at(0).geometry);
    CHECK(fp.pads.at(0).net_name == "A\"B\\net");
    CHECK(fp.value == "a\tb\nc\rdq");
    CHECK(std::get<KiCadFootprint>(records.at(1).geometry).pads.at(0).net_id == 3);
    CHECK(std::get<KiCadFootprint>(records.at(2).geometry).pads.at(0).net_id == 13);
}

TEST_CASE("The display reader checks omitted records and the last record", "[item465]") {
    for (auto text : {"", "bad", "()", "(other (unknown))", "(kicad_pcb) ()", "(kicad_pcb (", "(kicad_pcb a)",
                      "(kicad_pcb ())", "(kicad_pcb (\"net\" 1 X))", "(kicad_pcb (future))",
                      "(kicad_pcb (version -1))", "(kicad_pcb (version \"4\"))", "(kicad_pcb (version 20261031))",
                      "(kicad_pcb (version 99999999999999))", "(kicad_pcb (version 4) (version 4))",
                      "(kicad_pcb (bad) (version 4) (version 5) (", "(kicad_pcb (bad) (version 20260207))",
                      "(kicad_pcb (gr_text \"bad", "(kicad_pcb (gr_text \"bad\\", "(kicad_pcb (zone) (general (thickness x)))",
                      "(kicad_pcb (layers (1 () signal)))", "(kicad_pcb (setup (stackup (layer F.Mask (epsilon_r x)))))",
                      "(kicad_pcb (setup (stackup (layer dielectric1 (loss_tangent x)))))",
                      "(kicad_pcb (setup (stackup (layer F.Cu (thickness x)))) (layers (0 F.Cu signal)))",
                      "(kicad_pcb (net 2147483647 old) (segment (net \"next\")))",
                      "(kicad_pcb (arc))", "(kicad_pcb (via (backdrill (layers F.Cu ()))))",
                      "(kicad_pcb (footprint U (pad () smd rect)))", "(kicad_pcb (module A (pad 1 smd rect (die_delay x))))",
                      "(kicad_pcb (zone (polygon (pts (xy 1 1))) (polygon (pts (arc)))))",
                      "(kicad_pcb (segment)\n (image (data ok))\n (zone (filled_polygon (pts (xy 1 bad)))))"})
        reject(text);
    reject(std::string("# comment\n(kicad_pcb (net 2 x))") + '\0');
    reject(std::string(513, '('));
    compare("(kicad_pcb (group " + std::string(510, '(') + "ok" + std::string(510, ')') + "))");
    reject("(kicad_pcb (future) (segment (width bad)))", UnknownBoardToken::Preserve);
    reject("(kicad_pcb (future) (\"zone\"))", UnknownBoardToken::Preserve);
    int calls = 0;
    auto stats = visit_kicad_pcb("(kicad_pcb (future (data x)))", [&](auto r) {
        CHECK(r.kind == "future");
        ++calls;
    }, UnknownBoardToken::Preserve);
    CHECK(calls == 1);
    CHECK(stats.geometry_bytes == 0);
}

TEST_CASE("Duplicate display records reuse the same node capacity", "[item465]") {
    std::string body;
    for (int i = 0; i < 1024; ++i) body += "(segment (start 1 2) (end 3 4) (net 1))";
    auto measure = [](const std::string& text) {
        const auto stats = visit_kicad_pcb(text, [](auto) {});
        const auto bytes = full_node_bytes(read_kicad_pcb(text).root);
        CHECK(stats.input_bytes == text.size());
        CHECK(stats.peak_node_bytes > 0);
        CHECK(stats.peak_node_bytes < bytes);
        CHECK(stats.geometry_bytes > 0);
        return std::pair{stats, bytes};
    };
    const auto [one, small] = measure("(kicad_pcb " + body + ")");
    const auto [two, large] = measure("(kicad_pcb " + body + body + ")");
    CHECK(large > small);
    CHECK(two.peak_node_capacity == one.peak_node_capacity);
    CHECK(two.peak_node_bytes == one.peak_node_bytes);
    CHECK(two.geometry_bytes == 2 * one.geometry_bytes);
}

TEST_CASE("The display reader uses the file limit across records", "[item465][large]") {
    std::string dense = "(kicad_pcb";
    for (int i = 0; i < 4'000'000; ++i) dense += " a";
    reject(dense + ")");
}

TEST_CASE("The display reader accepts the large fill from item 355", "[item465][large]") {
    constexpr std::size_t count = 1'000'100;
    std::string text = "(kicad_pcb (zone (net 7) (layer F.Cu) (filled_polygon (pts ";
    text.reserve(count * 17);
    for (std::size_t i = 0; i < count; ++i)
        text += "(xy " + std::to_string(10 + i % 80) + ".25 " + std::to_string(10 + i / 12600) + ".5)\n";
    text += "))) (net 7 GND))";
    std::vector<KiCadDisplayRecord> records;
    auto stats = visit_kicad_pcb(text, [&](auto r) { records.push_back(std::move(r)); });
    REQUIRE(records.size() == 2);
    auto& zone = std::get<KiCadZone>(records.front().geometry);
    REQUIRE(zone.filled_polygons.at(0).pts_um.size() == count);
    CHECK(zone.net_name == "GND");
    CHECK(stats.input_bytes == text.size());
    CHECK(stats.peak_node_capacity > 4'000'000);
    CHECK(stats.geometry_bytes >= count * sizeof(Vec2));
    const auto board = read_kicad_pcb(text);
    CHECK(stats.peak_node_bytes < full_node_bytes(board.root));
    same_zone(zone, board.zones.at(0));
}

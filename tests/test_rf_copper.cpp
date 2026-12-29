// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rf_copper.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cstdlib>

namespace {
using namespace kr;

std::string plane(const std::string& layer, int number) {
    const std::string ring = "(pts (xy 2 2) (xy 78 2) (xy 78 78) (xy 2 78))";
    return "(zone (net \"GND\") (layer \"" + layer + "\") (uuid \"00000000-0000-4000-8000-00000000000" +
        std::to_string(number) + "\") (hatch edge 0.5) (connect_pads yes (clearance 0.2)) (min_thickness 0.2)"
        " (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3)) (polygon " + ring +
        ") (filled_polygon (layer \"" + layer + "\") " + ring + "))\n";
}

ZoneRefillInput fixture(std::string extra = {}, std::string height = "0.3", std::string er = "(epsilon_r 4.2)") {
    return {R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" power) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (setup (stackup
  (layer "F.Cu" (type "copper") (thickness 0.035))
  (layer "dielectric 1" (type "prepreg") (material "FR4") (thickness )" + height + ") " + er + R"( (loss_tangent 0.02))
  (layer "In1.Cu" (type "copper") (thickness 0.035))
  (layer "dielectric 2" (type "core") (material "FR4") (thickness 0.86) (epsilon_r 4) (loss_tangent 0.02))
  (layer "In2.Cu" (type "copper") (thickness 0.035))
  (layer "dielectric 3" (type "prepreg") (material "FR4") (thickness 0.3) (epsilon_r 4.2) (loss_tangent 0.02))
  (layer "B.Cu" (type "copper") (thickness 0.035))))
 (gr_rect (start 0 0) (end 80 80) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))
 (footprint "Ground" (layer "F.Cu") (at 4 4)
  (property "Reference" "P1" (at 0 0) (layer "F.SilkS") (hide yes))
  (attr through_hole board_only)
  (pad "1" thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.7) (layers "*.Cu" "*.Mask") (net "GND")))
 )" + plane("In1.Cu", 1) + plane("In2.Cu", 2) + extra + ")", {}, {}};
}

// The geometry tests use the fixture's exact, already filled planes.
// The live test below runs a separate refill and DRC with KiCad.
ZoneRefillOutput saved(ZoneRefillInput input, ZoneCheck, std::stop_token) {
    return {input.board, R"({"kicad_version":"10.0.9","coordinate_units":"mm","ignored_checks":[],
        "violations":[],"unconnected_items":[]})"};
}

RfViaSpec spec() { return {"GND", "F.Cu", "B.Cu", 600, 300, 2000}; }

StitchGrid grid() { return {Shape::rect(10000, 20000, 16000, 26000), 700, true}; }

std::string uuid(int i) { return "10000000-0000-4000-8000-00000000000" + std::to_string(i); }

RfFence path(bool split = false) {
    RfFence f{{uuid(1)}, {10000, 10000}, 1000};
    if (split) f.track_uuids.insert(f.track_uuids.end(), {uuid(2), uuid(3)});
    f.track_uuids.push_back(uuid(4));
    return f;
}

std::string signal(bool split = false) {
    auto line = [](int x0, int x1, int i) {
        return "(segment (start " + std::to_string(x0) + " 10) (end " + std::to_string(x1) +
            " 10) (width 0.2) (layer \"F.Cu\") (net \"SIG\") (uuid \"" + uuid(i) + "\"))\n";
    };
    return (split ? line(10, 13, 1) + line(17, 13, 2) + line(17, 22, 3) : line(10, 22, 1)) +
        R"((arc (start 22 10) (mid 25.535534 11.464466) (end 27 15)
         (width 0.2) (layer "F.Cu") (net "SIG") (uuid ")" + uuid(4) + R"("))
        (footprint "Signal" (layer "F.Cu") (at 10 10)
         (property "Reference" "P2" (at 0 0) (layer "F.SilkS") (hide yes))
         (attr smd board_only)
         (pad "1" smd circle (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net "SIG"))
         (pad "2" smd circle (at 17 5) (size 0.4 0.4) (layers "F.Cu") (net "SIG"))))";
}

const std::string keepout = R"((zone (net "") (layer "B.Cu") (hatch edge 0.5)
 (keepout (tracks allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))
 (polygon (pts (xy 23.9 9.2) (xy 24.1 9.2) (xy 24.1 9.5) (xy 23.9 9.5)))))";

RfPrimitive primitive(RfKind kind) {
    RfPrimitive p;
    p.kind = kind;
    p.reference = "RF1";
    p.net = "IN";
    p.ground = "GND";
    p.layer = "F.Cu";
    p.reference_layer = "In1.Cu";
    p.axis = {1, 0};
    p.origin_um = {16000, 27000};
    p.width_um = 2000;
    p.length_um = 8000;
    p.second_width_um = 1000;
    p.branch_um = 4000;
    p.coupled_net = "OUT";
    p.frequency_hz = 2.4e9;
    p.gap_um = 2000;
    p.impedance_ohm = 50;
    p.taper_a = 3;
    return p;
}

Em3dCutout cut(const RfPreview& result) {
    Em3dCutout r;
    r.box_um = Box{0, 0, 80000, 80000};
    r.plating_um = 20;
    for (const auto& port : result.ports) r.ports.push_back(port.em);
    return r;
}

TEST_CASE("Grid pitch, inset and stagger use the via rim", "[rf_copper]") {
    auto g = grid();
    auto input = fixture();
    auto first = stitch_grid(input, spec(), g, saved);
    REQUIRE(first.vias.size() == 8);
    CHECK(first.vias[0].span_layers.size() == 4);
    CHECK(first.vias[0].drill_um == 300);
    CHECK(first.vias[3].position_um.x == 12000);
    CHECK(first.vias[3].position_um.y == 23000);
    CHECK(stitch_grid(input, spec(), g, saved).board == first.board);
    input.board = first.board;
    CHECK(stitch_grid(input, spec(), g, saved).board == first.board);
    g.staggered = false;
    auto plain = stitch_grid(fixture(), spec(), g, saved);
    REQUIRE(plain.vias.size() == 9);
    for (std::size_t i = 0; i < plain.vias.size(); ++i) {
        CHECK(plain.vias[i].position_um.x == 11000 + static_cast<double>(i % 3) * 2000);
        CHECK(plain.vias[i].position_um.y == 21000 + static_cast<double>(i / 3) * 2000);
    }
    g.region.holes.push_back(Shape::rect(13700, 22500, 14500, 23500));
    CHECK(stitch_grid(fixture(), spec(), g, saved).vias.size() == 7);
}

TEST_CASE("A drill must clear every layer and reach two pad connected planes", "[rf_copper]") {
    auto s = spec();
    auto g = grid();
    auto input = fixture(R"((segment (start 10 21.909) (end 11 21.909) (width 0.8) (layer "B.Cu") (net "Z")))");
    CHECK(stitch_grid(input, s, g, saved).vias.size() == 7);
    s.last_layer = "In1.Cu";
    CHECK_THROWS(stitch_grid(input, s, g, saved));
    input.project = R"({"board":{"design_settings":{"rules":{"allow_blind_buried_vias":true}}}})";
    CHECK(stitch_grid(input, s, g, saved).vias.empty());
    s.last_layer = "In2.Cu";
    const auto partial = stitch_grid(input, s, g, saved);
    REQUIRE(partial.vias.size() == 8);
    CHECK(partial.vias.front().span_layers.size() == 3);
    CHECK(partial.vias.front().via_type == "blind");
    s.last_layer = "F.Cu";
    CHECK_THROWS(stitch_grid(input, s, g, saved));
    s = spec();
    s.drill_um = s.diameter_um;
    CHECK_THROWS(stitch_grid(input, s, g, saved));
    s = spec();
    s.pitch_um = 0;
    CHECK_THROWS(stitch_grid(input, s, g, saved));
    auto island = fixture();
    auto marked = island;
    marked.board.insert(marked.board.find("(filled_polygon") + 15, " (island)");
    CHECK(stitch_grid(marked, spec(), g, saved).vias.empty());
    for (auto layer : {"In1.Cu", "In2.Cu"}) {
        const std::string key = std::string("(filled_polygon (layer \"") + layer + "\") (pts (xy 2 2) (xy 78 2) (xy 78 78) (xy 2 78))";
        island.board.replace(island.board.find(key), key.size(), std::string("(filled_polygon (layer \"") +
            layer + "\") (pts (xy 9 9) (xy 78 9) (xy 78 78) (xy 9 78))");
    }
    CHECK(stitch_grid(island, spec(), g, saved).vias.empty());
    auto lost = [&](ZoneRefillInput copy, ZoneCheck mode, std::stop_token token) {
        if (mode == ZoneCheck::Refill) copy.board = island.board;
        return saved(copy, mode, token);
    };
    CHECK_THROWS_WITH(stitch_grid(fixture(), spec(), g, lost), Catch::Matchers::ContainsSubstring("lost plane contact"));
}

TEST_CASE("A split or reversed line cannot reset fence pitch at the bend", "[rf_copper]") {
    auto a = fence_tracks(fixture(signal()), spec(), path(), saved);
    auto b = fence_tracks(fixture(signal(true)), spec(), path(true), saved);
    REQUIRE(a.vias.size() == 21);
    REQUIRE(a.vias.size() == b.vias.size());
    CHECK(a.uncovered.empty());
    CHECK(a.board.find(signal()) != std::string::npos);
    for (std::size_t i = 0; i < a.vias.size(); ++i) {
        const auto v = a.vias[i].position_um;
        CHECK(norm(v - b.vias[i].position_um) == 0);
        const auto j = i < 11 ? i : i - 11;
        if (j <= 6) {
            CHECK(v.x == 10000 + static_cast<double>(j) * 2000);
            CHECK(v.y == (i < 11 ? 9000 : 11000));
        } else {
            const double radius = i < 11 ? 6000 : 4000;
            CHECK(std::abs(norm(v - Vec2{22000, 15000}) - radius) < 0.002);
            CHECK(std::abs(radius * std::atan2(v.x - 22000, 15000 - v.y) -
                           static_cast<double>(j - 6) * 2000) < 0.002);
        }
    }
}

TEST_CASE("A keepout under the outer bend exposes the full gap", "[rf_copper]") {
    auto f = path();
    f.side = FenceSide::Left;
    auto result = fence_tracks(fixture(signal() + keepout), spec(), f, saved);
    REQUIRE(result.uncovered.size() == 1);
    CHECK(result.uncovered[0].side == FenceSide::Left);
    CHECK(result.uncovered[0].from_um == 12000);
    CHECK(result.uncovered[0].to_um == 16000);
    CHECK(result.vias.size() == 10);
    f.side = FenceSide::Right;
    CHECK(fence_tracks(fixture(signal() + keepout), spec(), f, saved).uncovered.empty());
    f.offset_um = 6000;
    CHECK_THROWS(fence_tracks(fixture(signal()), spec(), f, saved));
    f.origin_um = {};
    CHECK_THROWS(fence_tracks(fixture(signal()), spec(), f, saved));
}

TEST_CASE("The junction preserves its union area and rotated EM terminal coordinates", "[rf_copper]") {
    for (Vec2 axis : {Vec2{1, 0}, Vec2{0, 1}, Vec2{0.6, 0.8}}) {
        auto p = primitive(RfKind::Junction);
        p.axis = axis;
        auto input = fixture();
        auto result = preview_rf(input, p, saved);
        CHECK(std::abs(result.area_um2 - (8000 * 2000 + 3000 * 1000)) < 0.01);
        REQUIRE(result.ports.size() == 3);
        CHECK(norm(result.ports[1].centre_um - (p.origin_um + axis * 8000)) == 0);
        const auto tip = p.origin_um + axis * 4000 + Vec2{-axis.y, axis.x} * 4000;
        CHECK(norm(result.ports[2].centre_um - tip) == 0);
        const auto request = cut(result);
        const auto json = export_em3d_cutout(result.board, request);
        CHECK(json.find("\"polygons\":[[[") != std::string::npos);
        CHECK(json.find("\"at\":[16000000,27000000]") != std::string::npos);
        const auto parameters = read_rf_primitive(read_kicad_pcb(result.board), "RF1");
        CHECK(parameters.kind == p.kind);
        CHECK(parameters.width_um == 2000);
        CHECK(preview_rf(input, parameters, saved).board == result.board);
        input.board = result.board;
        auto again = preview_rf(input, parameters, saved);
        CHECK(again.board == result.board);
        CHECK(read_kicad_pcb(again.board).footprints.size() == 2);
        CHECK(again.area_um2 == result.area_um2);
        auto bad = request;
        bad.ports[2].signal.position_um = tip + result.ports[2].outward;
        CHECK_THROWS_WITH(export_em3d_cutout(again.board, bad), "em.port_signal_missing");
        bad = request;
        bad.ports[0].return_conductor.position_um = Vec2{1000, 1000};
        CHECK_THROWS_WITH(export_em3d_cutout(again.board, bad), "em.port_return_missing");
    }
}

TEST_CASE("Blocked ports and incomplete dielectric data leave the source intact", "[rf_copper]") {
    auto p = primitive(RfKind::Junction);
    auto input = fixture(R"((segment (start 20 31.1) (end 22 31.1) (width 0.2) (layer "F.Cu") (net "X")))");
    const auto before = input.board;
    CHECK_THROWS_WITH(preview_rf(input, p, saved), Catch::Matchers::ContainsSubstring("blocks"));
    CHECK(input.board == before);
    p.axis = {0, 1};
    input = fixture(R"((via (at 12 31) (size 0.7) (drill 0.3) (layers "F.Cu" "B.Cu") (net "X")))");
    CHECK_THROWS_WITH(preview_rf(input, p, saved), Catch::Matchers::ContainsSubstring("blocks"));
    p.reference = "P1";
    CHECK_THROWS(preview_rf(fixture(), p, saved));
    for (auto kind : {RfKind::Miter, RfKind::Linear, RfKind::BranchLine, RfKind::Wilkinson})
        CHECK_THROWS(preview_rf(fixture("", "0.3", ""), primitive(kind), saved));
    p = primitive(RfKind::Miter);
    p.reference_layer = "In2.Cu";
    CHECK_THROWS(preview_rf(fixture(), p, saved));
    p = primitive(RfKind::Klopfenstein);
    p.taper_a = 0;
    CHECK_THROWS(preview_rf(fixture(), p, saved));
}

TEST_CASE("The planar library keeps its ports and follows the stackup at 2.4 GHz", "[rf_copper]") {
    for (auto kind : {RfKind::OpenStub, RfKind::Miter, RfKind::Linear, RfKind::Klopfenstein,
                      RfKind::BranchLine, RfKind::EdgeCoupled, RfKind::Wilkinson}) {
        CAPTURE(static_cast<int>(kind));
        auto p = primitive(kind);
        const auto result = preview_rf(fixture(), p, saved);
        const bool coupled = kind == RfKind::BranchLine || kind == RfKind::EdgeCoupled;
        CHECK(result.ports.size() == (coupled ? 4 : kind == RfKind::Wilkinson ? 3 : 2));
        CHECK_FALSE(export_em3d_cutout(result.board, cut(result)).empty());
        CHECK(result.isolation_resistor_ohm == (kind == RfKind::Wilkinson ? 100 : 0));
        if (kind == RfKind::Linear) CHECK(std::abs(result.area_um2 - 12000000) < 0.01);
        if (kind == RfKind::Miter) CHECK(result.area_um2 < 24000000);
        if (kind == RfKind::EdgeCoupled) {
            CHECK(result.ports[2].em.signal.net == "OUT");
            CHECK(result.ports[2].centre_um.y == 31000);
            CHECK(result.ports[1].centre_um.x > 31000);
            CHECK(result.ports[1].centre_um.x < 34000);
        }
        auto changed = fixture();
        changed.board = result.board;
        const auto at = changed.board.find("(thickness 0.3)");
        REQUIRE(at != std::string::npos);
        changed.board.replace(at, 15, "(thickness 0.6)");
        const auto reload = read_rf_primitive(read_kicad_pcb(changed.board), p.reference);
        const auto updated = preview_rf(changed, reload, saved);
        CHECK(read_kicad_pcb(updated.board).footprints.size() == 2);
        if (coupled || kind == RfKind::Wilkinson)
            CHECK(updated.ports[1].centre_um.x > result.ports[1].centre_um.x);
        if (kind == RfKind::Miter || kind == RfKind::Klopfenstein)
            CHECK(updated.area_um2 != result.area_um2);
    }
}

TEST_CASE("KiCad refills RF copper with no violations or opens", "[rf_copper][rf_live]") {
#ifdef _WIN32
    std::size_t n = 0;
    if (getenv_s(&n, nullptr, 0, "KR_TEST_ZONE_REFILL") || n <= 1) SKIP("Set KR_TEST_ZONE_REFILL for KiCad 10.0.9.");
#else
    if (!std::getenv("KR_TEST_ZONE_REFILL")) SKIP("Set KR_TEST_ZONE_REFILL for KiCad 10.0.9.");
#endif
    auto runner = kicad_zone_runner();
    auto check = [&](const std::string& text) {
        const auto live = runner({text, {}, {}}, ZoneCheck::Refill, {});
        detail::JsonValue report;
        std::string error;
        INFO(live.drc_json);
        REQUIRE(detail::StrictJsonParser(live.drc_json).parse(report, error));
        CHECK(report.obj_val.at("kicad_version").str_val.starts_with("10.0.9"));
        CHECK(report.obj_val.at("violations").arr_val.empty());
        CHECK(report.obj_val.at("unconnected_items").arr_val.empty());
        return live.board;
    };
    auto grid_result = stitch_grid(fixture(), spec(), grid(), runner);
    REQUIRE(grid_result.vias.size() == 8);
    CHECK(read_kicad_pcb(check(grid_result.board)).vias.size() == 8);
    const auto fence = fence_tracks(fixture(signal() + keepout), spec(), path(), runner);
    REQUIRE(fence.uncovered.size() == 1);
    REQUIRE(fence.vias.size() == 20);
    CHECK(read_kicad_pcb(check(fence.board)).arcs.size() == 1);
    for (auto kind : {RfKind::Junction, RfKind::OpenStub, RfKind::Miter, RfKind::Linear,
                      RfKind::Klopfenstein, RfKind::EdgeCoupled, RfKind::BranchLine, RfKind::Wilkinson}) {
        CAPTURE(static_cast<int>(kind));
        const auto result = preview_rf(fixture(), primitive(kind), runner);
        const auto reloaded = check(result.board);
        CHECK(read_rf_primitive(read_kicad_pcb(reloaded), "RF1").kind == kind);
        CHECK_FALSE(export_em3d_cutout(reloaded, cut(result)).empty());
    }
}

}  // namespace

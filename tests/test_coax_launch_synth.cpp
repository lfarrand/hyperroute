// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdlib>
#include <limits>
#include <sstream>

#include "kr/board_audit.hpp"
#include "kr/coax_launch_synth.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/zone_refill_preview.hpp"
#include "strict_json.hpp"

namespace {

using namespace kr;
using Kind = CoaxConnector;
constexpr Kind kinds[] = {Kind::SMA_Edge, Kind::RP_SMA_Edge, Kind::SMA_Vertical, Kind::SMP,
                          Kind::UFL, Kind::MHF4, Kind::MMCX};

// Synthetic drawing dimensions. No connector family implies one land pattern.
CoaxLaunchSpec example(Kind kind = Kind::SMA_Edge, int layers = 4) {
    CoaxLaunchSpec s;
    s.plane_depths_um = {180, 1315, 1530};
    if (layers == 2) s.plane_depths_um = {1530};
    if (layers == 6) s.plane_depths_um = {150, 360, 760, 1100, 1530};
    s.er = 3.6;
    s.copper_um = 35;
    s.f_max_hz = 6e9;
    s.board_um = {-12000, -12000, 14000, 12000};
    s.headroom_um = 16000;
    s.bend_space_um = 5000;
    auto& d = s.drawing;
    d.connector = kind;
    d.drawing_id = "Test drawing " + std::to_string(static_cast<int>(kind));
    d.min_board_um = 1500;
    d.max_board_um = 1700;
    d.mated_height_um = 8000;
    d.bend_radius_um = 3500;
    d.max_bulkhead_um = 1500;
    d.access_um = {-5000, -5500, 5000, 5500};
    d.pin = {{}, {1800, 1100}};
    d.shell = {{{0, -2500}, {1600, 1200}}, {{0, 2500}, {1600, 1200}}};
    if (kind == Kind::SMA_Edge || kind == Kind::RP_SMA_Edge) {
        d.setback_um = 1500;
        s.board_um.x0 = -1500;
        s.max_protrusion_um = 4000;
    } else if (kind == Kind::SMA_Vertical || kind == Kind::MMCX) {
        d.pin = {{}, {1700, 1700}, 1000};
        d.shell.clear();
        for (double x : {-2500, 2500})
            for (double y : {-3200, 3200}) d.shell.push_back({{x, y}, {1400, 1400}, 900});
    } else if (kind == Kind::UFL || kind == Kind::MHF4) {
        const double w = kind == Kind::UFL ? 600 : 400;
        d.pin = {{}, {700, w}};
        d.shell = {{{0, -1050}, {650, 550}}, {{0, 1050}, {650, 550}}};
        d.access_um = {-2000, -2100, 2000, 2100};
    }
    return s;
}

// Place the library part at the origin and assign the three symbol pins.
// Keep the emitted custom polygons, plated holes and rule areas intact.
std::string coupon(const CoaxLaunchSpec& s, std::string mod) {
    const auto fp = parse_kicad_sexpr(mod);
    auto pads = fp.find_all("pad");
    for (auto i = pads.rbegin(); i != pads.rend(); ++i) {
        const auto& net = (*i)->atom_at(1) == "1" ? s.signal : s.ground;
        mod.insert((*i)->byte_end - 1, " (net " + quote_kicad_string(net) + ")");
    }
    mod.replace(fp.find("version")->byte_start, fp.find("layer")->byte_start - fp.find("version")->byte_start,
                " (at 0 0) ");
    std::ostringstream layers, stack;
    layers << "(layers (0 \"F.Cu\" signal)";
    stack << "(setup (stackup (layer \"F.Cu\" (type \"copper\") (thickness 0.035))";
    double z = 0;
    for (std::size_t i = 0; i < s.plane_depths_um.size(); ++i) {
        const bool last = i + 1 == s.plane_depths_um.size();
        const auto label = last ? "B.Cu" : "In" + std::to_string(i+1) + ".Cu";
        layers << " (" << (last ? 2 : 4 + 2*i) << " \"" << label << "\" power)";
        stack << " (layer \"dielectric " << i+1 << "\" (type \"core\") (material \"FR4\") (thickness "
              << (s.plane_depths_um[i] - z) / 1000 << ") (epsilon_r " << s.er << ") (loss_tangent 0.01))"
              << " (layer \"" << label << "\" (type \"copper\") (thickness 0.035))";
        z = s.plane_depths_um[i] + s.copper_um;
    }
    return "(kicad_pcb (version 20260206) " + layers.str() + ") " + stack.str() + ")) " + mod + ")";
}

TEST_CASE("Coax launches round-trip the drawing, masks, cutouts and physical EM terminals", "[coax_launch]") {
    for (auto kind : kinds) for (int layers : {2, 4, 6}) {
        CAPTURE(static_cast<int>(kind), layers);
        auto s = example(kind, layers);
        const auto a = CoaxLaunchSynthesizer::synthesize(s);
        const auto b = CoaxLaunchSynthesizer::synthesize(s);
        CHECK(a.kicad_mod == b.kicad_mod);
        CHECK(a.json == b.json);
        CHECK(a.json.find('\r') == std::string::npos);
        CHECK(a.kicad_mod.find('\r') == std::string::npos);
        detail::JsonValue json;
        std::string error;
        REQUIRE(detail::StrictJsonParser(a.json).parse(json, error));
        CHECK_FALSE(json.obj_val.at("em_verified").bool_val);
        CHECK(json.obj_val.at("fence_um").arr_val.size() == a.fence_um.size());
        CHECK(json.obj_val.at("cutout").obj_val.at("ports").arr_val.size() == 2);
        auto fp = parse_kicad_sexpr(a.kicad_mod);
        CHECK(fp.head() == "footprint");
        CHECK(fp.find("version")->number_at(1) == 20260206);
        const auto zones = fp.find_all("zone");
        REQUIRE(zones.size() == a.antipads.size()+1);
        CHECK(zones[0]->find("layer")->atom_at(1) == "F.Cu");
        for (std::size_t i = 1; i < zones.size(); ++i) {
            CHECK(zones[i]->find("layer")->atom_at(1) == a.antipads[i-1].layer);
            CHECK(zones[i]->find("keepout")->find("copperpour")->atom_at(1) == "not_allowed");
        }
        const auto pcb = coupon(s, a.kicad_mod);
        const auto parsed = read_kicad_pcb(pcb);
        CHECK(parsed.serialize() == pcb);
        REQUIRE(parsed.footprints.size() == 1);
        const auto& pads = parsed.footprints.front().pads;
        const auto holes = s.drawing.pin.drill_um ? 5u : 0u;
        REQUIRE(pads.size() == 3 + holes + a.fence_um.size());
        CHECK(fp.find_all("fp_rect").size() == (holes ? 1u : 7u));
        for (std::size_t i = 0; i < a.fence_um.size(); ++i) {
            const auto& v = pads[3 + holes + i];
            CHECK(v.net_name == s.ground);
            CHECK(norm(v.position_um - a.fence_um[i]) < kZeroGap);
            CHECK(v.drill_um == s.via_drill_um);
        }
        REQUIRE(a.cutout.ports.size() == 2);
        auto package = export_em3d_cutout(pcb, a.cutout);
        CHECK(package == export_em3d_cutout(pcb, b.cutout));
        CHECK(package.find("\"name\":\"coax\"") != std::string::npos);
        CHECK(package.find("\"name\":\"line\"") != std::string::npos);
    }
}

TEST_CASE("Coax taper ends at the forward-solved 50 ohm slot on the actual stack", "[coax_launch]") {
    auto s = example();
    auto a = CoaxLaunchSynthesizer::synthesize(s);
    ImpedanceLayerGeometry g;
    g.topology = ImpedanceTopology::CoplanarWaveguideGround;
    g.dielectric_h1_um = s.plane_depths_um.front();
    g.dielectric_er1 = s.er;
    g.copper_thickness_um = s.copper_um;
    g.coplanar_gap_um = a.gap_um;
    auto z = solve_impedance(g, a.width_um);
    REQUIRE(z.ok);
    CHECK(std::abs(z.z0_ohm - 50) < 0.01);
    CHECK(z.z0_ohm == a.z0_ohm);
    REQUIRE(a.taper.size() == 33);
    CHECK(a.taper.front().width_um == s.drawing.pin.size_um.y);
    CHECK(a.taper.back().width_um == a.width_um);
    CHECK(a.taper.back().gap_um == a.gap_um);
    for (std::size_t i = 1; i < a.taper.size(); ++i) {
        CHECK(a.taper[i].x_um > a.taper[i-1].x_um);
        CHECK(a.taper[i].width_um < a.taper[i-1].width_um);
        CHECK(a.taper[i].gap_um <= a.taper[i-1].gap_um);
    }
    CHECK(a.taper[0].width_um - a.taper[1].width_um < a.taper[15].width_um - a.taper[16].width_um);
    s.copper_um = 18;
    CHECK(CoaxLaunchSynthesizer::synthesize(s).width_um != a.width_um);
    s.er = 4.4;
    CHECK(CoaxLaunchSynthesizer::synthesize(s).width_um != a.width_um);
    s.plane_depths_um[0] = 360;
    CHECK(CoaxLaunchSynthesizer::synthesize(s).gap_um != a.gap_um);
}

TEST_CASE("Pad relief removes excess capacitance but preserves deeper returns", "[coax_launch]") {
    for (int layers : {4, 6}) {
        auto s = example(Kind::SMA_Edge, layers);
        auto a = CoaxLaunchSynthesizer::synthesize(s);
        REQUIRE_FALSE(a.antipads.empty());
        CHECK(a.antipads.size() < s.plane_depths_um.size());
        CHECK(a.antipads.front().layer == "In1.Cu");
        CHECK(a.pad_after_pf > 0);
        CHECK(a.pad_after_pf < a.pad_before_pf);
        const auto target = a.pad_before_pf * a.width_um / s.drawing.pin.size_um.y;
        CHECK(std::abs(a.pad_after_pf - target) < 0.1 * a.pad_before_pf);
        CHECK(a.return_web_um >= s.clearance_um + s.registration_um);
        for (const auto& opening : a.antipads) {
            CHECK(opening.cutout_um.contains({0, 0}));
            for (auto v : a.fence_um)
                CHECK_FALSE(opening.cutout_um.inflated(s.via_diameter_um / 2).contains(v));
        }
    }
    auto vertical = CoaxLaunchSynthesizer::synthesize(example(Kind::SMA_Vertical, 6));
    REQUIRE(vertical.antipads.size() == 5);
    CHECK(vertical.antipads.back().layer == "B.Cu");
    CHECK(vertical.antipads.front().cutout_um.y1 > vertical.antipads.back().cutout_um.y1);
    auto narrow = CoaxLaunchSynthesizer::synthesize(example(Kind::MHF4, 2));
    CHECK(narrow.antipads.empty());
    CHECK(narrow.pad_after_pf == narrow.pad_before_pf);
}

TEST_CASE("Fence intervals follow guided wavelength, including the rear of a snap launch", "[coax_launch]") {
    for (auto kind : {Kind::SMA_Edge, Kind::UFL}) {
        auto s = example(kind);
        std::size_t previous = 0;
        for (double f : {6e9, 18e9, 40e9}) {
            s.f_max_hz = f;
            if (f > 18e9) {
                s.via_drill_um = 140;
                s.via_diameter_um = 340;
                s.min_annulus_um = 75;
                s.hole_gap_um = 180;
            }
            auto a = CoaxLaunchSynthesizer::synthesize(s);
            CHECK(a.fence_um.size() > previous);
            previous = a.fence_um.size();
            const double limit = 299792458e6 / (10 * f * std::sqrt(a.effective_er));
            CHECK(a.max_pitch_um <= limit);
            for (std::size_t i = 1; i < a.fence_um.size(); ++i) {
                auto p = a.fence_um[i-1], q = a.fence_um[i];
                if (kind == Kind::SMA_Edge && p.y < 0 && q.y > 0) continue;
                CHECK(norm(p-q) <= limit);
                CHECK(norm(p-q) >= s.via_drill_um + s.hole_gap_um);
            }
        }
    }
}

TEST_CASE("Reject obstructed connector access and copper beyond the board", "[coax_launch]") {
    auto s = example();
    SECTION("protrusion") { s.max_protrusion_um = 3400; }
    SECTION("wrong setback") { s.board_um.x0 = -1700; }
    SECTION("board thickness") { s.drawing.max_board_um = 1400; }
    SECTION("bulkhead") { s.bulkhead_um = 2000; }
    SECTION("installed height") { s.headroom_um = 7000; }
    SECTION("bend") { s.bend_space_um = 3000; }
    SECTION("wrench") { s.keepouts_um.push_back({-4000, -1000, -3000, 1000}); }
    SECTION("fence") { s.board_um.y1 = 3000; }
    SECTION("line") {
        s = example(Kind::UFL);
        s.keepouts_um.push_back({3200, -200, 3600, 200});
    }
    REQUIRE_THROWS_AS(CoaxLaunchSynthesizer::synthesize(s), std::invalid_argument);
}

TEST_CASE("Reject fabrication, registration and return path failures", "[coax_launch]") {
    auto s = example();
    SECTION("missing drawing") { s.drawing.drawing_id.clear(); }
    SECTION("lost tab") { s.drawing.shell.pop_back(); }
    SECTION("wrong contact") { s.drawing.connector = Kind::SMA_Vertical; }
    SECTION("shorted nets") { s.ground = s.signal; }
    SECTION("mask bridge") { s.mask_margin_um = 800; }
    SECTION("out of tolerance") { s.registration_um = 45; }
    SECTION("unsolvable") { s.copper_um = 50; }
    SECTION("fence too dense") { s.f_max_hz = 40e9; }
    SECTION("overlapping plies") { s.plane_depths_um[1] = 200; }
    SECTION("missing stack") { s.plane_depths_um.clear(); }
    SECTION("nonfinite") { s.er = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("invalid frequency") { s.f_max_hz = 0; }
    SECTION("nonpositive") { s.clearance_um = 0; }
    SECTION("negative") { s.mask_margin_um = -1; }
    SECTION("unknown connector") { s.drawing.connector = static_cast<Kind>(99); }
    SECTION("backdrilled surface mount") { s.backdrill_um = 400; }
    SECTION("taper too short") { s.taper_length_um = 50; }
    REQUIRE_THROWS_AS(CoaxLaunchSynthesizer::synthesize(s), std::invalid_argument);
}

TEST_CASE("A quarter-wave vertical pin stub requires explicit removal", "[coax_launch]") {
    auto s = example(Kind::SMA_Vertical);
    s.f_max_hz = 26e9;
    REQUIRE_THROWS_WITH(CoaxLaunchSynthesizer::synthesize(s), "coax.stub_resonance");
    s.backdrill_um = 700;
    auto a = CoaxLaunchSynthesizer::synthesize(s);
    CHECK(a.stub_resonance_hz > s.f_max_hz);
    CHECK(a.json.find("\"backdrill_um\":700") != std::string::npos);
}

TEST_CASE("Post-refill audit follows placed bonds and catches a split between ports", "[coax_launch]") {
    const auto s = example(Kind::MHF4, 2);
    const auto a = CoaxLaunchSynthesizer::synthesize(s);
    auto board = coupon(s, a.kicad_mod);
    board.replace(board.find("(at 0 0)"), 8, "(at 10 10)");
    board.insert(board.size() - 1, R"((zone (net "GND") (layer "B.Cu")
        (polygon (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20)))
        (filled_polygon (layer "B.Cu") (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20)))))");
    auto pcb = read_kicad_pcb(board);
    auto cut = CoaxLaunchSynthesizer::audit_returns(s, pcb);
    CHECK(cut.ports.front().signal.position_um->x == 10000);
    CHECK(cut.box_um->x1 == a.cutout.box_um->x1 + 10000);
    CHECK_FALSE(export_em3d_cutout(board, cut).empty());
    SECTION("wrong stack") {
        pcb.stackup.dielectrics.front().thickness_um = 120;
        REQUIRE_THROWS_WITH(CoaxLaunchSynthesizer::audit_returns(s, pcb), "coax.stack_changed");
    }
    SECTION("lost plated bond") {
        pcb.footprints.front().pads.pop_back();
        REQUIRE_THROWS_WITH(CoaxLaunchSynthesizer::audit_returns(s, pcb), "coax.missing_bond");
    }
    SECTION("lost rail") {
        pcb.footprints.front().pads.at(2).net_name.clear();
        REQUIRE_THROWS_WITH(CoaxLaunchSynthesizer::audit_returns(s, pcb), "coax.rail");
    }
    SECTION("split") {
        auto& pts = pcb.zones.back().filled_polygons.front().pts_um;
        pts.insert(pts.begin() + 1, {{12900, 0}, {12900, 10100}, {13000, 10100}, {13000, 0}});
        REQUIRE_THROWS_WITH(CoaxLaunchSynthesizer::audit_returns(s, pcb), "coax.plane_return");
    }
    SECTION("island") {
        pcb.zones.back().filled_polygons.front().is_island = true;
        REQUIRE_THROWS_WITH(CoaxLaunchSynthesizer::audit_returns(s, pcb), "coax.plane_return");
    }
}

TEST_CASE("KiCad refills the launch, checks DRC and preserves the two export terminals", "[coax_launch][rf_live]") {
#ifdef _WIN32
    std::size_t n = 0;
    if (getenv_s(&n, nullptr, 0, "KR_TEST_ZONE_REFILL") || n <= 1) SKIP("Set KR_TEST_ZONE_REFILL for KiCad 10.0.9.");
#else
    if (!std::getenv("KR_TEST_ZONE_REFILL")) SKIP("Set KR_TEST_ZONE_REFILL for KiCad 10.0.9.");
#endif
    const auto runner = kicad_zone_runner();
    for (auto kind : kinds) for (int layers : {2, 4, 6}) {
        CAPTURE(static_cast<int>(kind), layers);
        auto s = example(kind, layers);
        if (kind == Kind::SMA_Edge) s.f_max_hz = 18e9;
        auto pcb = coupon(s, CoaxLaunchSynthesizer::synthesize(s).kicad_mod);
        pcb.pop_back();
        const auto left = std::to_string(s.board_um.x0 / 1000);
        pcb += "(gr_rect (start " + left + " -12) (end 14 12) (stroke (width 0.05) (type solid))"
               " (fill no) (layer \"Edge.Cuts\"))";
        for (int i = 1; i < layers; ++i) {
            auto layer = i == layers - 1 ? "B.Cu" : "In" + std::to_string(i) + ".Cu";
            pcb += "(zone (net \"GND\") (layer \"" + layer + "\") (hatch edge 0.5)"
                   " (connect_pads yes (clearance 0.2)) (min_thickness 0.1)"
                   " (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))"
                   " (polygon (pts (xy " + left + " -12) (xy 14 -12) (xy 14 12) (xy " + left + " 12))))";
        }
        const auto live = runner({pcb + ")", {}, {}}, ZoneCheck::Refill, {});
        detail::JsonValue report;
        std::string error;
        INFO(live.drc_json);
        REQUIRE(detail::StrictJsonParser(live.drc_json).parse(report, error));
        CHECK(report.obj_val.at("kicad_version").str_val.starts_with("10.0.9"));
        CHECK(report.obj_val.at("violations").arr_val.empty());
        CHECK(report.obj_val.at("unconnected_items").arr_val.empty());
        const auto cutout = CoaxLaunchSynthesizer::audit_returns(s, read_kicad_pcb(live.board));
        CHECK_FALSE(export_em3d_cutout(live.board, cutout).empty());
    }
}

}  // namespace

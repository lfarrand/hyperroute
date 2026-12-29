// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pcb_antenna_synth.hpp"

#include "kr/zone_refill_preview.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace {
using namespace kr;
using Synth = PcbAntennaSynthesizer;
using K = PcbAntennaKind;
using Match = AntennaMatchLayout;

constexpr K kinds[] = {K::Ifa, K::Mifa, K::Pifa, K::Monopole, K::MeanderedMonopole, K::Dipole,
    K::Slot, K::DifferentialLoop, K::BranchedIfa, K::CoupledMonopole, K::Disc, K::Bowtie, K::Vivaldi};

PcbAntennaSpec example(K kind, int thickness = 1600000) {
    PcbAntennaSpec p;
    p.kind = kind;
    p.dk = 4.3;
    p.board_nm = thickness;
    p.layers = thickness == 1600000 ? 2 : 4;
    p.loss_tangent = 0.018;
    p.mask_nm = 18000;
    p.mask_dk = 3.5;
    if (kind == K::BranchedIfa || kind == K::CoupledMonopole) {
        p.bands.push_back({5150000000, 5850000000});
        p.bands.push_back({5925000000, 7125000000});
    }
    if (kind == K::Disc || kind == K::Bowtie || kind == K::Vivaldi)
        p.bands = {{3100000000, 10600000000}};
    if (thickness == 800000) p.match = Match::Pi0201;
    if (thickness == 1000000) {
        p.match = Match::T0402;
        p.open_mask = true;
    }
    return p;
}

TEST_CASE("Antenna footprints regenerate on three stacks and hand both terminals to EM", "[antenna_synth]") {
    for (auto k : kinds) for (int height : {1600000, 800000, 1000000}) {
        CAPTURE(static_cast<int>(k), height);
        const auto p = example(k, height);
        const auto a = Synth::synthesize(p);
        CHECK(Synth::parameters(a.kicad_mod) == p);
        Synth::verify(a.kicad_mod);
        Synth::verify(a.coupon);
        const auto again = Synth::synthesize(p);
        CHECK(a.coupon == again.coupon);
        CHECK(a.kicad_mod == again.kicad_mod);
        CHECK(a.kicad_mod.find(PcbAntenna::verification) != std::string::npos);
        const auto mod = parse_kicad_sexpr(a.kicad_mod);
        const auto zones = mod.find_all("zone");
        CHECK(zones.size() == static_cast<std::size_t>(p.layers - (k == K::Pifa) +
                                                      (k == K::Slot || k == K::DifferentialLoop)));
        for (const auto* zone : zones) {
            REQUIRE(zone->find("polygon"));
            const auto* rules = zone->find("keepout");
            REQUIRE(rules);
            for (auto name : {"tracks", "vias", "copperpour"})
                CHECK(rules->find(name)->atom_at(1) == "not_allowed");
        }
        const bool differential = k == K::Dipole || k == K::Bowtie || k == K::Vivaldi || k == K::DifferentialLoop;
        int holes = 0, lands = 0;
        for (const auto* pad : mod.find_all("pad")) {
            holes += pad->find("drill") != nullptr;
            lands += pad->atom_at(3) == "rect";
        }
        CHECK(holes == (differential ? 0 : 4));
        CHECK((a.input_width_nm == 0) == differential);
        CHECK(lands == 6);
        REQUIRE(a.cutout.ports.size() == 1);
        const auto& port = a.cutout.ports.front();
        CHECK(port.return_conductor.net == (differential ? "ANT_N" : "GND"));
        CHECK(port.return_conductor.position_um->x == -2500);
        const auto json = export_em3d_cutout(a.coupon, a.cutout);
        CHECK(json.find("\"schema\":\"kr.em3d.cutout\"") != std::string::npos);
        CHECK(json == export_em3d_cutout(again.coupon, again.cutout));
    }
}

TEST_CASE("Sub-GHz monopoles and inverted Fs keep the stock length separate from trim", "[antenna_synth]") {
    for (auto kind : {K::Monopole, K::MeanderedMonopole, K::Ifa, K::Mifa, K::DifferentialLoop}) {
        std::int64_t previous = 200000000;
        for (int mhz : {433, 868, 915}) {
            auto p = example(kind);
            p.bands = {{mhz * 1000000LL - 1000000, mhz * 1000000LL + 1000000}};
            const auto stock = Synth::synthesize(p);
            CHECK(stock.screens[0].quarter_wave_nm < previous);
            previous = stock.screens[0].quarter_wave_nm;
            CHECK(std::abs(previous * std::sqrt(stock.effective_dk) * 4 * mhz - 299792458000.0) < 4000);
            if (kind == K::DifferentialLoop) continue;
            p.tab_nm = mhz == 868 ? 9000000 : 1000000;
            const auto trim = Synth::synthesize(p);
            CHECK(Synth::parameters(trim.kicad_mod).tab_nm == p.tab_nm);
            CHECK(trim.screens[0].quarter_wave_nm == previous);
            auto tip = [kind](const PcbAntenna& a) {
                const auto mod = parse_kicad_sexpr(a.kicad_mod);
                const auto* pts = mod.find("pad")->find("primitives")->find_all("gr_poly").back()->find("pts");
                return kind == K::Monopole ? -pts->items.at(1).number_at(2) : pts->items.at(2).number_at(1);
            };
            CHECK(std::llround((tip(trim) - tip(stock)) * 1000000) == p.tab_nm);
        }
    }
}

TEST_CASE("Antenna stack and coating change electrical length and mask openings", "[antenna_synth]") {
    auto p = example(K::Ifa);
    p.mask_nm = 0;
    const auto bare = Synth::synthesize(p);
    CHECK(bare.effective_dk > 1);
    CHECK(bare.effective_dk < p.dk);
    p.mask_nm = 18000;
    const auto coated = Synth::synthesize(p);
    CHECK(coated.effective_dk > bare.effective_dk);
    CHECK(coated.screens[0].quarter_wave_nm < bare.screens[0].quarter_wave_nm);
    p.open_mask = true;
    const auto opened = Synth::synthesize(p);
    CHECK(opened.effective_dk == bare.effective_dk);
    CHECK(opened.kicad_mod.find("(layers \"F.Cu\" \"F.Mask\")") != std::string::npos);
    p.board_nm = 800000;
    const auto thinner = Synth::synthesize(p);
    CHECK(thinner.effective_dk > opened.effective_dk);
    p.copper_nm *= 2;
    CHECK(thinner.input_width_nm < opened.input_width_nm);
    CHECK(Synth::synthesize(p).effective_dk != thinner.effective_dk);
    p.feed_short_pitch_nm = 2500001;
    p.tab_nm = 1;
    const auto grid = Synth::synthesize(p);
    CHECK(grid.kicad_mod.find("(at -2.500001 0.000000)") != std::string::npos);
    CHECK(export_em3d_cutout(grid.coupon, grid.cutout).find("[-2500001,0]") != std::string::npos);
}

TEST_CASE("Small-antenna screening uses free-space ka and the entire requested box", "[antenna_synth]") {
    auto p = example(K::MeanderedMonopole);
    p.bands = {{430000000, 436000000}};
    p.box_depth_nm = p.box_width_nm = 10000000;
    const auto tiny = Synth::synthesize(p);
    const auto& b = tiny.screens.front();
    CHECK(b.ka > 0.064);
    CHECK(b.ka < 0.065);
    CHECK(b.chu_q_min > 3600);
    CHECK(b.bandwidth_warning);
    REQUIRE(tiny.warnings.size() == 2);
    CHECK(tiny.warnings[1].find("Chu-Harrington") != std::string::npos);
    p.box_depth_nm = p.box_width_nm = 200000000;
    const auto larger = Synth::synthesize(p);
    CHECK(larger.warnings.empty());
    CHECK(larger.screens[0].quarter_wave_nm == b.quarter_wave_nm);
}

TEST_CASE("Dual and tri-band radiators retain independent modes and matching lands", "[antenna_synth]") {
    for (auto kind : {K::BranchedIfa, K::CoupledMonopole}) {
        auto p = example(kind);
        p.match = Match::T0201;
        const auto tri = Synth::synthesize(p);
        REQUIRE(tri.screens.size() == 3);
        CHECK(tri.screens[0].quarter_wave_nm > tri.screens[1].quarter_wave_nm);
        CHECK(tri.screens[1].quarter_wave_nm > tri.screens[2].quarter_wave_nm);
        p.bands.pop_back();
        const auto dual = Synth::synthesize(p);
        CHECK(dual.screens.size() == 2);
        CHECK(Synth::parameters(dual.kicad_mod) == p);
        CHECK(dual.kicad_mod.find("(pad \"M\" smd rect") != std::string::npos);
        CHECK(dual.kicad_mod.size() < tri.kicad_mod.size());
        p.bands.pop_back();
        CHECK_THROWS_AS(Synth::synthesize(p), std::invalid_argument);
    }
}

TEST_CASE("Antenna synthesis fails closed on incomplete physics and impossible geometry", "[antenna_synth]") {
    auto bad = [](auto edit) {
        auto p = example(K::Ifa);
        edit(p);
        CHECK_THROWS_AS(Synth::synthesize(p), std::invalid_argument);
    };
    bad([](auto& p) { p.dk = 0; });
    bad([](auto& p) { p.dk = std::numeric_limits<double>::quiet_NaN(); });
    bad([](auto& p) { p.board_nm = 0; });
    bad([](auto& p) { p.board_nm = 120000; });
    bad([](auto& p) { p.mask_dk = 0; });
    bad([](auto& p) { p.trace_nm = 199999; });
    bad([](auto& p) { p.bands.clear(); });
    bad([](auto& p) { p.bands[0].low_hz = p.bands[0].high_hz; });
    bad([](auto& p) { p.bands = {{9000000000, 10000000000}}; p.feed_short_pitch_nm = 8000000; });
    bad([](auto& p) { p.kind = K::Pifa; p.bands = {{430000000, 435000000}}; });
    bad([](auto& p) { p.kind = K::Disc; p.tab_nm = 1; });
    bad([](auto& p) { p.box_width_nm = 5000000; });
    bad([](auto& p) { p.match = Match::Pi0201; p.spacing_nm = 400000; });
    bad([](auto& p) { p.kind = static_cast<K>(999); });
    CHECK_THROWS_AS(Synth::parameters("(footprint \"missing\")"), std::invalid_argument);
    CHECK_THROWS_AS(Synth::parameters("(board)"), std::invalid_argument);
}

TEST_CASE("Antenna reload detects removed shorts, slot fills and edited balanced arms", "[antenna_synth]") {
    auto mutate = [](K kind, std::string before, std::string after) {
        auto text = Synth::synthesize(example(kind)).kicad_mod;
        const auto at = text.find(before);
        REQUIRE(at != std::string::npos);
        text.replace(at, before.size(), after);
        CHECK_THROWS_AS(Synth::verify(text), std::invalid_argument);
    };
    auto bridged = Synth::synthesize(example(K::Slot)).coupon;
    bridged.insert(bridged.rfind(')'), R"((zone (layer "F.Cu") (filled_polygon
        (pts (xy -3 -1) (xy 1 -1) (xy 1 -2) (xy -3 -2)))))");
    CHECK_THROWS_AS(Synth::verify(bridged), std::invalid_argument);
    mutate(K::Ifa, "(net_tie_pad_groups \"1,2\")", "");
    mutate(K::Mifa, "(drill 0.3)", "(drill 0.1)");
    mutate(K::Slot, "(copperpour not_allowed)", "(copperpour allowed)");
    mutate(K::Slot, "(polygon", "(filled_polygon");
    mutate(K::Dipole, "(at -2.500000 0.000000)", "(at 2.500000 0.000000)");
    mutate(K::Dipole, "500000 250000 ", "100 250000 ");
    mutate(K::Dipole, "2483500000\"", "2483500000 garbage\"");
    mutate(K::Ifa, "(property \"Value\"", "(property \"kr_antenna_primitive\"");
}

TEST_CASE("KiCad refills antenna coupons without violations or opens", "[antenna_synth][antenna_live]") {
#ifdef _WIN32
    std::size_t n = 0;
    if (getenv_s(&n, nullptr, 0, "KR_TEST_ZONE_REFILL") || n <= 1) SKIP("Set KR_TEST_ZONE_REFILL for KiCad.");
#else
    if (!std::getenv("KR_TEST_ZONE_REFILL")) SKIP("Set KR_TEST_ZONE_REFILL for KiCad.");
#endif
    auto runner = kicad_zone_runner();
    auto check = [&](const PcbAntennaSpec& p) {
        CAPTURE(static_cast<int>(p.kind), p.board_nm, p.bands[0].low_hz);
        const auto a = Synth::synthesize(p);
        const auto result = runner({a.coupon, {}, {}}, ZoneCheck::Refill, {});
        detail::JsonValue report;
        std::string error;
        INFO(result.drc_json);
        REQUIRE(detail::StrictJsonParser(result.drc_json).parse(report, error));
        CHECK(report.obj_val.at("kicad_version").str_val.starts_with("10.0.9"));
        CHECK(report.obj_val.at("violations").arr_val.empty());
        CHECK(report.obj_val.at("unconnected_items").arr_val.empty());
        const auto root = parse_kicad_sexpr(result.board);
        const auto* fp = root.find("footprint");
        REQUIRE(fp);
        CHECK(Synth::parameters(result.board.substr(fp->byte_start, fp->byte_end - fp->byte_start)) == p);
        Synth::verify(result.board);
        CHECK_FALSE(export_em3d_cutout(result.board, a.cutout).empty());
    };
    for (auto k : kinds)
        for (int height : {1600000, 800000, 1000000}) check(example(k, height));
    for (auto k : {K::Ifa, K::Mifa, K::Monopole, K::MeanderedMonopole, K::DifferentialLoop}) {
        auto p = example(k);
        p.mask_nm = 0;
        for (int mhz : {433, 868, 915}) {
            p.bands = {{mhz * 1000000LL - 1000000, mhz * 1000000LL + 1000000}};
            check(p);
        }
    }
    for (auto k : {K::BranchedIfa, K::CoupledMonopole}) {
        auto p = example(k);
        p.bands.pop_back();
        p.match = Match::T0201;
        check(p);
    }
}
}  // namespace

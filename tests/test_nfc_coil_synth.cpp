// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/nfc_coil_synth.hpp"
#include "kr/sexpr.hpp"
#include "kr/spice_sim.hpp"
#include "kr/zone_refill_preview.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <limits>
#include <numbers>

namespace {
using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
constexpr double f0 = NfcCoilSynthesizer::frequency_hz;
constexpr double omega = 2*std::numbers::pi*f0;

NfcCoilResult solve(const NfcCoilSpec& s = {}) {
    return NfcCoilSynthesizer::synthesize(s);
}

detail::JsonValue parse(const std::string& text) {
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(root, error));
    return root;
}

NfcPoint point(const SNode& line, const char* name, NfcPoint offset = {}) {
    const auto& p = *line.find(name);
    return {offset.x_nm + std::llround(p.number_at(1)*1e6), offset.y_nm + std::llround(p.number_at(2)*1e6)};
}

TEST_CASE("NFC winding paths survive footprint readback to the nanometre", "[nfc_coil]") {
    for (auto shape : {NfcShape::Rectangle, NfcShape::RoundedRectangle, NfcShape::Circle}) {
        for (bool stacked : {false, true}) {
            NfcCoilSpec s;
            auto& g = s.winding;
            g.shape = shape;
            g.stacked = stacked;
            g.turns = stacked ? 2 : 4;
            g.trace_nm += 2;
            g.gap_nm += 1;
            if (shape != NfcShape::Circle) g.height_nm -= 3200000;
            const auto a = solve(s), repeat = solve(s);
            CHECK(a.json == repeat.json);
            CHECK(a.kicad_mod == repeat.kicad_mod);
            CHECK(a.spice_deck == repeat.spice_deck);
            CHECK(a.front.back() == a.back.back());
            if (stacked) {
                REQUIRE(a.front.size() == a.back.size());
                for (std::size_t i = 0; i < a.front.size(); ++i) {
                    CHECK(a.back[i].x_nm == -a.front[i].x_nm);
                    CHECK(a.back[i].y_nm == a.front[i].y_nm);
                }
            } else {
                CHECK(a.back.size() == 2);
            }
            CHECK(a.discrepancy_pct < 12);
            CHECK(a.circular_h.has_value() == (shape == NfcShape::Circle && !stacked));
            if (a.circular_h) CHECK(*a.circular_h == Approx(a.greenhouse_h).epsilon(0.15));
            CHECK(a.bare.l_h == a.greenhouse_h);
            CHECK(a.bare.r_ac_ohm > a.r_dc_ohm);
            CHECK(a.r_dc_ohm > 0);
            CHECK(a.interturn_f > 0);
            CHECK(a.substrate_f > 0);
            CHECK(a.bare.cp_f == Approx(a.interturn_f + a.substrate_f));
            CHECK(a.srf_hz > 3*f0);
            const auto fp = parse_sexpr(a.kicad_mod);
            REQUIRE(fp.head() == "footprint");
            CHECK(fp.find("net_tie_pad_groups")->atom_at(1) == "1,2");
            CHECK(fp.find("zone")->find("keepout")->find("copperpour")->atom_at(1) == "not_allowed");
            const auto pads = fp.find_all("pad");
            REQUIRE(pads.size() == 4);
            CHECK(pads[2]->atom_at(1) == "2");
            CHECK(point(*pads[2], "at") == a.back.front());
            CHECK(point(*pads[3], "at") == a.front.back());
            CHECK(pads[3]->find("drill")->number_at(1) == Approx(0.3));
            for (std::size_t n : {0, 1}) {
                const auto& path = n ? a.back : a.front;
                const auto& pad = *pads[n];
                CHECK(pad.find("layers")->atom_at(1) == (n ? "B.Cu" : "F.Cu"));
                const auto origin = point(pad, "at");
                CHECK(origin == path.front());
                const auto lines = pad.find("primitives")->find_all("gr_line");
                REQUIRE(lines.size()+1 == path.size());
                for (std::size_t i = 0; i < lines.size(); ++i) {
                    CHECK(point(*lines[i], "start", origin) == path[i]);
                    CHECK(point(*lines[i], "end", origin) == path[i+1]);
                    CHECK(std::llround(lines[i]->find("width")->number_at(1)*1e6) == g.trace_nm);
                    CHECK(path[i] != path[i+1]);
                }
            }
        }
    }
}

TEST_CASE("NFC narrow pitch leaves the feed outside the copper keepout", "[nfc_coil]") {
    NfcCoilSpec s;
    s.winding.trace_nm = 150000;
    s.winding.gap_nm = 150000;
    s.target_q = 12;
    const auto a = solve(s);
    const auto fp = parse_sexpr(a.kicad_mod);
    const auto* pts = fp.find("zone")->find("polygon")->find("pts");
    const auto top = point(*pts, "xy").y_nm;
    CHECK(a.front.front().y_nm + s.winding.trace_nm/2 < top);
    CHECK(a.back.front().y_nm + s.winding.trace_nm/2 < top);
}

TEST_CASE("NFC isolated extraction fixtures bound the signed segment sum", "[nfc_coil]") {
    // Item 562, 300 um square cells, 35 um plies, one-cell via. The reference
    // windings are three cells wide. See the mesh details in the architecture.
    const NfcExtraction refs[]{{682.787424e-9, 0.28202816, f0}, {574.491306e-9, 0.25166552, f0},
                               {578.025274e-9, 0.27640516, f0}};
    for (int i = 0; i < 3; ++i) {
        NfcCoilSpec s;
        auto& g = s.winding;
        g.width_nm = 38100000;
        g.height_nm = i == 1 ? 30300000 : g.width_nm;
        g.shape = i == 2 ? NfcShape::Circle : NfcShape::Rectangle;
        g.trace_nm = 900000;
        g.gap_nm = 542306;
        g.layer_spacing_nm = 175000;
        g.turns = 3;
        s.peec = refs[i];
        const auto a = solve(s);
        CHECK(a.greenhouse_h == Approx(refs[i].l_h).margin(0.05*refs[i].l_h));
        CHECK(a.wheeler_h == Approx(refs[i].l_h).margin(0.10*refs[i].l_h));
        CHECK(std::abs(parse(a.json).obj_val.at("peec_delta_pct").num_val) < 5);
        s.peec->l_h *= 1.2;
        CHECK_THROWS_WITH(solve(s), ContainsSubstring("5%"));
        s.peec->frequency_hz = 1e6;
        CHECK_THROWS_WITH(solve(s), ContainsSubstring("extraction"));
    }
}

TEST_CASE("NFC SPICE verifies the matched input, loaded bandwidth and capacitor stress", "[nfc_coil]") {
    for (auto mode : {NfcMode::Iso14443A, NfcMode::Iso14443B, NfcMode::Iso15693, NfcMode::NfcF}) {
        for (auto drive : {NfcDrive::Differential, NfcDrive::SingleEnded}) {
            NfcCoilSpec s;
            s.mode = mode;
            s.drive = drive;
            s.target_ohm = s.driver_ohm = drive == NfcDrive::Differential ? 20 : 35;
            const auto a = solve(s);
            const auto& t = a.tank;
            CHECK(t.legs == (drive == NfcDrive::Differential ? 2 : 1));
            CHECK(1/(2*std::numbers::pi*std::sqrt(t.l_emc_h*t.c_emc_f)) == Approx(s.pole_hz));
            CHECK(t.r_q_ohm > 0);
            CHECK(t.sideband_loss_db < s.max_sideband_loss_db);
            CHECK(t.loaded_q == Approx(t.target_q).margin(0.001));
            const auto bom = parse(a.json).obj_val.at("bom").obj_val;
            CHECK(bom.at("per_leg").obj_val.at("r_q_ohm").num_val == Approx(t.r_q_ohm));
            CHECK(bom.at("c_p_match_f").num_val == Approx(t.c_p_match_f));

            const auto ac = simulate_spice(a.spice_deck);
            REQUIRE(ac.passed);
            REQUIRE(ac.probes.size() == 5);
            REQUIRE(ac.axis.at(1000) == Approx(f0));
            const auto v = ac.probes[1].samples.at(1000);
            const auto zin = s.driver_ohm*v/(s.drive_rms_v-v);
            CHECK(zin.real() == Approx(s.target_ohm));
            CHECK(std::abs(zin.imag()) < 1e-7);
            const auto filter = ac.probes[2].samples.at(1000), tank = ac.probes[3].samples.at(1000);
            CHECK(std::abs(tank) <= t.max_cap_rms_v*1.000001);
            CHECK(omega*t.c_s_f*std::abs(filter-tank)/t.legs <= t.max_cap_rms_a*1.000001);
            CHECK(std::abs(ac.probes[4].samples.at(1000)) == Approx(t.receiver_rms_v));
            const auto& current = ac.probes[0].samples;
            const auto peak = std::max_element(current.begin(), current.end(),
                [](auto x, auto y) { return std::norm(x) < std::norm(y); });
            const auto index = static_cast<std::size_t>(peak-current.begin());
            CHECK(ac.axis.at(index) == Approx(f0).margin(2000));
            CHECK(t.peak_hz == Approx(ac.axis.at(index)).margin(1100));
            std::size_t lo = index, hi = index;
            while (lo && std::norm(current[lo]) > std::norm(*peak)/2) --lo;
            while (hi+1 < current.size() && std::norm(current[hi]) > std::norm(*peak)/2) ++hi;
            const double width = ac.axis[hi]-ac.axis[lo];
            CHECK(width == Approx(t.bandwidth_hz).margin(4000));
            CHECK(f0/width == Approx(t.target_q).epsilon(0.01));
        }
    }
}

TEST_CASE("NFC measured external coil, SRF margin and damping limits", "[nfc_coil]") {
    NfcCoilSpec s;
    s.external = NfcCoil{1.52e-6, 2, 5e-12};
    const auto a = solve(s);
    CHECK(a.kicad_mod.empty());
    CHECK(a.tank.ideal_total_f*1e12 == Approx(90.63).margin(0.02));
    CHECK(parse(a.json).obj_val.at("external").bool_val);
    s.external->cp_f = a.tank.ideal_total_f/9.1;
    CHECK(solve(s).srf_hz > 3*f0);
    s.external->cp_f = a.tank.ideal_total_f/8.9;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("SRF"));
    s.external = NfcCoil{926e-9, 2.27, 6.96e-12};
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("passive damping"));
    s.target_q = 12;
    CHECK(solve(s).srf_hz == Approx(62.7e6).epsilon(0.005));
    s.peec = NfcExtraction{1e-6, 1, f0};
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("external"));
    s = {};
    s.winding.stacked = true;
    s.winding.layer_spacing_nm = 150000;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("SRF"));
}

TEST_CASE("NFC Q responds to mode and explicit sideband constraints", "[nfc_coil]") {
    NfcCoilSpec s;
    s.mode = NfcMode::Iso15693;
    s.target_q = 35;
    const auto high = solve(s);
    s.target_q = 15;
    CHECK(solve(s).tank.r_q_ohm > high.tank.r_q_ohm);
    s.target_q = 35;
    s.mode = NfcMode::Iso14443A;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("Excessive Q"));
    s.sideband_hz = f0/32;
    CHECK(solve(s).tank.loaded_q == Approx(35));
    s.target_q = 30;
    s.sideband_hz = f0/16;
    s.max_sideband_loss_db = 11.8;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("suppresses"));
    s.pole_hz = f0+s.sideband_hz;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("EMC pole"));
    s = {};
    s.capacitor_limit_rms_v = 1;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("rating"));
    s = {};
    s.capacitor_limit_rms_a = 0.001;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("rating"));
}

TEST_CASE("NFC metal intrusion and characterized ferrite require retuning", "[nfc_coil]") {
    NfcCoilSpec s;
    auto& e = s.environment;
    e.metal_distance_mm = e.keepout_mm;
    const auto metal = solve(s);
    CHECK(metal.installed.l_h < metal.bare.l_h);
    CHECK(metal.installed.r_ac_ohm > metal.bare.r_ac_ohm);
    e.metal_distance_mm = 1;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("keepout"));
    e.ferrite = NfcFerrite{80, 1, 0.3, 0.003};
    const auto backed = solve(s);
    CHECK(backed.installed.l_h > backed.bare.l_h);
    CHECK(backed.installed.r_ac_ohm > backed.bare.r_ac_ohm);
    CHECK(backed.tank.ideal_total_f < metal.tank.ideal_total_f);
    CHECK(parse(backed.json).obj_val.at("bench_tuning_required").bool_val);
    e.metal_distance_mm.reset();
    CHECK(solve(s).installed.l_h == Approx(backed.bare.l_h*(1+79*0.003)));
    e.ferrite->thickness_mm = 0.1;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("Ferrite"));
    e.ferrite->thickness_mm = 0.3;
    e.ferrite->mu_real = 35;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("Ferrite"));
    e.ferrite->mu_real = 80;
    e.ferrite->mu_loss = 3;
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("Ferrite"));
    e.ferrite->mu_loss = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_WITH(solve(s), ContainsSubstring("Ferrite"));
}

TEST_CASE("NFC signed mutual coupling reflects impedance and changes transfer", "[nfc_coil]") {
    NfcCoilSpec s;
    s.external = s.peer;
    s.sweep = {{0}, {0.05}, {-0.05}, {0.1}, {0.05, 20}, {0.05, 0, 60}, {0.05, 0, 0, 50}};
    const auto a = solve(s);
    const auto& v = a.coupling;
    REQUIRE(v.size() == s.sweep.size());
    CHECK(parse(a.json).obj_val.at("coupling").arr_val.size() == v.size());
    CHECK(v[0].load_rms_v == 0);
    CHECK(v[0].loaded_q == Approx(a.tank.loaded_q));
    CHECK(v[1].mutual_h == Approx(76e-9));
    CHECK(v[2].mutual_h == -v[1].mutual_h);
    CHECK(v[2].load_rms_v == Approx(v[1].load_rms_v));
    CHECK(v[2].reflected_ohm == Approx(v[1].reflected_ohm));
    CHECK(v[3].reflected_ohm == Approx(4*v[1].reflected_ohm));
    CHECK(v[4].mutual_h < v[1].mutual_h);
    CHECK(v[5].mutual_h == Approx(v[1].mutual_h/2));
    CHECK(v[6].bandwidth_hz != v[1].bandwidth_hz);
    CHECK(v[6].load_rms_v != v[1].load_rms_v);
    const std::complex<double> jw{0, omega};
    const auto zload = 20.0 + 1.0/(jw*(1/(omega*omega*s.peer.l_h)-s.peer.cp_f));
    const auto z2 = s.peer.r_ac_ohm + jw*s.peer.l_h + zload/(1.0+jw*s.peer.cp_f*zload);
    CHECK(v[1].reflected_ohm == Approx((std::pow(omega*76e-9, 2)/z2).real()));
}

TEST_CASE("NFC rejects invalid, distributed and unrealizable requests", "[nfc_coil]") {
    const auto invalid = [](auto change) {
        NfcCoilSpec s;
        change(s);
        CHECK_THROWS_AS(solve(s), std::invalid_argument);
    };
    invalid([](auto& s) { s.winding.trace_nm = std::numeric_limits<std::int64_t>::max(); });
    invalid([](auto& s) { s.winding.turns = 21; });
    invalid([](auto& s) { s.winding.width_nm = 6000000; });
    invalid([](auto& s) { s.winding.width_nm = s.winding.height_nm = 180000000; });
    invalid([](auto& s) { s.winding.shape = NfcShape::Circle; s.winding.width_nm += 2; });
    invalid([](auto& s) { s.winding.shape = NfcShape::RoundedRectangle; s.winding.corner_nm = 1; });
    invalid([](auto& s) { s.mode = static_cast<NfcMode>(99); });
    invalid([](auto& s) { s.drive = static_cast<NfcDrive>(99); });
    invalid([](auto& s) { s.peer.l_h = -1e-6; });
    invalid([](auto& s) { s.sweep = {{1}}; });
    invalid([](auto& s) { s.sweep.resize(257); });
    invalid([](auto& s) { s.driver_ohm = 0; });
    invalid([](auto& s) { s.environment.metal_distance_mm = -1; });
    invalid([](auto& s) { s.rx_top_ohm = s.rx_bottom_ohm = 1; });
    invalid([](auto& s) { s.l_emc_h = std::numeric_limits<double>::infinity(); });
}

TEST_CASE("KiCad saves NFC windings with separate terminal nets and no opens", "[nfc_coil][rf_live]") {
#ifdef _WIN32
    std::size_t n = 0;
    if (getenv_s(&n, nullptr, 0, "KR_TEST_ZONE_REFILL") || n <= 1) SKIP("Set KR_TEST_ZONE_REFILL for KiCad.");
#else
    if (!std::getenv("KR_TEST_ZONE_REFILL")) SKIP("Set KR_TEST_ZONE_REFILL for KiCad.");
#endif
    const auto runner = kicad_zone_runner();
    for (auto shape : {NfcShape::Rectangle, NfcShape::RoundedRectangle, NfcShape::Circle}) {
        for (bool stacked : {false, true}) {
            NfcCoilSpec s;
            s.winding.shape = shape;
            s.winding.stacked = stacked;
            s.winding.turns = stacked ? 2 : 4;
            const auto a = solve(s);
            auto mod = a.kicad_mod;
            const auto header = mod.find("(version");
            mod.replace(header, mod.find("(layer")-header, "(at 0 0) ");
            for (auto pos = mod.find("(pad "); pos != std::string::npos; pos = mod.find("(pad ", pos+1)) {
                const bool first = mod.at(pos+6) == '1';
                mod.insert(mod.find(')', mod.find("(layers", pos))+1, first ? " (net \"A\")" : " (net \"B\")");
            }
            const std::string board = R"((kicad_pcb (version 20260206)
                (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
                (gr_rect (start -30 -30) (end 30 30) (stroke (width 0.05) (type solid))
                  (fill no) (layer "Edge.Cuts")) )" + mod + ")";
            const auto saved = runner({board, {}, {}}, ZoneCheck::Refill, {});
            const auto report = parse(saved.drc_json);
            INFO(saved.drc_json);
            CHECK(report.obj_val.at("kicad_version").str_val.starts_with("10.0.9"));
            CHECK(report.obj_val.at("violations").arr_val.empty());
            CHECK(report.obj_val.at("unconnected_items").arr_val.empty());
            const auto copy = parse_sexpr(saved.board);
            const auto* fp = copy.find("footprint");
            REQUIRE(fp);
            CHECK(fp->find("net_tie_pad_groups")->atom_at(1) == "1,2");
            const auto pads = fp->find_all("pad");
            REQUIRE(pads.size() == 4);
            std::size_t count = 0;
            for (const auto* pad : pads) {
                if (const auto* primitives = pad->find("primitives")) {
                    const auto& path = pad->find("layers")->atom_at(1) == "F.Cu" ? a.front : a.back;
                    const auto lines = primitives->find_all("gr_line");
                    REQUIRE(lines.size()+1 == path.size());
                    const auto origin = point(*pad, "at");
                    for (std::size_t i = 0; i < lines.size(); ++i) {
                        CHECK(point(*lines[i], "start", origin) == path[i]);
                        CHECK(point(*lines[i], "end", origin) == path[i+1]);
                    }
                    ++count;
                }
            }
            CHECK(count == 2);
        }
    }
}
}  // namespace
